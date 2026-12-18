#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <filesystem>

namespace fatty {

struct JournalEntry {
  std::string id;
  std::string started_at;
  std::string finished_at;
  double duration_sec = 0;
  std::string server_id;
  std::string server_name;
  std::string host;
  int port = 22;
  std::string username;
  std::string command_id;
  std::string title;
  std::string command;
  std::string cwd;
  std::optional<std::string> start_cwd;
  std::string remote_shell;
  bool login_shell = true;
  int timeout_sec = 180;
  std::optional<int> exit_code;
  std::string status = "error";
  std::string kind = "command";
  std::string error;
  std::string output;

  std::string target() const;
  std::optional<double> started_unix() const;
  std::string started_display() const;
  std::string duration_display() const;
  std::string status_display() const;
  std::string command_preview(int limit = 80) const;
  std::string compact_when() const;
  std::string last_run_label() const;
  std::string as_text() const;
  std::string export_text(bool show_command, bool show_address, bool show_output) const;
};

struct CommandRunStats {
  JournalEntry latest;
  double average_sec = 0;
  int run_count = 0;
};

struct JournalStatsSnapshot {
  std::map<std::string, CommandRunStats> commands;
  std::map<std::string, CommandRunStats> bundles;
  std::map<std::string, int> server_usage;
};

std::string now_iso();
std::string format_duration(double seconds);
std::string status_from_exit(int code);
std::string status_label(const std::string& status);
std::string run_result_label(const std::string& status);
std::string run_result_detail(const JournalEntry& entry);
std::string kind_label(const std::string& kind);
/// Секунды с finished_at (или started_at). −1, если время неизвестно.
double journal_age_sec(const JournalEntry& entry);
std::map<std::string, CommandRunStats> command_run_stats(const std::vector<JournalEntry>& entries);
std::map<std::string, CommandRunStats> bundle_run_stats(const std::vector<JournalEntry>& entries);
JournalStatsSnapshot split_run_stats(const std::vector<JournalEntry>& entries);

inline constexpr std::size_t kJournalOutputMax = 256 * 1024;

class Journal {
 public:
  explicit Journal(std::filesystem::path path = {}, int max_entries = 5000);

  int add_listener(std::function<void()> cb);
  void remove_listener(int id);
  void remove_listeners();
  void append(JournalEntry entry);
  std::vector<JournalEntry> load(int limit = 5000) const;
  std::map<std::string, JournalEntry> latest_by_command_id() const;
  std::map<std::string, CommandRunStats> stats_by_command_id() const;
  std::map<std::string, CommandRunStats> stats_by_bundle_id() const;
  JournalStatsSnapshot stats_snapshot() const;
  bool remove(const std::string& id);
  void clear();
  std::string export_text(const std::vector<JournalEntry>* entries = nullptr) const;

  int max_entries = 5000;

 private:
  void notify_listeners();

  std::filesystem::path path_;
  mutable std::mutex mutex_;
  std::mutex listeners_mutex_;
  std::vector<std::pair<int, std::function<void()>>> listeners_;
  int next_listener_id_ = 1;
};

}  // namespace fatty
