#include "ui/run_controller.hpp"

#include "core/util.hpp"
#include "ui/theme.hpp"

#include <wx/app.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <thread>

namespace fatty {

namespace {

bool same_step(const Command& a, const Command& b) {
  return a.id == b.id && a.group_id == b.group_id && a.command == b.command &&
         a.working_dir == b.working_dir && a.cd_before_run == b.cd_before_run &&
         a.remote_shell == b.remote_shell && a.login_shell == b.login_shell &&
         a.timeout_sec == b.timeout_sec;
}

bool same_pending_launch(const QueuedJob& a, const QueuedJob& b) {
  if (a.type != b.type || a.server.id != b.server.id || a.server.host != b.server.host ||
      a.server.port != b.server.port || a.server.username != b.server.username) return false;
  if (a.type == QueuedJob::Type::Bundle) {
    return a.bundle_id == b.bundle_id && a.interval_sec == b.interval_sec &&
           std::equal(a.bundle_cmds.begin(), a.bundle_cmds.end(), b.bundle_cmds.begin(),
                      b.bundle_cmds.end(), same_step);
  }
  return a.command == b.command && a.working_dir == b.working_dir && a.cd_before_run == b.cd_before_run &&
         a.remote_shell == b.remote_shell && a.login_shell == b.login_shell && a.timeout == b.timeout;
}

}  // namespace

RunController::RunController(Host host) : host_(std::move(host)) {}

bool RunController::is_occupied() const {
  if (host_.busy && *host_.busy) return true;
  if (host_.bundle_active && host_.bundle_active()) return true;
  return false;
}

void RunController::pause_queue() {
  queue_paused_ = true;
  if (host_.queue_changed) host_.queue_changed();
}

void RunController::continue_queue() {
  if (is_occupied() || !queue_paused_) return;
  queue_paused_ = false;
  pump_run_queue();
}

void RunController::clear_run_queue() {
  run_queue_.clear();
  queue_paused_ = false;
  if (host_.queue_changed) host_.queue_changed();
}

void RunController::remove_queued_job(std::uint64_t id) {
  std::erase_if(run_queue_, [id](const QueuedJob& job) { return job.id == id; });
  if (run_queue_.empty()) queue_paused_ = false;
  if (host_.queue_changed) host_.queue_changed();
}

bool RunController::enqueue_job(QueuedJob job, const std::string& label) {
  const auto duplicate = std::find_if(run_queue_.begin(), run_queue_.end(), [&job](const QueuedJob& queued) {
    return same_pending_launch(job, queued);
  });
  if (duplicate != run_queue_.end() && host_.confirm_duplicate) {
    const auto position = static_cast<std::size_t>(std::distance(run_queue_.begin(), duplicate)) + 1;
    if (!host_.confirm_duplicate(label, position)) return false;
  }
  job.id = next_job_id_++;
  run_queue_.push_back(std::move(job));
  const wxColour meta = Theme::meta();
  if (host_.append_output) {
    host_.append_output("В очередь: " + label + " (" + std::to_string(run_queue_.size()) + ")\n", &meta);
  }
  if (host_.queue_changed) host_.queue_changed();
  if (!is_occupied() && !queue_paused_) pump_run_queue();
  return true;
}

void RunController::pump_run_queue() {
  if (host_.bundle_active && host_.bundle_active()) return;
  if (run_queue_.empty() || queue_paused_) {
    if (run_queue_.empty()) queue_paused_ = false;
    if (host_.queue_changed) host_.queue_changed();
    if (host_.set_busy) host_.set_busy(false);
    return;
  }
  auto job = std::move(run_queue_.front());
  run_queue_.pop_front();
  if (host_.queue_changed) host_.queue_changed();
  if (job.type == QueuedJob::Type::Bundle) {
    if (host_.start_bundle) {
      host_.start_bundle(job.server, job.bundle_id, job.bundle_name, std::move(job.bundle_cmds), job.interval_sec);
    } else if (host_.set_busy && run_queue_.empty()) {
      host_.set_busy(false);
    } else {
      pump_run_queue();
    }
    return;
  }
  start_ssh_run(std::move(job.server), std::move(job.command), job.timeout, job.login_shell, std::move(job.title),
                std::move(job.command_id), std::move(job.kind), {}, std::move(job.working_dir), job.cd_before_run,
                std::move(job.remote_shell));
}

void RunController::run_bundle(const Server& server, const std::string& bundle_id, const std::string& bundle_name,
                               std::vector<Command> cmds, int interval_sec) {
  if (cmds.empty()) return;
  if (is_occupied() || queue_paused_) {
    QueuedJob job;
    job.type = QueuedJob::Type::Bundle;
    job.server = server;
    job.bundle_id = bundle_id;
    job.bundle_name = bundle_name;
    job.bundle_cmds = std::move(cmds);
    job.interval_sec = interval_sec;
    enqueue_job(std::move(job), "связка «" + bundle_name + "»  •  " + server.name);
    return;
  }
  if (host_.start_bundle) {
    host_.start_bundle(server, bundle_id, bundle_name, std::move(cmds), interval_sec);
  }
}

bool RunController::run_command(const Server& server, const std::string& command, int timeout, bool login_shell,
                                const std::string& title, const std::string& command_id, const std::string& kind,
                                std::function<void(int code, std::string status)> on_done, std::string working_dir,
                                bool cd_before_run, std::string_view remote_shell) {
  const bool chained = static_cast<bool>(on_done);
  if ((is_occupied() || queue_paused_) && !chained) {
    QueuedJob job;
    job.type = QueuedJob::Type::Command;
    job.server = server;
    job.command = command;
    job.timeout = timeout;
    job.login_shell = login_shell;
    job.title = title;
    job.command_id = command_id;
    job.kind = kind;
    job.working_dir = std::move(working_dir);
    job.cd_before_run = cd_before_run;
    job.remote_shell = std::string(remote_shell);
    return enqueue_job(std::move(job), title + "  •  " + server.name);
  }
  start_ssh_run(server, command, timeout, login_shell, title, command_id, kind, std::move(on_done),
                std::move(working_dir), cd_before_run, std::string(remote_shell));
  return true;
}

void RunController::start_ssh_run(Server server, std::string command, int timeout, bool login_shell, std::string title,
                                  std::string command_id, std::string kind,
                                  std::function<void(int code, std::string status)> on_done, std::string working_dir,
                                  bool cd_before_run, std::string remote_shell) {
  const bool chained = static_cast<bool>(on_done);
  if (host_.settings && host_.settings->clear_output_before_run && !chained && host_.output && host_.busy &&
      !*host_.busy) {
    host_.output->Clear();
  }
  if (host_.busy_label) *host_.busy_label = "Выполняется: " + title + " → " + server.name;
  if (host_.busy_server_id) *host_.busy_server_id = server.id;
  if (!chained && host_.set_busy) host_.set_busy(true);
  std::string cwd;
  if (host_.remote_cwd) cwd = (*host_.remote_cwd)[server.id];
  if (cd_before_run) {
    auto dir = trim(working_dir);
    if (!dir.empty()) cwd = dir;
  }
  JournalEntry entry;
  entry.id = new_uuid();
  entry.started_at = now_iso();
  entry.server_id = server.id;
  entry.server_name = server.name.empty() ? server.host : server.name;
  entry.host = server.host;
  entry.port = server.port;
  entry.username = server.username;
  entry.title = title;
  entry.command_id = command_id;
  entry.kind = kind;
  entry.start_cwd = cwd;
  entry.remote_shell = normalize_remote_shell(remote_shell.empty() ? server.remote_shell : remote_shell);
  entry.login_shell = login_shell;
  entry.timeout_sec = timeout;
  if (host_.output_context) host_.output_context(entry, false);
  if (host_.set_status && host_.busy_label) host_.set_status(*host_.busy_label);
  const wxColour meta = Theme::meta();
  if (host_.append_output) {
    host_.append_output("\n" + std::string(60, '-') + "\n", &meta);
    host_.append_output(title + "  •  " + server.name + "\n", &meta);
  }
  if (host_.session) *host_.session = std::make_shared<SSHSession>();
  auto t0 = std::chrono::steady_clock::now();
  Server srv = std::move(server);
  auto alive = host_.alive;
  auto session = host_.session ? *host_.session : nullptr;
  auto journal = host_.journal;
  auto running = host_.worker_running;
  if (running) running->store(true);
  std::thread([this, host = host_, alive, session, journal, running, srv, command = std::move(command), timeout,
               login_shell, title = std::move(title), kind = std::move(kind), cwd,
               entry = std::move(entry), t0, on_done = std::move(on_done)]() mutable {
    struct RunningGuard {
      std::shared_ptr<std::atomic<bool>> flag;
      ~RunningGuard() {
        if (flag) flag->store(false);
      }
    } guard{running};
    auto post = [alive](std::function<void()> fn) {
      if (!alive || !alive->load()) return;
      wxTheApp->CallAfter([alive, fn = std::move(fn)] {
        if (!alive->load()) return;
        fn();
      });
    };
    int code = 1;
    std::string status = "error";
    std::string error;
    std::string new_cwd = cwd;
    std::string captured;
    captured.reserve(64 * 1024);
    bool truncated = false;
    try {
      auto result = session->run(srv, command, timeout, login_shell,
                                 [&captured, &truncated, post, append = host.append_output](const std::string& chunk) {
                                   captured.append(chunk);
                                   if (captured.size() > kJournalOutputMax) {
                                     truncated = true;
                                     captured.erase(0, captured.size() - kJournalOutputMax);
                                   }
                                   if (append) {
                                     post([append, chunk] { append(chunk, nullptr); });
                                   }
                                 },
                                 cwd, entry.remote_shell, true, false);
      code = result.exit_code;
      status = status_from_exit(code);
      if (!result.cwd.empty()) new_cwd = result.cwd;
      if (host.append_output) {
        auto col = code == 0 ? Theme::ok() : Theme::err();
        auto when = now_iso();
        if (auto p = when.find('T'); p != std::string::npos) when[p] = ' ';
        post([append = host.append_output, code, col, when = std::move(when)] {
          append("\n← код выхода " + std::to_string(code) + "  •  " + when + "\n", &col);
        });
      }
    } catch (const SSHConnectionError& exc) {
      status = "connection_error";
      error = exc.what();
    } catch (const std::exception& exc) {
      error = exc.what();
    }
    if (!error.empty()) {
      if (host.append_output) {
        const wxColour err = Theme::err();
        post([append = host.append_output, error, err] { append("\n" + error + "\n", &err); });
      }
    }
    auto duration = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    entry.finished_at = now_iso();
    entry.duration_sec = duration;
    entry.cwd = new_cwd;
    if (error.empty()) entry.exit_code = code;
    entry.status = status;
    entry.error = error;
    if (journal) {
      entry.output = truncated ? ("…\n" + captured) : std::move(captured);
      journal->append(entry);
      entry.output.clear();
    }
    if (running) running->store(false);
    guard.flag.reset();
    auto status_title = title;
    if (kind == "quick") {
      const auto first_line = command.substr(0, command.find('\n'));
      const auto preview = wxString::FromUTF8(first_line);
      const auto shortened = preview.size() > 70 ? preview.Left(69) + L"…" : preview;
      status_title += " — " + std::string(shortened.utf8_string());
    }
    post([this, alive, host, srv, title, status_title, code, status, new_cwd, on_done, kind,
          entry = std::move(entry)] {
      if (!alive || !alive->load()) return;
      if (host.remote_cwd && !new_cwd.empty()) (*host.remote_cwd)[srv.id] = new_cwd;
      if (host.update_cwd_label) host.update_cwd_label();
      if (host.session) host.session->reset();
      if (host.output_context) host.output_context(entry, true);
      if (on_done) {
        on_done(code, status);
        return;
      }
      if (host.on_command_finished) host.on_command_finished(title, srv.name, status, kind);
      if (host.set_status) {
        const auto result = run_result_detail(entry);
        host.set_status(result + " · " + srv.name + " · " + status_title);
      }
      pump_run_queue();
    });
  }).detach();
}

}  // namespace fatty
