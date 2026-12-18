#include "core/backup.hpp"

#include "core/paths.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <vector>

namespace fatty {
namespace {

std::string backup_stamp(double unix_ts) {
  auto tp = std::chrono::system_clock::from_time_t(static_cast<std::time_t>(unix_ts));
  auto t = std::chrono::system_clock::to_time_t(tp);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  std::ostringstream ss;
  ss << std::put_time(&tm, "%Y%m%d-%H%M%S");
  return ss.str();
}

int backup_sequence(std::string_view stem) {
  if (!stem.starts_with("config-") || stem.size() < 22 || stem[15] != '-') return 0;
  const auto digits = [](unsigned char ch) { return ch >= '0' && ch <= '9'; };
  if (!std::all_of(stem.begin() + 7, stem.begin() + 15, digits) ||
      !std::all_of(stem.begin() + 16, stem.begin() + 22, digits)) return 0;
  if (stem.size() == 22) return 1;
  if (stem[22] != '-') return 0;
  int sequence = 0;
  const auto end = stem.data() + stem.size();
  const auto parsed = std::from_chars(stem.data() + 23, end, sequence);
  return parsed.ec == std::errc{} && parsed.ptr == end && sequence >= 2 ? sequence : 0;
}

std::filesystem::path unique_backup_path(const std::filesystem::path& dir, const std::string& stamp) {
  const auto prefix = "config-" + stamp;
  for (const auto& file : list_config_backups(dir)) {
    const auto stem = file.stem().string();
    if (!stem.starts_with(prefix)) continue;
    const auto sequence = static_cast<long long>(backup_sequence(stem)) + 1;
    return dir / (prefix + "-" + std::to_string(sequence) + ".json");
  }
  return dir / (prefix + ".json");
}

}  // namespace

const std::filesystem::path& backups_dir() {
  static const auto path = app_dir() / "backups";
  return path;
}

std::vector<std::filesystem::path> list_config_backups(const std::filesystem::path& directory) {
  struct Item {
    std::filesystem::path path;
    std::string stamp;
    int sequence;
  };
  std::vector<Item> items;
  if (!std::filesystem::exists(directory)) return {};
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    if (entry.path().extension() != ".json" || !std::filesystem::is_regular_file(entry.symlink_status())) continue;
    const auto stem = entry.path().stem().u8string();
    const std::string_view name(reinterpret_cast<const char*>(stem.data()), stem.size());
    const int sequence = backup_sequence(name);
    if (sequence > 0) items.push_back({entry.path(), std::string(name.substr(7, 15)), sequence});
  }
  std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
    if (a.stamp != b.stamp) return a.stamp > b.stamp;
    return a.sequence > b.sequence;
  });
  std::vector<std::filesystem::path> files;
  files.reserve(items.size());
  for (auto& item : items) files.push_back(std::move(item.path));
  return files;
}

void prune_backups(const std::filesystem::path& dest_dir, int keep) {
  if (keep < 1) return;
  std::vector<std::filesystem::path> files;
  try {
    files = list_config_backups(dest_dir);
  } catch (const std::filesystem::filesystem_error&) {
    return;
  }
  std::error_code ec;
  for (std::size_t i = static_cast<std::size_t>(keep); i < files.size(); ++i) {
    std::filesystem::remove(files[i], ec);
  }
}

BackupResult maybe_backup_config(const std::filesystem::path& source, const std::filesystem::path& dest_dir,
                                 AppSettings& settings, double now_unix, BackupOptions opts) {
  BackupResult result;
  if (!settings.backup_enabled) return result;
  if (opts.interval_sec < 0) opts.interval_sec = 0;
  if (opts.keep < 1) opts.keep = 1;
  if (settings.last_backup > 0 && now_unix - settings.last_backup < opts.interval_sec) {
    return result;
  }
  std::error_code ec;
  if (!std::filesystem::exists(source, ec) || !std::filesystem::is_regular_file(source, ec)) {
    result.error = "Нет файла конфига для копии.";
    return result;
  }
  std::filesystem::create_directories(dest_dir, ec);
  if (ec) {
    result.error = ec.message();
    return result;
  }
  auto dest = unique_backup_path(dest_dir, backup_stamp(now_unix));
  std::filesystem::copy_file(source, dest, std::filesystem::copy_options::none, ec);
  if (ec) {
    result.error = ec.message();
    return result;
  }
  settings.last_backup = now_unix;
  result.made = true;
  result.path = dest;
  prune_backups(dest_dir, opts.keep);
  return result;
}

BackupResult maybe_backup_config(AppSettings& settings) {
  return maybe_backup_config(config_path(), backups_dir(), settings, unix_now());
}

}  // namespace fatty
