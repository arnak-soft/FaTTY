#include "ui/backup_monitor.hpp"

#include "core/health.hpp"
#include "core/journal.hpp"
#include "core/vps_backup.hpp"

#include <wx/app.h>

#include <chrono>
#include <optional>
#include <thread>

namespace fatty {

namespace {
bool uses_busy_server(const BackupJob& job, const std::string& server_id) {
  return !server_id.empty() && (job.source_server_id == server_id || job.dest_server_id == server_id);
}
}  // namespace

BackupMonitor::BackupMonitor(Deps deps) : deps_(std::move(deps)) {
  Bind(wxEVT_TIMER, &BackupMonitor::on_timer, this);
  timer_.SetOwner(this);
}

BackupMonitor::~BackupMonitor() { stop(); }

void BackupMonitor::start() {
  if (!timer_.IsRunning()) timer_.Start(30000);
  wake();
}

void BackupMonitor::stop() { timer_.Stop(); }

void BackupMonitor::wake() { tick(); }

bool BackupMonitor::begin_maintenance() {
  if (maintenance_ || worker_busy()) return false;
  maintenance_ = true;
  return true;
}

void BackupMonitor::end_maintenance() { maintenance_ = false; }

void BackupMonitor::run_now(const std::string& job_id) {
  {
    std::lock_guard lock(mutex_);
    force_job_id_ = job_id;
  }
  tick();
}

std::string BackupMonitor::running_job_id() const {
  std::lock_guard lock(mutex_);
  return running_job_id_;
}

BackupMonitor::JobActivity BackupMonitor::activity(const BackupJob& job, double now) const {
  const std::lock_guard lock(mutex_);
  if (running_job_id_ == job.id) return JobActivity::Running;
  const bool requested = force_job_id_ == job.id;
  if (!requested && !backup_job_is_due(job, now)) return JobActivity::Scheduled;
  if (maintenance_) return JobActivity::WaitingForMaintenance;
  if (!running_job_id_.empty()) return JobActivity::WaitingForBackup;
  if (!requested && deps_.busy_server_id && uses_busy_server(job, deps_.busy_server_id())) {
    return JobActivity::WaitingForServer;
  }
  return JobActivity::Ready;
}

void BackupMonitor::on_timer(wxTimerEvent&) { tick(); }

void BackupMonitor::tick() {
  if (maintenance_ || running_->load()) return;
  std::string force;
  {
    std::lock_guard lock(mutex_);
    force = force_job_id_;
    force_job_id_.clear();
  }
  if (!force.empty()) {
    start_job(force, true);
    return;
  }
  if (!deps_.config) return;
  Config& cfg = deps_.config();
  const double now = unix_now();
  const auto busy = deps_.busy_server_id ? deps_.busy_server_id() : std::string{};
  for (const auto& job : cfg.backup_jobs) {
    if (!backup_job_is_due(job, now)) continue;
    if (uses_busy_server(job, busy)) continue;
    start_job(job.id, false);
    return;
  }
}

void BackupMonitor::start_job(const std::string& job_id, bool manual) {
  if (running_->load() || !deps_.config) return;
  const auto& live = deps_.config();
  Config snapshot;
  snapshot.servers = live.servers;
  std::optional<BackupJob> job;
  if (const auto* saved = live.backup_job_by_id(job_id)) job = *saved;
  running_->store(true);
  {
    std::lock_guard lock(mutex_);
    running_job_id_ = job_id;
  }
  auto alive = deps_.alive;
  auto running = running_;
  auto journal = deps_.journal;
  std::thread([this, job_id, manual, alive, running, journal, cfg = std::move(snapshot),
               job = std::move(job), on_log = deps_.on_log]() mutable {
    BackupRunResult result;
    std::string err;
    std::string log_buf;
    const auto started_iso = now_iso();
    const auto t0 = std::chrono::steady_clock::now();
    BackupJournalEntry entry;
    entry.started_at = started_iso;
    entry.job_id = job_id;
    entry.manual = manual;
    try {
      if (!alive || !*alive) {
        running->store(false);
        return;
      }
      if (!job) {
        result.status = "error";
        result.error = "Задание не найдено";
        entry.job_name = job_id;
      } else if (!manual && !job->enabled) {
        result.skipped = true;
        result.status = "skipped";
        entry.job_name = job->name;
        entry.server_id = job->source_server_id;
        if (const Server* s = cfg.server_by_id(job->source_server_id)) {
          entry.server_name = s->name.empty() ? s->host : s->name;
        }
        entry.kind_label = backup_kind_label(job->kind);
        entry.dest_label = backup_dest_label(job->dest_kind);
      } else {
        entry.job_name = job->name;
        entry.server_id = job->source_server_id;
        if (const Server* s = cfg.server_by_id(job->source_server_id)) {
          entry.server_name = s->name.empty() ? s->host : s->name;
        }
        entry.kind_label = backup_kind_label(job->kind);
        entry.dest_label = backup_dest_label(job->dest_kind);
        BackupEngine engine;
        result = engine.run(
            *job, cfg,
            [job_id, alive, on_log, &log_buf](const std::string& line) {
              if (!alive || !*alive) return;
              log_buf += line;
              if (line.empty() || line.back() != '\n') log_buf.push_back('\n');
              if (on_log) {
                wxTheApp->CallAfter([alive, on_log, job_id, line] {
                  if (alive->load()) on_log(job_id, line);
                });
              }
            });
      }
    } catch (const std::exception& exc) {
      err = exc.what();
      result.status = "error";
      result.error = err;
    }
    const auto t1 = std::chrono::steady_clock::now();
    entry.finished_at = now_iso();
    entry.duration_sec =
        std::chrono::duration_cast<std::chrono::duration<double>>(t1 - t0).count();
    entry.status = result.status.empty() ? (result.ok ? "ok" : "error") : result.status;
    entry.error = result.error;
    entry.archive_name = result.archive_name;
    entry.archive_path = result.archive_path;
    entry.archive_local = result.archive_local;
    if (!entry.archive_path.empty() && !entry.archive_local && job) {
      const auto& destination_id = job->dest_kind == BackupDestKind::SameVps ? job->source_server_id : job->dest_server_id;
      if (const auto* server = cfg.server_by_id(destination_id)) {
        entry.dest_label += " · " + (server->name.empty() ? server->host : server->name + " (" + server->host + ")");
      }
    }
    entry.archive_bytes = result.archive_bytes;
    entry.log = std::move(log_buf);

    if (!alive || !alive->load()) return;
    wxTheApp->CallAfter([this, running, alive, result, job_id, journal, job = std::move(job),
                        entry = std::move(entry)]() mutable {
      if (!alive->load()) return;
      if (auto* saved = deps_.config().backup_job_by_id(job_id); saved && entry.status != "skipped") {
        saved->last_status = entry.status;
        saved->last_error = result.error;
        saved->last_run_unix = unix_now();
        if (result.ok && job) {
          saved->last_success_unix = saved->last_run_unix;
          saved->last_archive_name = job->last_archive_name;
          saved->last_archive_bytes = job->last_archive_bytes;
          saved->last_success_duration_sec = entry.duration_sec;
        }
      }
      if (journal && entry.status != "skipped") journal->append(std::move(entry));
      {
        std::lock_guard lock(mutex_);
        running_job_id_.clear();
      }
      running->store(false);
      if (deps_.persist) deps_.persist();
      if (deps_.on_change) deps_.on_change();
    });
  }).detach();
}

}  // namespace fatty
