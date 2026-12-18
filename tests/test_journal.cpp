#include "tests/test.hpp"
#include "core/journal.hpp"
#include "core/util.hpp"

#include <atomic>
#include <filesystem>
#include <thread>
#include <vector>

using namespace fatty;

namespace fatty::test {

void test_journal() {
  auto dir = std::filesystem::temp_directory_path() / ("fatty-test-" + new_uuid());
  std::filesystem::create_directories(dir);
  Journal journal(dir / "journal.jsonl", 100);
  JournalEntry e;
  e.server_name = "s";
  e.host = "h";
  e.port = 22;
  e.username = "u";
  e.command = "echo";
  e.command_id = "cid";
  e.status = "ok";
  e.exit_code = 0;
  e.output = "hello\nworld";
  e.started_at = now_iso();
  e.start_cwd = std::string{};
  e.remote_shell = "sh";
  journal.append(e);
  auto items = journal.load();
  expect(items.size() == 1, "journal size");
  expect(items[0].output == "hello\nworld", "journal stores output");
  expect(items[0].as_text().find("hello") != std::string::npos, "as_text includes output");
  const auto recorded = journal.load().front();
  expect(recorded.start_cwd.has_value() && recorded.start_cwd->empty() && recorded.remote_shell == "sh",
         "journal distinguishes the home directory from a legacy missing start directory");
  expect(recorded.started_unix().has_value() && !JournalEntry{}.started_unix(), "journal dates distinguish unknown values");
  JournalEntry share = recorded;
  share.host = "host.example.test";
  share.command = "sample command";
  share.output = "command sample command on host.example.test";
  const auto filtered = share.export_text(false, false, true);
  expect(filtered.find(share.command) == std::string::npos && filtered.find(share.host) == std::string::npos &&
         filtered.find("Вывод") != std::string::npos, "selected exports hide commands and known VPS addresses");
  expect(share.export_text(true, true, false).find(share.output) == std::string::npos,
         "selected exports can omit output and errors");
  const auto export_path = dir / std::filesystem::path(u8"журнал.txt");
  atomic_write_text(export_path, filtered);
  expect(read_text_file(export_path) == filtered + "\n", "export can save the preview to a Unicode path");
  JournalEntry failed;
  failed.status = "failed";
  failed.exit_code = 9;
  expect(run_result_detail(failed).find("9") != std::string::npos, "command failure indicates exit code");
  failed.error = "host unavailable";
  expect(run_result_detail(failed) == failed.error, "run result retains the error reason");
  expect(status_from_exit(0) == "ok", "status ok");
  expect(status_from_exit(124) == "timeout", "status timeout");
  expect(status_from_exit(130) == "cancelled", "status cancel");
  auto latest = journal.latest_by_command_id();
  expect(latest.count("cid") == 1, "latest by id");

  JournalEntry other;
  other.id = "keep-me";
  other.server_name = "s";
  other.host = "h";
  other.command = "ls";
  other.status = "ok";
  journal.append(other);
  items = journal.load();
  expect(items.size() == 2, "journal size after second");
  std::string first_id = items.back().id;
  expect(journal.remove(first_id), "remove first entry");
  items = journal.load();
  expect(items.size() == 1, "journal size after remove");
  expect(items[0].id == "keep-me", "kept remaining entry");
  expect(!journal.remove("missing"), "remove missing id");
  items = journal.load();
  expect(items.size() == 1, "size unchanged after missing");

  // Слушатели: окно журнала подписывается и обязано отписаться при закрытии,
  // иначе колбэк уйдёт по разрушенному окну.
  int hits_a = 0;
  int hits_b = 0;
  int id_a = journal.add_listener([&] { ++hits_a; });
  journal.add_listener([&] { ++hits_b; });
  journal.append(other);
  expect(hits_a == 1 && hits_b == 1, "both listeners notified");
  journal.remove_listener(id_a);
  journal.append(other);
  expect(hits_a == 1, "removed listener is silent");
  expect(hits_b == 2, "remaining listener still notified");
  journal.remove_listener(id_a);
  journal.append(other);
  expect(hits_b == 3, "double remove is harmless");

  // append() зовётся из потока команды параллельно с подпиской из GUI-потока.
  {
    Journal concurrent(dir / "concurrent.jsonl", 1000);
    std::atomic<int> notified{0};
    std::thread writer([&] {
      JournalEntry w;
      w.server_name = "s";
      w.command = "echo";
      w.status = "ok";
      for (int i = 0; i < 50; ++i) concurrent.append(w);
    });
    std::vector<int> ids;
    for (int i = 0; i < 50; ++i) {
      ids.push_back(concurrent.add_listener([&] { ++notified; }));
    }
    for (int id : ids) concurrent.remove_listener(id);
    writer.join();
    expect(concurrent.load().size() == 50, "all concurrent appends stored");
  }

  {
    Journal timed(dir / "avg.jsonl", 100);
    JournalEntry timed_a;
    timed_a.command_id = "avg-cmd";
    timed_a.command = "sleep";
    timed_a.status = "ok";
    timed_a.duration_sec = 2.0;
    timed.append(timed_a);
    JournalEntry timed_b = timed_a;
    timed_b.duration_sec = 6.0;
    timed.append(timed_b);
    JournalEntry timed_other;
    timed_other.command_id = "other";
    timed_other.command = "ls";
    timed_other.status = "ok";
    timed_other.duration_sec = 10.0;
    timed.append(timed_other);
    JournalEntry no_id;
    no_id.command = "quick";
    no_id.status = "ok";
    no_id.duration_sec = 99.0;
    timed.append(no_id);
    auto stats = timed.stats_by_command_id();
    expect(stats.count("avg-cmd") == 1, "avg command present");
    expect(stats["avg-cmd"].run_count == 2, "avg run count");
    expect(stats["avg-cmd"].average_sec > 3.9 && stats["avg-cmd"].average_sec < 4.1, "avg duration");
    expect(stats["other"].average_sec > 9.9 && stats["other"].average_sec < 10.1, "other avg isolated");
    expect(stats.count("") == 0, "empty command_id skipped");
    expect(format_duration(4.0) == "4.0 с", "format duration seconds");

    JournalEntry bundle_same_id;
    bundle_same_id.kind = "bundle";
    bundle_same_id.command_id = "avg-cmd";
    bundle_same_id.command = "deploy → pull";
    bundle_same_id.status = "failed";
    bundle_same_id.exit_code = 2;
    bundle_same_id.duration_sec = 100;
    bundle_same_id.started_at = now_iso();
    timed.append(bundle_same_id);
    stats = timed.stats_by_command_id();
    expect(stats["avg-cmd"].run_count == 2, "bundle kind excluded from command stats");
    expect(stats["avg-cmd"].average_sec > 3.9 && stats["avg-cmd"].average_sec < 4.1, "bundle duration not in command avg");
    auto bundles = timed.stats_by_bundle_id();
    expect(bundles.count("avg-cmd") == 1, "bundle stats present");
    expect(bundles["avg-cmd"].run_count == 1, "bundle run count");
    expect(bundles["avg-cmd"].latest.status == "failed", "bundle latest status");
    expect(bundles["avg-cmd"].latest.last_run_label().find("ошибка 2") == 0, "bundle last run label");
    expect(kind_label("bundle") == "связка", "bundle kind label");
    auto snap = timed.stats_snapshot();
    expect(snap.commands["avg-cmd"].run_count == 2, "snapshot commands");
    expect(snap.bundles["avg-cmd"].run_count == 1, "snapshot bundles");

    std::vector<JournalEntry> in_memory;
    JournalEntry newest;
    newest.command_id = "x";
    newest.duration_sec = 1;
    newest.status = "ok";
    JournalEntry older = newest;
    older.duration_sec = 5;
    older.status = "failed";
    in_memory.push_back(newest);
    in_memory.push_back(older);
    auto mem = command_run_stats(in_memory);
    expect(mem["x"].run_count == 2, "in-memory run count");
    expect(mem["x"].average_sec > 2.9 && mem["x"].average_sec < 3.1, "in-memory average");
    expect(mem["x"].latest.status == "ok", "newest-first is latest");
  }

  {
    JournalEntry fresh;
    fresh.finished_at = now_iso();
    fresh.status = "ok";
    const double age = journal_age_sec(fresh);
    expect(age >= 0.0 && age < 5.0, "fresh journal age near zero");
    JournalEntry old;
    old.finished_at = "2000-01-01T00:00:00";
    expect(journal_age_sec(old) > 3600.0, "old journal age large");
    JournalEntry bad;
    expect(journal_age_sec(bad) < 0.0, "missing stamp age unknown");
  }

  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

}  // namespace fatty::test

