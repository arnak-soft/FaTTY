#pragma once

#include "core/store.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace fatty {

struct ImportResult {
  int servers_added = 0;
  int servers_skipped = 0;
  int servers_replaced = 0;
  int commands_added = 0;
  int commands_skipped = 0;
  int bundles_added = 0;
  int bundles_skipped = 0;
  bool settings_applied = false;
};

/// Кратко о VPS внутри файла экспорта (для диалога импорта).
struct ExportServerInfo {
  std::string name;
  std::string host;
  int command_count = 0;
  int group_count = 0;
  int bundle_count = 0;
  bool has_password = false;
};

class ConfigIOError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// `server_ids` пустой — все VPS; иначе только перечисленные id.
void write_export(const std::filesystem::path& path, const Config& config, bool include_secrets,
                  bool include_settings, const std::vector<std::string>& server_ids = {});
nlohmann::json read_export(const std::filesystem::path& path);
std::vector<ExportServerInfo> list_export_servers(const nlohmann::json& data);
/// Оставить в payload только выбранные VPS (пары name/host как в файле). Настройки не трогает.
nlohmann::json filter_export_servers(nlohmann::json data,
                                     const std::vector<std::pair<std::string, std::string>>& keep);
ImportResult import_into_config(Config& config, const nlohmann::json& data, const std::string& mode,
                                bool import_settings);
std::string format_import_summary(const ImportResult& result, const std::string& mode);

}  // namespace fatty
