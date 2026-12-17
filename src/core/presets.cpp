#include "core/presets.hpp"

#include "core/placeholders.hpp"
#include "core/util.hpp"

#include <map>

namespace fatty {

PresetTemplate PresetTemplate::make_new() {
  PresetTemplate t;
  t.id = new_uuid();
  t.category = kPresetCatDeploy;
  return t;
}

std::string normalize_preset_category(std::string_view raw) {
  const auto s = trim(raw);
  if (s == kPresetCatServer) return kPresetCatServer;
  return kPresetCatDeploy;
}

std::string resolve_app_dir(std::string_view app_dir) {
  std::string app = trim(app_dir);
  if (app.empty()) app = kDefaultAppDir;
  while (!app.empty() && app.back() == '/') app.pop_back();
  return app;
}

std::string resolve_git_branch(std::string_view branch) {
  auto b = trim(branch);
  return b.empty() ? std::string(kDefaultBranch) : b;
}

std::string resolve_pm2_name(std::string_view pm2) {
  auto p = trim(pm2);
  return p.empty() ? std::string(kDefaultPm2) : p;
}

std::string expand_preset_text(std::string_view text, std::string_view app_dir, std::string_view branch,
                               std::string_view pm2) {
  const std::map<std::string, std::string> vars{
      {"app", resolve_app_dir(app_dir)},
      {"branch", resolve_git_branch(branch)},
      {"pm2", resolve_pm2_name(pm2)},
  };
  return expand_placeholders(std::string(text), vars);
}

ExpandedPreset expand_preset(const PresetTemplate& tmpl, std::string_view app_dir, std::string_view branch,
                             std::string_view pm2) {
  ExpandedPreset out;
  out.name = tmpl.name;
  out.comment = tmpl.comment;
  out.command = expand_preset_text(tmpl.command, app_dir, branch, pm2);
  out.working_dir = expand_preset_text(tmpl.working_dir, app_dir, branch, pm2);
  out.timeout_sec = tmpl.timeout_sec > 0 ? tmpl.timeout_sec : 180;
  out.login_shell = tmpl.login_shell;
  out.confirm_before_run = tmpl.confirm_before_run;
  return out;
}

std::vector<PresetTemplate> builtin_preset_templates() {
  auto make = [](const char* name, const char* cmd, int timeout, const char* comment, const char* cwd,
                 const char* category) {
    PresetTemplate t = PresetTemplate::make_new();
    t.name = name;
    t.command = cmd;
    t.timeout_sec = timeout;
    t.login_shell = true;
    t.comment = comment;
    t.working_dir = cwd;
    t.category = category;
    return t;
  };
  return {
      make("Deploy", "git pull origin {branch} && pm2 restart {pm2}", 300, "git pull и перезапуск pm2", "{app}",
           kPresetCatDeploy),
      make("Git pull", "git pull origin {branch}", 180, "подтянуть ветку без перезапуска", "{app}",
           kPresetCatDeploy),
      make("PM2 restart", "pm2 restart {pm2}", 60, "перезапустить процесс", "{app}", kPresetCatDeploy),
      make("PM2 status", "pm2 status", 30, "список процессов", "{app}", kPresetCatDeploy),
      make("PM2 logs", "pm2 logs {pm2} --lines 120 --nostream", 30, "последние 120 строк, без follow", "{app}",
           kPresetCatDeploy),
      make("Git status", "git status -sb && echo && git log -8 --oneline", 30, "ветка и последние коммиты", "{app}",
           kPresetCatDeploy),
      make("Состояние сервера", "hostname; date; uptime; echo; df -hT; echo; free -h", 30, "диск, память, uptime", "",
           kPresetCatServer),
      make("Nginx reload", "nginx -t && (systemctl reload nginx || service nginx reload)", 30,
           "проверка конфига и reload", "", kPresetCatServer),
      make("Nginx status", "systemctl status nginx --no-pager -l || service nginx status", 30, "статус сервиса", "",
           kPresetCatServer),
  };
}

std::vector<Preset> all_presets(const std::string& app_dir, const std::string& branch, const std::string& pm2_name,
                                bool include_server) {
  std::vector<Preset> out;
  for (const auto& t : builtin_preset_templates()) {
    if (!include_server && t.category == kPresetCatServer) continue;
    auto e = expand_preset(t, app_dir, branch, pm2_name);
    out.push_back({e.name, e.command, e.timeout_sec, e.login_shell, e.comment, e.working_dir});
  }
  return out;
}

}  // namespace fatty
