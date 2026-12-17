#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace fatty {

inline constexpr const char* kDefaultAppDir = "/var/www/app";
inline constexpr const char* kDefaultBranch = "main";
inline constexpr const char* kDefaultPm2 = "app";
inline constexpr const char* kPresetCatDeploy = "deploy";
inline constexpr const char* kPresetCatServer = "server";

/// Редактируемый шаблон команды (плейсхолдеры `{app}`, `{branch}`, `{pm2}`).
struct PresetTemplate {
  std::string id;
  std::string name;
  std::string comment;
  std::string command;
  std::string working_dir;
  std::string category = kPresetCatDeploy;
  int timeout_sec = 180;
  bool login_shell = true;
  bool confirm_before_run = true;

  static PresetTemplate make_new();
};

/// Развёрнутый шаблон — готов к созданию `Command`.
struct ExpandedPreset {
  std::string name;
  std::string comment;
  std::string command;
  std::string working_dir;
  int timeout_sec = 180;
  bool login_shell = true;
  bool confirm_before_run = true;
};

std::string normalize_preset_category(std::string_view raw);
std::vector<PresetTemplate> builtin_preset_templates();

std::string resolve_app_dir(std::string_view app_dir);
std::string resolve_git_branch(std::string_view branch);
std::string resolve_pm2_name(std::string_view pm2);

std::string expand_preset_text(std::string_view text, std::string_view app_dir, std::string_view branch,
                               std::string_view pm2);
ExpandedPreset expand_preset(const PresetTemplate& tmpl, std::string_view app_dir, std::string_view branch,
                             std::string_view pm2);

/// Устаревший API: развёрнутый builtin-список (для совместимости / справки).
struct Preset {
  std::string name;
  std::string command;
  int timeout_sec = 180;
  bool login_shell = true;
  std::string comment;
  std::string working_dir;
};

std::vector<Preset> all_presets(const std::string& app_dir = kDefaultAppDir,
                                const std::string& branch = kDefaultBranch,
                                const std::string& pm2_name = kDefaultPm2,
                                bool include_server = true);

}  // namespace fatty
