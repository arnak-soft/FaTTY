#include "core/config_io.hpp"

#include "app/version.hpp"
#include "core/journal.hpp"
#include "core/util.hpp"

#include <map>
#include <set>
#include <sstream>
#include <unordered_set>
#include <nlohmann/json.hpp>

namespace fatty {
using json = nlohmann::json;

namespace {

json extra_programs_json(const std::vector<ExtraProgram>& programs) {
  json arr = json::array();
  for (const auto& p : programs) {
    arr.push_back({
        {"id", p.id},
        {"name", p.name},
        {"path", p.path},
        {"args", p.args},
    });
  }
  return arr;
}

std::vector<ExtraProgram> parse_extra_programs(const json& raw) {
  std::vector<ExtraProgram> out;
  if (!raw.is_array()) return out;
  for (const auto& item : raw) {
    if (!item.is_object()) continue;
    ExtraProgram p;
    p.id = item.value("id", "");
    p.name = trim(item.value("name", ""));
    p.path = trim(item.value("path", ""));
    p.args = item.value("args", "");
    if (p.name.empty() || p.path.empty()) continue;
    if (p.id.empty()) p.id = new_uuid();
    out.push_back(std::move(p));
  }
  return out;
}

json portable_settings(const AppSettings& settings) {
  return {
      {"confirm_before_run", settings.confirm_before_run},
      {"check_updates_on_start", settings.check_updates_on_start},
      {"putty_path", settings.putty_path},
      {"winscp_path", settings.winscp_path},
      {"ssh_path", settings.ssh_path},
      {"extra_programs", extra_programs_json(settings.extra_programs)},
      {"default_command_timeout", settings.default_command_timeout},
      {"journal_max_entries", settings.journal_max_entries},
      {"clear_output_before_run", settings.clear_output_before_run},
      {"quick_history_per_group", settings.quick_history_per_group},
      {"sort_servers_by_usage", settings.sort_servers_by_usage},
      {"advance_command_after_run", settings.advance_command_after_run},
      {"allow_short_master_password", settings.allow_short_master_password},
      {"no_master_password", settings.no_master_password},
      {"master_password_max_attempts", settings.master_password_max_attempts},
      {"master_password_lockout_minutes", settings.master_password_lockout_minutes},
      {"theme", settings.theme},
      {"terminal_font_pt", settings.terminal_font_pt},
      {"show_command_folder_column", settings.show_command_folder_column},
      {"result_fade_sec", settings.result_fade_sec},
      {"result_fade_pct", settings.result_fade_pct},
      {"notify_when_unfocused", settings.notify_when_unfocused},
      {"backup_enabled", settings.backup_enabled},
      {"health_auto", settings.health_auto},
      {"health_interval_sec", settings.health_interval_sec},
      {"health_timeout_sec", settings.health_timeout_sec},
      {"health_disk_warn", settings.health_disk_warn},
      {"health_disk_crit", settings.health_disk_crit},
      {"health_ram_warn", settings.health_ram_warn},
      {"health_ram_crit", settings.health_ram_crit},
      {"health_swap_warn", settings.health_swap_warn},
      {"health_swap_crit", settings.health_swap_crit},
      {"health_cpu_warn", settings.health_cpu_warn},
      {"health_cpu_crit", settings.health_cpu_crit},
      {"health_iowait_warn", settings.health_iowait_warn},
      {"health_iowait_crit", settings.health_iowait_crit},
      {"health_steal_warn", settings.health_steal_warn},
      {"health_steal_crit", settings.health_steal_crit},
      {"health_load_warn", settings.health_load_warn},
      {"health_load_crit", settings.health_load_crit},
      {"health_ssh_warn", settings.health_ssh_warn},
      {"health_ssh_crit", settings.health_ssh_crit},
      {"health_show_cpu", settings.health_show_cpu},
      {"health_show_ram", settings.health_show_ram},
      {"health_show_swap", settings.health_show_swap},
      {"health_show_disk", settings.health_show_disk},
      {"health_show_load", settings.health_show_load},
      {"health_show_docker", settings.health_show_docker},
      {"health_show_docker_disks", settings.health_show_docker_disks},
      {"hosting_providers", settings.hosting_providers},
  };
}

void apply_portable_settings(AppSettings& settings, const json& raw) {
  if (!raw.is_object()) return;
  settings.confirm_before_run = raw.value("confirm_before_run", settings.confirm_before_run);
  settings.check_updates_on_start = raw.value("check_updates_on_start", settings.check_updates_on_start);
  settings.putty_path = raw.value("putty_path", settings.putty_path);
  settings.winscp_path = raw.value("winscp_path", settings.winscp_path);
  settings.ssh_path = raw.value("ssh_path", settings.ssh_path);
  if (raw.contains("extra_programs")) {
    settings.extra_programs = parse_extra_programs(raw["extra_programs"]);
  }
  settings.clear_output_before_run = raw.value("clear_output_before_run", settings.clear_output_before_run);
  settings.quick_history_per_group = raw.value("quick_history_per_group", settings.quick_history_per_group);
  settings.sort_servers_by_usage = raw.value("sort_servers_by_usage", settings.sort_servers_by_usage);
  settings.advance_command_after_run = raw.value("advance_command_after_run", settings.advance_command_after_run);
  settings.allow_short_master_password =
      raw.value("allow_short_master_password", settings.allow_short_master_password);
  settings.no_master_password = raw.value("no_master_password", settings.no_master_password);
  settings.master_password_max_attempts =
      clamp_int(raw.value("master_password_max_attempts", settings.master_password_max_attempts), 0, 100);
  settings.master_password_lockout_minutes =
      clamp_int(raw.value("master_password_lockout_minutes", settings.master_password_lockout_minutes), 1, 24 * 60);
  int timeout = raw.value("default_command_timeout", settings.default_command_timeout);
  if (timeout >= 1 && timeout <= 86400) settings.default_command_timeout = timeout;
  int journal = raw.value("journal_max_entries", settings.journal_max_entries);
  if (journal >= 100 && journal <= 50000) settings.journal_max_entries = journal;
  auto theme = raw.value("theme", settings.theme);
  if (theme == "light" || theme == "dark") settings.theme = theme;
  settings.terminal_font_pt = clamp_int(raw.value("terminal_font_pt", settings.terminal_font_pt), 8, 24);
  settings.show_command_folder_column =
      raw.value("show_command_folder_column", settings.show_command_folder_column);
  settings.result_fade_sec = clamp_int(raw.value("result_fade_sec", settings.result_fade_sec), 10, 24 * 3600);
  settings.result_fade_pct = clamp_int(raw.value("result_fade_pct", settings.result_fade_pct), 0, 100);
  settings.notify_when_unfocused = raw.value("notify_when_unfocused", settings.notify_when_unfocused);
  settings.backup_enabled = raw.value("backup_enabled", settings.backup_enabled);
  settings.health_auto = raw.value("health_auto", settings.health_auto);
  settings.health_interval_sec =
      clamp_int(raw.value("health_interval_sec", settings.health_interval_sec), 300, 30 * 24 * 3600);
  settings.health_timeout_sec = clamp_int(raw.value("health_timeout_sec", settings.health_timeout_sec), 5, 120);
  settings.health_disk_warn = clamp_int(raw.value("health_disk_warn", settings.health_disk_warn), 1, 100);
  settings.health_disk_crit = clamp_int(raw.value("health_disk_crit", settings.health_disk_crit), 1, 100);
  settings.health_ram_warn = clamp_int(raw.value("health_ram_warn", settings.health_ram_warn), 1, 100);
  settings.health_ram_crit = clamp_int(raw.value("health_ram_crit", settings.health_ram_crit), 1, 100);
  settings.health_swap_warn = clamp_int(raw.value("health_swap_warn", settings.health_swap_warn), 1, 100);
  settings.health_swap_crit = clamp_int(raw.value("health_swap_crit", settings.health_swap_crit), 1, 100);
  settings.health_cpu_warn = clamp_int(raw.value("health_cpu_warn", settings.health_cpu_warn), 1, 100);
  settings.health_cpu_crit = clamp_int(raw.value("health_cpu_crit", settings.health_cpu_crit), 1, 100);
  settings.health_iowait_warn = clamp_int(raw.value("health_iowait_warn", settings.health_iowait_warn), 1, 100);
  settings.health_iowait_crit = clamp_int(raw.value("health_iowait_crit", settings.health_iowait_crit), 1, 100);
  settings.health_steal_warn = clamp_int(raw.value("health_steal_warn", settings.health_steal_warn), 1, 100);
  settings.health_steal_crit = clamp_int(raw.value("health_steal_crit", settings.health_steal_crit), 1, 100);
  settings.health_load_warn = clamp_int(raw.value("health_load_warn", settings.health_load_warn), 1, 500);
  settings.health_load_crit = clamp_int(raw.value("health_load_crit", settings.health_load_crit), 1, 500);
  settings.health_ssh_warn = clamp_int(raw.value("health_ssh_warn", settings.health_ssh_warn), 0, 100000);
  settings.health_ssh_crit = clamp_int(raw.value("health_ssh_crit", settings.health_ssh_crit), 0, 100000);
  if (settings.health_ssh_crit < settings.health_ssh_warn) settings.health_ssh_crit = settings.health_ssh_warn;
  settings.health_show_cpu = raw.value("health_show_cpu", settings.health_show_cpu);
  settings.health_show_ram = raw.value("health_show_ram", settings.health_show_ram);
  settings.health_show_swap = raw.value("health_show_swap", settings.health_show_swap);
  settings.health_show_disk = raw.value("health_show_disk", settings.health_show_disk);
  settings.health_show_load = raw.value("health_show_load", settings.health_show_load);
  settings.health_show_docker = raw.value("health_show_docker", settings.health_show_docker);
  settings.health_show_docker_disks = raw.value("health_show_docker_disks", settings.health_show_docker_disks);
  if (raw.contains("hosting_providers") && raw["hosting_providers"].is_array()) {
    for (const auto& item : raw["hosting_providers"]) {
      if (!item.is_string()) continue;
      remember_hosting_provider(settings, item.get<std::string>());
    }
  }
}

std::pair<std::string, std::string> server_key(const std::string& name, const std::string& host) {
  return {to_lower(trim(name)), to_lower(trim(host))};
}

bool server_ids_allow(const std::unordered_set<std::string>& ids, const std::string& id) {
  return ids.empty() || ids.count(id) != 0;
}

bool keep_has(const std::set<std::pair<std::string, std::string>>& keep, const std::string& name,
              const std::string& host) {
  return keep.count(server_key(name, host)) != 0;
}

json build_export_payload(const Config& config, bool include_secrets, bool include_settings,
                          const std::vector<std::string>& server_ids) {
  std::unordered_set<std::string> id_filter(server_ids.begin(), server_ids.end());
  json servers = json::array();
  for (const auto& server : config.servers) {
    if (!server_ids_allow(id_filter, server.id)) continue;
    json item = {
        {"name", server.name},
        {"host", server.host},
        {"port", server.port},
        {"username", server.username},
        {"key_path", server.key_path},
        {"health_enabled", server.health_enabled},
        {"health_ignore",
         {{"ssh", server.health_ignore.ssh},
          {"oom", server.health_ignore.oom},
          {"failed_units", server.health_ignore.failed_units},
          {"reboot", server.health_ignore.reboot},
          {"docker", server.health_ignore.docker},
          {"time", server.health_ignore.time},
          {"net", server.health_ignore.net}}},
        {"ui_colour_dark", server.ui_colour_dark},
        {"ui_colour_light", server.ui_colour_light},
        {"ui_font", server.ui_font},
        {"ui_font_pt", server.ui_font_pt},
        {"notes", server.notes},
        {"created_at", server.created_at},
        {"provider", server.provider},
        {"environment", server_environment_key(server.environment)},
        {"archived", server.archived},
        {"general_working_dir", server.general_working_dir},
        {"sftp_bookmarks", server.sftp_bookmarks},
    };
    if (include_secrets) {
      item["password"] = server.password;
    }
    servers.push_back(item);
  }
  json commands = json::array();
  for (const auto& cmd : config.commands) {
    auto* server = config.server_by_id(cmd.server_id);
    if (!server || !server_ids_allow(id_filter, server->id)) continue;
    std::string group_name;
    if (!cmd.group_id.empty()) {
      if (auto* g = config.group_by_id(cmd.group_id)) group_name = g->name;
    }
    commands.push_back({
        {"server_name", server->name},
        {"server_host", server->host},
        {"name", cmd.name},
        {"comment", cmd.comment},
        {"command", cmd.command},
        {"timeout_sec", cmd.timeout_sec},
        {"login_shell", cmd.login_shell},
        {"confirm_before_run", cmd.confirm_before_run},
        {"cd_before_run", cmd.cd_before_run},
        {"working_dir", cmd.working_dir},
        {"group", group_name},
    });
  }
  json groups = json::array();
  for (const auto& group : config.groups) {
    auto* server = config.server_by_id(group.server_id);
    if (!server || !server_ids_allow(id_filter, server->id)) continue;
    groups.push_back({
        {"server_name", server->name},
        {"server_host", server->host},
        {"name", group.name},
        {"working_dir", group.working_dir},
    });
  }
  json bundles = json::array();
  for (const auto& bundle : config.bundles) {
    auto* server = config.server_by_id(bundle.server_id);
    if (!server || !server_ids_allow(id_filter, server->id)) continue;
    json steps = json::array();
    for (const auto& cid : bundle.command_ids) {
      auto* cmd = config.command_by_id(cid);
      if (!cmd) continue;
      std::string group_name;
      if (!cmd->group_id.empty()) {
        if (auto* g = config.group_by_id(cmd->group_id)) group_name = g->name;
      }
      steps.push_back({
          {"name", cmd->name},
          {"group", group_name},
      });
    }
    if (steps.empty()) continue;
    bundles.push_back({
        {"server_name", server->name},
        {"server_host", server->host},
        {"name", bundle.name},
        {"interval_sec", bundle.interval_sec},
        {"commands", steps},
    });
  }
  json payload = {
      {"fatty_export", 1},
      {"app", kAppName},
      {"version", resolve_version()},
      {"exported_at", now_iso()},
      {"include_secrets", include_secrets},
      {"servers", servers},
      {"commands", commands},
      {"folders", groups},
      {"groups", groups},
      {"bundles", bundles},
  };
  if (include_settings) {
    payload["settings"] = portable_settings(config.settings);
  }
  return payload;
}

}  // namespace

void write_export(const std::filesystem::path& path, const Config& config, bool include_secrets,
                  bool include_settings, const std::vector<std::string>& server_ids) {
  atomic_write_text(path, build_export_payload(config, include_secrets, include_settings, server_ids).dump(2));
}

std::vector<ExportServerInfo> list_export_servers(const json& data) {
  std::vector<ExportServerInfo> out;
  std::map<std::pair<std::string, std::string>, std::size_t> index;
  json raw_servers = data.value("servers", json::array());
  if (raw_servers.is_array()) {
    for (const auto& raw : raw_servers) {
      if (!raw.is_object()) continue;
      ExportServerInfo info;
      info.name = trim(raw.value("name", ""));
      info.host = trim(raw.value("host", ""));
      if (info.name.empty() || info.host.empty()) continue;
      info.has_password = raw.contains("password") && !trim(raw.value("password", "")).empty();
      index[server_key(info.name, info.host)] = out.size();
      out.push_back(std::move(info));
    }
  }
  auto bump = [&](const json& arr, int ExportServerInfo::*field) {
    if (!arr.is_array()) return;
    for (const auto& raw : arr) {
      if (!raw.is_object()) continue;
      auto key = server_key(raw.value("server_name", ""), raw.value("server_host", ""));
      auto it = index.find(key);
      if (it == index.end()) continue;
      out[it->second].*field += 1;
    }
  };
  bump(data.value("commands", json::array()), &ExportServerInfo::command_count);
  json raw_groups = data.contains("groups") ? data["groups"] : data.value("folders", json::array());
  bump(raw_groups, &ExportServerInfo::group_count);
  bump(data.value("bundles", json::array()), &ExportServerInfo::bundle_count);
  return out;
}

json filter_export_servers(json data, const std::vector<std::pair<std::string, std::string>>& keep) {
  std::set<std::pair<std::string, std::string>> keys;
  for (const auto& [name, host] : keep) keys.insert(server_key(name, host));

  auto filter_arr = [&](json& arr, bool servers_array) {
    if (!arr.is_array()) {
      arr = json::array();
      return;
    }
    json next = json::array();
    for (auto& raw : arr) {
      if (!raw.is_object()) continue;
      std::string name = servers_array ? raw.value("name", "") : raw.value("server_name", "");
      std::string host = servers_array ? raw.value("host", "") : raw.value("server_host", "");
      if (!keep_has(keys, name, host)) continue;
      next.push_back(std::move(raw));
    }
    arr = std::move(next);
  };

  filter_arr(data["servers"], true);
  filter_arr(data["commands"], false);
  if (data.contains("groups")) filter_arr(data["groups"], false);
  if (data.contains("folders")) filter_arr(data["folders"], false);
  if (data.contains("bundles")) filter_arr(data["bundles"], false);
  return data;
}

json read_export(const std::filesystem::path& path) {
  json data;
  try {
    data = json::parse(read_text_file(path), nullptr, true, true);
  } catch (const std::exception& exc) {
    throw ConfigIOError(std::string("Не удалось прочитать файл: ") + exc.what());
  }
  if (!data.is_object()) {
    throw ConfigIOError("Неверный формат файла.");
  }
  if (data.value("fatty_export", 0) != 1) {
    throw ConfigIOError("Неподдерживаемая версия файла экспорта FaTTY.");
  }
  auto app = data.value("app", std::string(kAppName));
  if (app != kAppName) {
    throw ConfigIOError("Файл создан другим приложением.");
  }
  return data;
}

ImportResult import_into_config(Config& config, const json& data, const std::string& mode, bool import_settings) {
  if (mode != "merge" && mode != "replace") {
    throw ConfigIOError("Неизвестный режим импорта.");
  }
  ImportResult result;
  json raw_servers = data.value("servers", json::array());
  json raw_commands = data.value("commands", json::array());
  std::vector<Server> imported_servers;
  if (raw_servers.is_array()) {
    for (const auto& raw : raw_servers) {
      if (!raw.is_object()) continue;
      Server s = Server::make_new();
      s.name = trim(raw.value("name", ""));
      s.host = trim(raw.value("host", ""));
      if (s.name.empty() || s.host.empty()) continue;
      s.port = raw.value("port", 22);
      if (s.port < 1 || s.port > 65535) s.port = 22;
      s.username = trim(raw.value("username", "root"));
      if (s.username.empty()) s.username = "root";
      s.password = raw.value("password", "");
      s.key_path = raw.value("key_path", "");
      s.health_enabled = raw.value("health_enabled", true);
      if (raw.contains("health_ignore") && raw["health_ignore"].is_object()) {
        const auto& ig = raw["health_ignore"];
        s.health_ignore.ssh = ig.value("ssh", false);
        s.health_ignore.oom = ig.value("oom", false);
        s.health_ignore.failed_units = ig.value("failed_units", false);
        s.health_ignore.reboot = ig.value("reboot", false);
        s.health_ignore.docker = ig.value("docker", false);
        s.health_ignore.time = ig.value("time", false);
        s.health_ignore.net = ig.value("net", false);
      }
      {
        const auto legacy = trim(raw.value("ui_colour", ""));
        s.ui_colour_dark = trim(raw.value("ui_colour_dark", legacy));
        s.ui_colour_light = trim(raw.value("ui_colour_light", legacy));
      }
      s.ui_font = trim(raw.value("ui_font", ""));
      s.ui_font_pt = clamp_int(raw.value("ui_font_pt", 0), 0, 48);
      s.notes = raw.value("notes", "");
      s.created_at = trim(raw.value("created_at", ""));
      s.provider = trim(raw.value("provider", ""));
      s.environment = server_environment_from_key(raw.value("environment", ""));
      s.archived = raw.value("archived", false);
      s.general_working_dir = trim(raw.value("general_working_dir", ""));
      s.sftp_bookmarks = parse_sftp_bookmarks(raw.value("sftp_bookmarks", json::array()));
      imported_servers.push_back(std::move(s));
    }
  }
  struct ImpCmd {
    std::string server_name;
    std::string server_host;
    std::string group_name;
    Command cmd;
  };
  std::vector<ImpCmd> imported_commands;
  if (raw_commands.is_array()) {
    for (const auto& raw : raw_commands) {
      if (!raw.is_object()) continue;
      ImpCmd item;
      item.server_name = trim(raw.value("server_name", ""));
      item.server_host = trim(raw.value("server_host", ""));
      item.group_name = trim(raw.value("group", raw.value("folder", raw.value("folder_name", ""))));
      item.cmd = Command::make_new("");
      item.cmd.name = trim(raw.value("name", ""));
      item.cmd.comment = trim(raw.value("comment", ""));
      item.cmd.command = trim(raw.value("command", ""));
      item.cmd.timeout_sec = raw.value("timeout_sec", 180);
      if (item.cmd.timeout_sec < 1) item.cmd.timeout_sec = 180;
      item.cmd.login_shell = raw.value("login_shell", true);
      item.cmd.confirm_before_run = raw.value("confirm_before_run", true);
      item.cmd.cd_before_run = raw.value("cd_before_run", true);
      item.cmd.working_dir = trim(raw.value("working_dir", ""));
      if (item.server_name.empty() || item.server_host.empty() || item.cmd.name.empty() ||
          item.cmd.command.empty()) {
        continue;
      }
      imported_commands.push_back(std::move(item));
    }
  }
  struct ImpGroup {
    std::string server_name;
    std::string server_host;
    std::string name;
    std::string working_dir;
  };
  std::vector<ImpGroup> imported_groups;
  json raw_groups = data.contains("groups") ? data["groups"] : data.value("folders", json::array());
  if (raw_groups.is_array()) {
    for (const auto& raw : raw_groups) {
      if (!raw.is_object()) continue;
      ImpGroup item;
      item.server_name = trim(raw.value("server_name", ""));
      item.server_host = trim(raw.value("server_host", ""));
      item.name = trim(raw.value("name", ""));
      item.working_dir = trim(raw.value("working_dir", ""));
      if (item.server_name.empty() || item.server_host.empty() || item.name.empty()) continue;
      imported_groups.push_back(std::move(item));
    }
  }
  struct ImpBundle {
    std::string server_name;
    std::string server_host;
    Bundle bundle;
    std::vector<std::pair<std::string, std::string>> steps;  // group, name
  };
  std::vector<ImpBundle> imported_bundles;
  json raw_bundles = data.value("bundles", json::array());
  if (raw_bundles.is_array()) {
    for (const auto& raw : raw_bundles) {
      if (!raw.is_object()) continue;
      ImpBundle item;
      item.server_name = trim(raw.value("server_name", ""));
      item.server_host = trim(raw.value("server_host", ""));
      item.bundle = Bundle::make_new("");
      item.bundle.name = trim(raw.value("name", ""));
      item.bundle.interval_sec = clamp_int(raw.value("interval_sec", 5), 0, 3600);
      json steps = raw.value("commands", json::array());
      if (steps.is_array()) {
        for (const auto& step : steps) {
          if (step.is_string()) {
            auto name = trim(step.get<std::string>());
            if (!name.empty()) item.steps.emplace_back("", name);
            continue;
          }
          if (!step.is_object()) continue;
          auto name = trim(step.value("name", ""));
          if (name.empty()) continue;
          item.steps.emplace_back(trim(step.value("group", step.value("folder", step.value("folder_name", "")))), name);
        }
      }
      if (item.server_name.empty() || item.server_host.empty() || item.bundle.name.empty() ||
          item.steps.empty()) {
        continue;
      }
      imported_bundles.push_back(std::move(item));
    }
  }

  auto ensure_group = [&](const std::string& server_id, const std::string& name,
                          const std::string& working_dir = {}) -> std::string {
    auto want = to_lower(trim(name));
    if (want.empty() || server_id.empty()) return "";
    for (auto& g : config.groups) {
      if (g.server_id == server_id && to_lower(trim(g.name)) == want) {
        if (g.working_dir.empty() && !trim(working_dir).empty()) g.working_dir = trim(working_dir);
        return g.id;
      }
    }
    auto grp = CommandGroup::make_new(server_id, trim(name));
    grp.working_dir = trim(working_dir);
    auto id = grp.id;
    config.groups.push_back(std::move(grp));
    return id;
  };

  auto resolve_bundle_steps = [&](ImpBundle& item, const std::string& server_id) {
    item.bundle.server_id = server_id;
    item.bundle.command_ids.clear();
    for (const auto& [group_name, cmd_name] : item.steps) {
      auto group_id = group_name.empty() ? std::string() : ensure_group(server_id, group_name);
      const Command* found = nullptr;
      for (const auto& c : config.commands) {
        if (c.server_id != server_id) continue;
        if (to_lower(trim(c.name)) != to_lower(cmd_name)) continue;
        if (c.group_id != group_id) continue;
        found = &c;
        break;
      }
      if (!found) {
        for (const auto& c : config.commands) {
          if (c.server_id == server_id && to_lower(trim(c.name)) == to_lower(cmd_name)) {
            found = &c;
            break;
          }
        }
      }
      if (found) item.bundle.command_ids.push_back(found->id);
    }
  };

  auto import_bundles = [&](const std::map<std::pair<std::string, std::string>, std::string>& id_by_key,
                            bool skip_existing) {
    std::set<std::pair<std::string, std::string>> existing;
    if (skip_existing) {
      for (const auto& b : config.bundles) {
        existing.insert({b.server_id, to_lower(trim(b.name))});
      }
    }
    for (auto& item : imported_bundles) {
      auto it = id_by_key.find(server_key(item.server_name, item.server_host));
      if (it == id_by_key.end()) {
        result.bundles_skipped++;
        continue;
      }
      if (skip_existing && existing.count({it->second, to_lower(item.bundle.name)})) {
        result.bundles_skipped++;
        continue;
      }
      resolve_bundle_steps(item, it->second);
      if (item.bundle.command_ids.empty()) {
        result.bundles_skipped++;
        continue;
      }
      if (skip_existing) existing.insert({it->second, to_lower(item.bundle.name)});
      config.bundles.push_back(std::move(item.bundle));
      result.bundles_added++;
    }
  };

  if (mode == "replace") {
    result.servers_replaced = static_cast<int>(config.servers.size());
    config.servers = imported_servers;
    config.commands.clear();
    config.groups.clear();
    config.bundles.clear();
    std::map<std::pair<std::string, std::string>, std::string> id_by_key;
    for (const auto& s : imported_servers) {
      id_by_key[server_key(s.name, s.host)] = s.id;
    }
    for (const auto& group : imported_groups) {
      auto it = id_by_key.find(server_key(group.server_name, group.server_host));
      if (it != id_by_key.end()) ensure_group(it->second, group.name, group.working_dir);
    }
    for (auto& item : imported_commands) {
      auto it = id_by_key.find(server_key(item.server_name, item.server_host));
      if (it == id_by_key.end()) {
        result.commands_skipped++;
        continue;
      }
      item.cmd.server_id = it->second;
      item.cmd.group_id = ensure_group(it->second, item.group_name);
      config.commands.push_back(item.cmd);
      result.commands_added++;
    }
    import_bundles(id_by_key, false);
  } else {
    std::map<std::pair<std::string, std::string>, std::string> id_by_key;
    for (const auto& s : config.servers) {
      id_by_key[server_key(s.name, s.host)] = s.id;
    }
    for (auto& server : imported_servers) {
      auto key = server_key(server.name, server.host);
      if (id_by_key.count(key)) {
        result.servers_skipped++;
        continue;
      }
      config.servers.push_back(server);
      id_by_key[key] = server.id;
      result.servers_added++;
    }
    for (const auto& group : imported_groups) {
      auto it = id_by_key.find(server_key(group.server_name, group.server_host));
      if (it != id_by_key.end()) ensure_group(it->second, group.name, group.working_dir);
    }
    std::set<std::pair<std::string, std::string>> existing_cmds;
    for (const auto& cmd : config.commands) {
      existing_cmds.insert({cmd.server_id, to_lower(trim(cmd.name))});
    }
    for (auto& item : imported_commands) {
      auto it = id_by_key.find(server_key(item.server_name, item.server_host));
      if (it == id_by_key.end()) {
        result.commands_skipped++;
        continue;
      }
      auto cmd_key = std::make_pair(it->second, to_lower(trim(item.cmd.name)));
      if (existing_cmds.count(cmd_key)) {
        result.commands_skipped++;
        continue;
      }
      item.cmd.server_id = it->second;
      item.cmd.group_id = ensure_group(it->second, item.group_name);
      config.commands.push_back(item.cmd);
      existing_cmds.insert(cmd_key);
      result.commands_added++;
    }
    import_bundles(id_by_key, true);
  }
  if (import_settings && data.contains("settings") && data["settings"].is_object()) {
    apply_portable_settings(config.settings, data["settings"]);
    result.settings_applied = true;
  }
  return result;
}

std::string format_import_summary(const ImportResult& result, const std::string& mode) {
  std::ostringstream ss;
  if (mode == "replace") {
    ss << "VPS заменено: " << result.servers_replaced << "\n";
  } else {
    ss << "VPS добавлено: " << result.servers_added << "\n";
    if (result.servers_skipped) {
      ss << "VPS пропущено (уже есть): " << result.servers_skipped << "\n";
    }
  }
  ss << "Команд добавлено: " << result.commands_added;
  if (result.commands_skipped) {
    ss << "\nКоманд пропущено: " << result.commands_skipped;
  }
  if (result.bundles_added || result.bundles_skipped) {
    ss << "\nСвязок добавлено: " << result.bundles_added;
    if (result.bundles_skipped) {
      ss << "\nСвязок пропущено: " << result.bundles_skipped;
    }
  }
  if (result.settings_applied) {
    ss << "\nНастройки приложения импортированы.";
  }
  return ss.str();
}

}  // namespace fatty
