#include "core/store.hpp"

#include "core/dpapi.hpp"
#include "core/paths.hpp"
#include "core/util.hpp"
#include "core/vps_backup.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <unordered_map>

namespace fatty {
using json = nlohmann::json;

namespace {

HealthAlertIgnore parse_health_ignore(const json& raw) {
  HealthAlertIgnore ig;
  if (!raw.is_object()) return ig;
  ig.ssh = raw.value("ssh", false);
  ig.oom = raw.value("oom", false);
  ig.failed_units = raw.value("failed_units", false);
  ig.reboot = raw.value("reboot", false);
  ig.docker = raw.value("docker", false);
  ig.time = raw.value("time", false);
  ig.net = raw.value("net", false);
  return ig;
}

json health_ignore_json(const HealthAlertIgnore& ig) {
  return {
      {"ssh", ig.ssh},
      {"oom", ig.oom},
      {"failed_units", ig.failed_units},
      {"reboot", ig.reboot},
      {"docker", ig.docker},
      {"time", ig.time},
      {"net", ig.net},
  };
}

}  // namespace

Server Server::make_new() {
  Server s;
  s.id = new_uuid();
  s.created_at = today_date_string();
  return s;
}

Server Server::duplicate(const std::string& new_name) const {
  Server s = *this;
  s.id = new_uuid();
  s.name = new_name;
  s.password_blob.clear();
  s.archived = false;
  s.created_at = today_date_string();
  return s;
}

namespace {

std::string normalize_ui_colour(std::string_view hex) {
  std::string s = trim(hex);
  if (s.empty()) return {};
  if (s.front() == '#') s.erase(s.begin());
  for (char& c : s) {
    if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
  }
  if (s.size() == 3) {
    s = {s[0], s[0], s[1], s[1], s[2], s[2]};
  }
  if (s.size() != 6) return {};
  for (char c : s) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    if (!ok) return {};
  }
  return "#" + s;
}

bool colour_taken(const std::vector<Server>& existing, std::string_view hex) {
  const auto want = normalize_ui_colour(hex);
  if (want.empty()) return false;
  for (const auto& s : existing) {
    if (normalize_ui_colour(s.ui_colour_dark) == want) return true;
    if (normalize_ui_colour(s.ui_colour_light) == want) return true;
  }
  return false;
}

}  // namespace

namespace {

constexpr ServerUiColourPair kServerUiPalette[] = {
    {"#2DD4BF", "#0F766E", "Бирюзовый"},
    {"#38BDF8", "#0369A1", "Небесный"},
    {"#60A5FA", "#1D4ED8", "Синий"},
    {"#818CF8", "#4338CA", "Индиго"},
    {"#A78BFA", "#6D28D9", "Фиолетовый"},
    {"#E879F9", "#A21CAF", "Фуксия"},
    {"#F472B6", "#BE185D", "Розовый"},
    {"#FB7185", "#BE123C", "Алый"},
    {"#FB923C", "#C2410C", "Оранжевый"},
    {"#FBBF24", "#B45309", "Янтарный"},
    {"#A3E635", "#4D7C0F", "Лайм"},
    {"#34D399", "#047857", "Изумруд"},
    {"#22D3EE", "#0E7490", "Циан"},
    {"#94A3B8", "#475569", "Стальной"},
    {"#FFB000", "#8B5A00", "Терминальный янтарь 1983"},
};

}  // namespace

const ServerUiColourPair* server_ui_colour_palette(std::size_t& count) {
  count = std::size(kServerUiPalette);
  return kServerUiPalette;
}

void suggest_server_ui_colours(const std::vector<Server>& existing, std::string& out_dark,
                               std::string& out_light) {
  std::size_t n = 0;
  const auto* palette = server_ui_colour_palette(n);
  for (std::size_t i = 0; i < n; ++i) {
    const auto& pair = palette[i];
    if (colour_taken(existing, pair.dark) || colour_taken(existing, pair.light)) continue;
    out_dark = pair.dark;
    out_light = pair.light;
    return;
  }
  const auto& pair = palette[existing.size() % n];
  out_dark = pair.dark;
  out_light = pair.light;
}

namespace {

bool hosting_name_eq(std::string_view a, std::string_view b) {
  return to_lower(trim(std::string(a))) == to_lower(trim(std::string(b)));
}

bool hosting_list_contains(const std::vector<std::string>& list, std::string_view name) {
  for (const auto& item : list) {
    if (hosting_name_eq(item, name)) return true;
  }
  return false;
}

}  // namespace

ServerEnvironment server_environment_from_key(std::string_view key) {
  if (key == "production") return ServerEnvironment::Production;
  if (key == "test") return ServerEnvironment::Test;
  return ServerEnvironment::Unspecified;
}

const char* server_environment_key(ServerEnvironment environment) {
  if (environment == ServerEnvironment::Production) return "production";
  if (environment == ServerEnvironment::Test) return "test";
  return "";
}

const char* server_environment_label(ServerEnvironment environment) {
  if (environment == ServerEnvironment::Production) return "Продакшен";
  if (environment == ServerEnvironment::Test) return "Тест";
  return "Не указано";
}

const std::vector<std::string>& builtin_hosting_providers() {
  static const std::vector<std::string> kBuiltins = {
      "Timeweb Cloud", "Selectel", "REG.RU",     "Beget",       "FirstVDS",   "AdminVPS",
      "FastVPS",       "Aeza",     "VDSina",     "RuVDS",       "IQHost",     "Fornex",
      "DigitalOcean",  "Hetzner",  "Contabo",    "OVHcloud",    "Vultr",      "Linode",
      "AWS",           "Google Cloud", "Azure",  "Oracle Cloud", "Cloudflare", "Hostinger",
  };
  return kBuiltins;
}

std::vector<std::string> hosting_provider_choices(const std::vector<std::string>& custom,
                                                  const std::vector<Server>& servers,
                                                  const std::string& current) {
  std::vector<std::string> out = builtin_hosting_providers();
  auto add = [&](const std::string& raw) {
    const auto name = trim(raw);
    if (name.empty() || hosting_list_contains(out, name)) return;
    out.push_back(name);
  };
  for (const auto& c : custom) add(c);
  for (const auto& s : servers) add(s.provider);
  add(current);
  return out;
}

void remember_hosting_provider(AppSettings& settings, const std::string& provider) {
  const auto name = trim(provider);
  if (name.empty()) return;
  if (hosting_list_contains(builtin_hosting_providers(), name)) return;
  if (hosting_list_contains(settings.hosting_providers, name)) return;
  settings.hosting_providers.push_back(name);
}

std::string today_date_string() {
  const auto stamp = format_unix_filename_stamp();
  // YYYYMMDD-HHMMSS → YYYY-MM-DD
  if (stamp.size() < 8) return {};
  return stamp.substr(0, 4) + "-" + stamp.substr(4, 2) + "-" + stamp.substr(6, 2);
}

Command Command::make_new(const std::string& server_id) {
  Command c;
  c.id = new_uuid();
  c.server_id = server_id;
  return c;
}

CommandGroup CommandGroup::make_new(const std::string& server_id, const std::string& name) {
  CommandGroup f;
  f.id = new_uuid();
  f.server_id = server_id;
  f.name = name;
  return f;
}

ExtraProgram ExtraProgram::make_new() {
  ExtraProgram p;
  p.id = new_uuid();
  return p;
}

Bundle Bundle::make_new(const std::string& server_id) {
  Bundle b;
  b.id = new_uuid();
  b.server_id = server_id;
  return b;
}

Command Command::duplicate(const std::string& new_name, const std::string& new_server_id) const {
  Command c = *this;
  c.id = new_uuid();
  if (!new_name.empty()) {
    c.name = new_name;
  }
  if (!new_server_id.empty()) {
    c.server_id = new_server_id;
  }
  return c;
}

std::string Command::effective_cwd(const std::string& session_cwd, std::string_view group_working_dir) const {
  if (cd_before_run) {
    auto dir = trim(working_dir);
    if (!dir.empty()) return dir;
    dir = trim(group_working_dir);
    if (!dir.empty()) return dir;
  }
  return session_cwd;
}

std::string command_run_working_dir(const Config& config, const Command& command) {
  auto dir = trim(command.working_dir);
  if (!dir.empty()) return dir;
  if (!command.group_id.empty()) {
    if (const auto* g = config.group_by_id(command.group_id)) {
      return trim(g->working_dir);
    }
    return {};
  }
  if (const auto* s = config.server_by_id(command.server_id)) {
    return trim(s->general_working_dir);
  }
  return {};
}

std::string command_display_folder(const Config& config, const Command& command) {
  if (!command.cd_before_run) return {};
  auto dir = trim(command.working_dir);
  if (!dir.empty()) return dir;
  if (!command.group_id.empty()) {
    if (const auto* g = config.group_by_id(command.group_id)) {
      dir = trim(g->working_dir);
      if (!dir.empty()) return dir;
    }
    return {};
  }
  if (const auto* s = config.server_by_id(command.server_id)) {
    return trim(s->general_working_dir);
  }
  return {};
}

std::vector<std::string> parse_sftp_bookmarks(const json& bookmarks) {
  std::vector<std::string> paths;
  if (!bookmarks.is_array()) return paths;
  for (const auto& item : bookmarks) {
    if (!item.is_string()) continue;
    const auto path = item.get<std::string>();
    if (!path.empty() && path.front() == '/' && path.find('\0') == std::string::npos &&
        std::find(paths.begin(), paths.end(), path) == paths.end()) {
      paths.push_back(path);
    }
  }
  return paths;
}

std::string normalize_remote_shell(std::string_view shell) {
  if (to_lower(trim(shell)) == "sh") return "sh";
  return "bash";
}

std::string effective_remote_shell(const Server& server, const Command& command) {
  if (!trim(command.remote_shell).empty()) return normalize_remote_shell(command.remote_shell);
  return normalize_remote_shell(server.remote_shell);
}

Server* Config::server_by_id(const std::string& id) {
  for (auto& s : servers) {
    if (s.id == id) {
      return &s;
    }
  }
  return nullptr;
}

const Server* Config::server_by_id(const std::string& id) const {
  for (const auto& s : servers) {
    if (s.id == id) {
      return &s;
    }
  }
  return nullptr;
}

Command* Config::command_by_id(const std::string& id) {
  for (auto& c : commands) {
    if (c.id == id) {
      return &c;
    }
  }
  return nullptr;
}

const Command* Config::command_by_id(const std::string& id) const {
  for (const auto& c : commands) {
    if (c.id == id) {
      return &c;
    }
  }
  return nullptr;
}

std::vector<Command> Config::commands_for(const std::string& server_id) const {
  std::vector<Command> out;
  for (const auto& c : commands) {
    if (c.server_id == server_id) {
      out.push_back(c);
    }
  }
  return out;
}

std::vector<Command> Config::commands_for(const std::string& server_id, const std::string& group_id) const {
  std::vector<Command> out;
  for (const auto& c : commands) {
    if (c.server_id == server_id && c.group_id == group_id) {
      out.push_back(c);
    }
  }
  return out;
}

std::vector<CommandGroup> Config::groups_for(const std::string& server_id) const {
  std::vector<CommandGroup> out;
  for (const auto& f : groups) {
    if (f.server_id == server_id) {
      out.push_back(f);
    }
  }
  return out;
}

CommandGroup* Config::group_by_id(const std::string& id) {
  for (auto& f : groups) {
    if (f.id == id) {
      return &f;
    }
  }
  return nullptr;
}

const CommandGroup* Config::group_by_id(const std::string& id) const {
  for (const auto& f : groups) {
    if (f.id == id) {
      return &f;
    }
  }
  return nullptr;
}

void Config::set_commands_for(const std::string& server_id, const std::vector<Command>& ordered) {
  std::vector<Command> remaining = ordered;
  std::vector<Command> rebuilt;
  for (const auto& cmd : commands) {
    if (cmd.server_id != server_id) {
      rebuilt.push_back(cmd);
    } else if (!remaining.empty()) {
      rebuilt.push_back(remaining.front());
      remaining.erase(remaining.begin());
    }
  }
  rebuilt.insert(rebuilt.end(), remaining.begin(), remaining.end());
  commands = std::move(rebuilt);
}

void Config::set_commands_for(const std::string& server_id, const std::string& group_id,
                             const std::vector<Command>& ordered) {
  std::vector<Command> remaining = ordered;
  std::vector<Command> rebuilt;
  for (const auto& cmd : commands) {
    if (cmd.server_id != server_id || cmd.group_id != group_id) {
      rebuilt.push_back(cmd);
    } else if (!remaining.empty()) {
      rebuilt.push_back(remaining.front());
      remaining.erase(remaining.begin());
    }
  }
  rebuilt.insert(rebuilt.end(), remaining.begin(), remaining.end());
  commands = std::move(rebuilt);
}

bool Config::move_command(const std::string& command_id, int delta) {
  auto* cmd = command_by_id(command_id);
  if (!cmd || delta == 0) {
    return false;
  }
  auto group = commands_for(cmd->server_id, cmd->group_id);
  int idx = -1;
  for (int i = 0; i < static_cast<int>(group.size()); ++i) {
    if (group[static_cast<std::size_t>(i)].id == command_id) {
      idx = i;
      break;
    }
  }
  int new_idx = idx + delta;
  if (idx < 0 || new_idx < 0 || new_idx >= static_cast<int>(group.size())) {
    return false;
  }
  std::swap(group[static_cast<std::size_t>(idx)], group[static_cast<std::size_t>(new_idx)]);
  set_commands_for(cmd->server_id, cmd->group_id, group);
  return true;
}

bool Config::move_server(const std::string& server_id, int delta) {
  if (delta == 0 || servers.empty()) return false;
  int idx = -1;
  for (int i = 0; i < static_cast<int>(servers.size()); ++i) {
    if (servers[static_cast<std::size_t>(i)].id == server_id) {
      idx = i;
      break;
    }
  }
  if (idx < 0) return false;
  const bool archived = servers[static_cast<std::size_t>(idx)].archived;
  std::vector<int> peers;
  int peer_pos = -1;
  for (int i = 0; i < static_cast<int>(servers.size()); ++i) {
    if (servers[static_cast<std::size_t>(i)].archived != archived) continue;
    if (i == idx) peer_pos = static_cast<int>(peers.size());
    peers.push_back(i);
  }
  const int new_pos = peer_pos + delta;
  if (peer_pos < 0 || new_pos < 0 || new_pos >= static_cast<int>(peers.size())) return false;
  std::swap(servers[static_cast<std::size_t>(peers[static_cast<std::size_t>(peer_pos)])],
            servers[static_cast<std::size_t>(peers[static_cast<std::size_t>(new_pos)])]);
  return true;
}

void Config::sort_commands_for(const std::string& server_id, const std::string& by, bool ascending) {
  sort_commands_for(server_id, "", by, ascending);
}

void Config::sort_commands_for(const std::string& server_id, const std::string& group_id, const std::string& by,
                               bool ascending) {
  auto group = commands_for(server_id, group_id);
  auto primary = [&](const Command& c) -> std::string {
    if (by == "command") return to_lower(trim(c.command));
    if (by == "comment") return to_lower(trim(c.comment));
    if (by == "folder") {
      if (c.cd_before_run) return to_lower(command_run_working_dir(*this, c));
      return {};
    }
    return to_lower(trim(c.name));
  };
  std::sort(group.begin(), group.end(), [&](const Command& a, const Command& b) {
    auto ka = primary(a);
    auto kb = primary(b);
    if (ka != kb) {
      return ascending ? ka < kb : ka > kb;
    }
    auto na = to_lower(trim(a.name));
    auto nb = to_lower(trim(b.name));
    if (na != nb) {
      return na < nb;
    }
    auto ca = to_lower(trim(a.command));
    auto cb = to_lower(trim(b.command));
    if (ca != cb) {
      return ca < cb;
    }
    return a.id < b.id;
  });
  set_commands_for(server_id, group_id, group);
}

void Config::remove_group(const std::string& group_id) {
  if (group_id.empty()) return;
  for (auto& c : commands) {
    if (c.group_id == group_id) {
      c.group_id.clear();
    }
  }
  groups.erase(std::remove_if(groups.begin(), groups.end(),
                               [&](const CommandGroup& f) { return f.id == group_id; }),
                groups.end());
}

std::vector<Bundle> Config::bundles_for(const std::string& server_id) const {
  std::vector<Bundle> out;
  for (const auto& b : bundles) {
    if (b.server_id == server_id) out.push_back(b);
  }
  return out;
}

Bundle* Config::bundle_by_id(const std::string& id) {
  for (auto& b : bundles) {
    if (b.id == id) return &b;
  }
  return nullptr;
}

const Bundle* Config::bundle_by_id(const std::string& id) const {
  for (const auto& b : bundles) {
    if (b.id == id) return &b;
  }
  return nullptr;
}

void Config::drop_command_from_bundles(const std::string& command_id) {
  if (command_id.empty()) return;
  for (auto& b : bundles) {
    b.command_ids.erase(std::remove(b.command_ids.begin(), b.command_ids.end(), command_id),
                        b.command_ids.end());
  }
}

void Config::drop_server_bundles(const std::string& server_id) {
  bundles.erase(std::remove_if(bundles.begin(), bundles.end(),
                               [&](const Bundle& b) { return b.server_id == server_id; }),
                bundles.end());
}

BackupJob* Config::backup_job_by_id(const std::string& id) {
  for (auto& j : backup_jobs) {
    if (j.id == id) return &j;
  }
  return nullptr;
}

const BackupJob* Config::backup_job_by_id(const std::string& id) const {
  for (const auto& j : backup_jobs) {
    if (j.id == id) return &j;
  }
  return nullptr;
}

std::vector<BackupJob> Config::backup_jobs_for(const std::string& server_id) const {
  std::vector<BackupJob> out;
  for (const auto& j : backup_jobs) {
    if (j.source_server_id == server_id) out.push_back(j);
  }
  return out;
}

void Config::drop_server_backup_jobs(const std::string& server_id) {
  backup_jobs.erase(std::remove_if(backup_jobs.begin(), backup_jobs.end(),
                                   [&](const BackupJob& j) {
                                     return j.source_server_id == server_id || j.dest_server_id == server_id;
                                   }),
                    backup_jobs.end());
}

void Config::erase_server(const std::string& server_id) {
  servers.erase(std::remove_if(servers.begin(), servers.end(),
                               [&](const Server& s) { return s.id == server_id; }),
                servers.end());
  commands.erase(std::remove_if(commands.begin(), commands.end(),
                                [&](const Command& c) { return c.server_id == server_id; }),
                 commands.end());
  groups.erase(std::remove_if(groups.begin(), groups.end(),
                              [&](const CommandGroup& g) { return g.server_id == server_id; }),
               groups.end());
  drop_server_bundles(server_id);
  drop_server_backup_jobs(server_id);
  settings.last_group_by_server.erase(server_id);
  if (settings.last_server_id == server_id) settings.last_server_id.clear();
  const std::string prefix = server_id + "\x1f";
  for (auto it = settings.quick_history.begin(); it != settings.quick_history.end();) {
    if (it->first == server_id || it->first.rfind(prefix, 0) == 0) {
      it = settings.quick_history.erase(it);
    } else {
      ++it;
    }
  }
}

namespace {

int json_int(const json& j, const char* key, int def, int lo, int hi) {
  if (!j.contains(key)) {
    return def;
  }
  try {
    return clamp_int(j.at(key).get<int>(), lo, hi);
  } catch (...) {
    return def;
  }
}

VaultMeta parse_vault(const json& raw, bool& ok) {
  VaultMeta meta;
  ok = false;
  if (!raw.is_object()) {
    return meta;
  }
  meta.salt = raw.value("salt", "");
  meta.verifier = raw.value("verifier", "");
  if (meta.salt.empty() || meta.verifier.empty()) {
    return meta;
  }
  try {
    meta.iterations = raw.value("iterations", kKdfIterations);
  } catch (...) {
    meta.iterations = kKdfIterations;
  }
  meta.iterations = std::max(100000, meta.iterations);
  meta.kdf = raw.value("kdf", std::string(kKdfName));
  ok = true;
  return meta;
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

std::map<std::string, std::map<std::string, int>> parse_column_widths(const json& raw) {
  std::map<std::string, std::map<std::string, int>> result;
  if (!raw.is_object()) {
    return result;
  }
  for (auto it = raw.begin(); it != raw.end(); ++it) {
    if (!it.value().is_object()) {
      continue;
    }
    std::map<std::string, int> parsed;
    for (auto col = it.value().begin(); col != it.value().end(); ++col) {
      try {
        int width = col.value().get<int>();
        if (width > 0) {
          parsed[col.key()] = width;
        }
      } catch (...) {
      }
    }
    if (!parsed.empty()) {
      result[it.key()] = std::move(parsed);
    }
  }
  return result;
}

std::map<std::string, std::vector<std::string>> parse_column_order(const json& raw) {
  std::map<std::string, std::vector<std::string>> result;
  if (!raw.is_object()) {
    return result;
  }
  for (auto it = raw.begin(); it != raw.end(); ++it) {
    if (!it.value().is_array()) continue;
    std::vector<std::string> ids;
    for (const auto& item : it.value()) {
      if (!item.is_string()) continue;
      auto id = trim(item.get<std::string>());
      if (!id.empty()) ids.push_back(std::move(id));
    }
    if (!ids.empty()) result[it.key()] = std::move(ids);
  }
  return result;
}

}  // namespace

Config load_config() {
  try {
    return load_config_from(config_path());
  } catch (const std::exception& exc) {
    log_error(std::string("load_config: ") + exc.what());
    throw;
  }
}

Config load_config_from(const std::filesystem::path& path) {
  Config cfg;
  if (!std::filesystem::exists(path)) {
    cfg.needs_migration = true;
    cfg.presets = builtin_preset_templates();
    return cfg;
  }
  json data;
  try {
    data = json::parse(read_text_file(path), nullptr, true, true);
  } catch (const std::exception& exc) {
    log_error(std::string("load_config_from parse: ") + path.string() + ": " + exc.what());
    throw;
  }
  if (!data.is_object()) {
    const char* msg = "load_config_from: корень конфига не объект";
    log_error(msg);
    throw std::runtime_error(msg);
  }
  bool vault_ok = false;
  cfg.vault = parse_vault(data.value("vault", json::object()), vault_ok);
  cfg.has_vault = vault_ok;
  for (const auto& raw : data.value("servers", json::array())) {
    Server s;
    s.id = raw.value("id", new_uuid());
    s.name = raw.value("name", "");
    s.host = raw.value("host", "");
    s.port = raw.value("port", 22);
    s.username = raw.value("username", "root");
    s.password_blob = raw.value("password_vault", "");
    s.key_path = raw.value("key_path", "");
    s.remote_shell = normalize_remote_shell(raw.value("remote_shell", std::string("bash")));
    s.health_enabled = raw.value("health_enabled", true);
    s.health_ignore = parse_health_ignore(raw.value("health_ignore", json::object()));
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
    s.app_dir = trim(raw.value("app_dir", ""));
    s.git_branch = trim(raw.value("git_branch", ""));
    s.pm2_name = trim(raw.value("pm2_name", ""));
    const std::string legacy = raw.value("password_encrypted", "");
    if (!vault_ok && !legacy.empty()) {
      try {
        s.password = dpapi_unprotect(legacy);
      } catch (const std::exception& exc) {
        log_error(std::string("load_config: DPAPI password: ") + exc.what());
        s.password.clear();
      } catch (...) {
        log_error("load_config: DPAPI password: unknown error");
        s.password.clear();
      }
    }
    cfg.servers.push_back(std::move(s));
  }
  for (const auto& raw : data.value("commands", json::array())) {
    Command c;
    c.id = raw.value("id", new_uuid());
    c.name = raw.value("name", "");
    c.comment = raw.value("comment", "");
    c.server_id = raw.value("server_id", "");
    c.command = raw.value("command", "");
    c.group_id = raw.value("group_id", raw.value("folder_id", ""));
    c.working_dir = trim(raw.value("working_dir", ""));
    c.timeout_sec = raw.value("timeout_sec", 180);
    c.login_shell = raw.value("login_shell", true);
    c.confirm_before_run = raw.value("confirm_before_run", true);
    c.cd_before_run = raw.value("cd_before_run", true);
    if (raw.contains("remote_shell") && raw["remote_shell"].is_string()) {
      c.remote_shell = normalize_remote_shell(raw["remote_shell"].get<std::string>());
    }
    cfg.commands.push_back(std::move(c));
  }
  json groups_raw =
      data.contains("groups") ? data["groups"] : data.value("folders", json::array());
  if (!groups_raw.is_array()) groups_raw = json::array();
  for (const auto& raw : groups_raw) {
    if (!raw.is_object()) continue;
    CommandGroup g;
    g.id = raw.value("id", new_uuid());
    g.server_id = raw.value("server_id", "");
    g.name = trim(raw.value("name", ""));
    g.working_dir = trim(raw.value("working_dir", ""));
    if (g.name.empty() || g.server_id.empty()) continue;
    cfg.groups.push_back(std::move(g));
  }
  for (const auto& raw : data.value("bundles", json::array())) {
    if (!raw.is_object()) continue;
    Bundle b;
    b.id = raw.value("id", new_uuid());
    if (b.id.empty()) b.id = new_uuid();
    b.name = trim(raw.value("name", ""));
    b.server_id = raw.value("server_id", "");
    b.interval_sec = json_int(raw, "interval_sec", 5, 0, 3600);
    if (raw.contains("command_ids") && raw["command_ids"].is_array()) {
      for (const auto& id : raw["command_ids"]) {
        if (!id.is_string()) continue;
        auto cid = trim(id.get<std::string>());
        if (!cid.empty()) b.command_ids.push_back(std::move(cid));
      }
    }
    if (b.server_id.empty()) continue;
    cfg.bundles.push_back(std::move(b));
  }
  for (const auto& raw : data.value("backup_jobs", json::array())) {
    if (!raw.is_object()) continue;
    BackupJob j;
    j.id = raw.value("id", new_uuid());
    if (j.id.empty()) j.id = new_uuid();
    j.name = trim(raw.value("name", ""));
    j.enabled = raw.value("enabled", false);
    j.source_server_id = trim(raw.value("source_server_id", ""));
    j.kind = backup_kind_from_key(raw.value("kind", std::string("files")));
    if (raw.contains("paths") && raw["paths"].is_array()) {
      for (const auto& p : raw["paths"]) {
        if (!p.is_string()) continue;
        auto t = trim(p.get<std::string>());
        if (!t.empty()) j.paths.push_back(std::move(t));
      }
    }
    if (raw.contains("exclude_globs") && raw["exclude_globs"].is_array()) {
      for (const auto& p : raw["exclude_globs"]) {
        if (!p.is_string()) continue;
        auto t = trim(p.get<std::string>());
        if (!t.empty()) j.exclude_globs.push_back(std::move(t));
      }
    }
    j.db_engine = backup_db_engine_from_key(raw.value("db_engine", std::string("postgres")));
    j.db_name = trim(raw.value("db_name", ""));
    j.db_user = trim(raw.value("db_user", ""));
    j.db_password_blob = raw.value("db_password_vault", "");
    if (!vault_ok) {
      const std::string db_enc = raw.value("db_password_encrypted", "");
      if (!db_enc.empty()) {
        try {
          j.db_password = dpapi_unprotect(db_enc);
        } catch (const std::exception& exc) {
          log_error(std::string("load_config: DPAPI db_password: ") + exc.what());
          j.db_password.clear();
        } catch (...) {
          log_error("load_config: DPAPI db_password: unknown error");
          j.db_password.clear();
        }
      }
    }
    j.db_port = clamp_int(raw.value("db_port", 0), 0, 65535);
    j.docker_container = trim(raw.value("docker_container", ""));
    j.dest_kind = backup_dest_from_key(raw.value("dest_kind", std::string("same_vps")));
    j.dest_path = trim(raw.value("dest_path", ""));
    j.dest_server_id = trim(raw.value("dest_server_id", ""));
    j.schedule_mode = backup_schedule_from_key(raw.value("schedule_mode", std::string("client")));
    j.interval_sec = json_int(raw, "interval_sec", 86400, kBackupIntervalMinSec, kBackupIntervalMaxSec);
    j.cron_installed = raw.value("cron_installed", false);
    if (raw.contains("cron_utc_offset_minutes") && raw["cron_utc_offset_minutes"].is_number_integer()) {
      const auto offset = raw["cron_utc_offset_minutes"].get<int>();
      if (offset >= -14 * 60 && offset <= 14 * 60) j.cron_utc_offset_minutes = offset;
    }
    j.cron_interval_sec = json_int(raw, "cron_interval_sec", 0, 0, kBackupIntervalMaxSec);
    j.last_cron_result_unix = std::max(0.0, raw.value("last_cron_result_unix", 0.0));
    try {
      j.max_total_bytes = std::max<std::int64_t>(kBackupMaxTotalMinBytes, raw.value("max_total_bytes", j.max_total_bytes));
    } catch (...) {
    }
    j.overflow_at_pct = json_int(raw, "overflow_at_pct", 80, 1, 100);
    j.overflow_actions.clear();
    if (raw.contains("overflow_actions") && raw["overflow_actions"].is_array()) {
      for (const auto& a : raw["overflow_actions"]) {
        if (!a.is_string()) continue;
        j.overflow_actions.push_back(backup_action_from_key(a.get<std::string>()));
      }
    }
    if (j.overflow_actions.empty()) {
      j.overflow_actions = {BackupOverflowAction::Warn, BackupOverflowAction::DeleteOldest};
    }
    j.stride_delete = json_int(raw, "stride_delete", 3, 1, 100);
    j.stride_keep = json_int(raw, "stride_keep", 1, 1, 100);
    try {
      j.delete_bytes_amount = std::max<std::int64_t>(0, raw.value("delete_bytes_amount", j.delete_bytes_amount));
      j.max_single_archive_bytes =
          std::max<std::int64_t>(0, raw.value("max_single_archive_bytes", j.max_single_archive_bytes));
      j.min_dest_free_bytes = std::max<std::int64_t>(0, raw.value("min_dest_free_bytes", j.min_dest_free_bytes));
      j.last_run_unix = std::max(0.0, raw.value("last_run_unix", 0.0));
      j.last_archive_bytes = std::max<std::int64_t>(0, raw.value("last_archive_bytes", 0));
    } catch (...) {
    }
    j.last_status = raw.value("last_status", "");
    j.last_error = raw.value("last_error", "");
    j.last_archive_name = raw.value("last_archive_name", "");
    const bool latest_succeeded = j.last_status == "ok" || j.last_status == "warned";
    if (const auto it = raw.find("last_success_duration_sec"); it != raw.end() && it->is_number()) {
      const auto seconds = it->get<double>();
      if (seconds >= 0) j.last_success_duration_sec = seconds;
    }
    j.last_success_unix = std::max(0.0, raw.value("last_success_unix",
        latest_succeeded && !j.last_archive_name.empty() ? j.last_run_unix : 0.0));
    clamp_backup_job(j);
    if (j.source_server_id.empty()) continue;
    cfg.backup_jobs.push_back(std::move(j));
  }
  if (data.contains("presets") && data["presets"].is_array()) {
    for (const auto& raw : data["presets"]) {
      if (!raw.is_object()) continue;
      PresetTemplate t;
      t.id = raw.value("id", "");
      if (t.id.empty()) t.id = new_uuid();
      t.name = trim(raw.value("name", ""));
      if (t.name.empty()) continue;
      t.comment = raw.value("comment", "");
      t.command = raw.value("command", "");
      t.working_dir = trim(raw.value("working_dir", ""));
      t.category = normalize_preset_category(raw.value("category", std::string(kPresetCatDeploy)));
      t.timeout_sec = clamp_int(raw.value("timeout_sec", 180), 1, 86400);
      t.login_shell = raw.value("login_shell", true);
      t.confirm_before_run = raw.value("confirm_before_run", true);
      cfg.presets.push_back(std::move(t));
    }
  } else {
    cfg.presets = builtin_preset_templates();
  }
  json settings_raw = data.value("settings", json::object());
  auto& st = cfg.settings;
  st.confirm_before_run = settings_raw.value("confirm_before_run", true);
  st.check_updates_on_start = settings_raw.value("check_updates_on_start", true);
  try {
    st.last_update_check = std::max(0.0, settings_raw.value("last_update_check", 0.0));
  } catch (...) {
    st.last_update_check = 0.0;
  }
  st.skipped_update_version = settings_raw.value("skipped_update_version", "");
  st.last_seen_version = settings_raw.value("last_seen_version", "");
  st.window_geometry = settings_raw.value("window_geometry", "");
  st.window_state = settings_raw.value("window_state", "normal");
  if (st.window_state != "normal" && st.window_state != "zoomed") {
    st.window_state = "normal";
  }
  st.sash_pos = std::max(0, settings_raw.value("sash_pos", 0));
  st.vsash_pos = std::max(0, settings_raw.value("vsash_pos", 0));
  st.last_server_id = settings_raw.value("last_server_id", "");
  st.last_command_id = settings_raw.value("last_command_id", "");
  if (settings_raw.contains("dialog_geometry") && settings_raw["dialog_geometry"].is_object()) {
    for (auto it = settings_raw["dialog_geometry"].begin(); it != settings_raw["dialog_geometry"].end(); ++it) {
      if (it.value().is_string()) {
        std::string v = it.value().get<std::string>();
        if (v.find('x') != std::string::npos) {
          st.dialog_geometry[it.key()] = trim(v);
        }
      }
    }
  }
  st.column_widths = parse_column_widths(settings_raw.value("column_widths", json::object()));
  st.column_order = parse_column_order(settings_raw.value("column_order", json::object()));
  st.putty_path = settings_raw.value("putty_path", "");
  st.winscp_path = settings_raw.value("winscp_path", "");
  st.ssh_path = settings_raw.value("ssh_path", "");
  st.extra_programs = parse_extra_programs(settings_raw.value("extra_programs", json::array()));
  st.default_command_timeout = json_int(settings_raw, "default_command_timeout", 180, 1, 86400);
  st.journal_max_entries = json_int(settings_raw, "journal_max_entries", 5000, 100, 50000);
  st.clear_output_before_run = settings_raw.value("clear_output_before_run", false);
  st.quick_history_per_group = settings_raw.value("quick_history_per_group", false);
  st.sort_servers_by_usage = settings_raw.value("sort_servers_by_usage", false);
  {
    json qh = settings_raw.value("quick_history", json::object());
    if (qh.is_object()) {
      for (auto it = qh.begin(); it != qh.end(); ++it) {
        if (!it.value().is_array()) continue;
        std::vector<std::string> cmds;
        for (const auto& item : it.value()) {
          if (!item.is_string()) continue;
          auto cmd = trim(item.get<std::string>());
          if (cmd.empty()) continue;
          cmds.push_back(std::move(cmd));
        }
        if (!cmds.empty()) st.quick_history[it.key()] = std::move(cmds);
      }
    }
  }
  st.automation_to_shell_when_connected = settings_raw.value("automation_to_shell_when_connected", true);
  st.shell_follow_command_cwd = settings_raw.value("shell_follow_command_cwd", true);
  st.advance_command_after_run = settings_raw.value("advance_command_after_run", true);
  st.allow_short_master_password = settings_raw.value("allow_short_master_password", false);
  st.no_master_password = settings_raw.value("no_master_password", false);
  st.master_password_max_attempts = json_int(settings_raw, "master_password_max_attempts", 5, 0, 100);
  st.master_password_lockout_minutes = json_int(settings_raw, "master_password_lockout_minutes", 20, 1, 24 * 60);
  st.theme = settings_raw.value("theme", std::string("dark"));
  if (st.theme != "light" && st.theme != "dark") {
    st.theme = "dark";
  }
  st.terminal_font_pt = json_int(settings_raw, "terminal_font_pt", 10, 8, 24);
  // Старый дефолт 12 писался в конфиг, даже если размер не выбирали вручную.
  if (!settings_raw.value("terminal_font_default_10", false) && st.terminal_font_pt == 12) {
    st.terminal_font_pt = 10;
  }
  st.show_command_folder_column = settings_raw.value("show_command_folder_column", true);
  st.extended_command_columns = settings_raw.value("extended_command_columns", false);
  st.console_collapsed = settings_raw.value("console_collapsed", false);
  st.result_fade_sec = clamp_int(settings_raw.value("result_fade_sec", 180), 10, 24 * 3600);
  st.result_fade_pct = clamp_int(settings_raw.value("result_fade_pct", 55), 0, 100);
  st.notify_when_unfocused = settings_raw.value("notify_when_unfocused", true);
  st.backup_enabled = settings_raw.value("backup_enabled", true);
  try {
    st.last_backup = std::max(0.0, settings_raw.value("last_backup", 0.0));
  } catch (...) {
    st.last_backup = 0.0;
  }
  st.workspace_mode = settings_raw.value("workspace_mode", std::string("commands"));
  if (st.workspace_mode != "commands" && st.workspace_mode != "health" && st.workspace_mode != "backup" &&
      st.workspace_mode != "files") {
    st.workspace_mode = "commands";
  }
  st.backup_show_all_servers = settings_raw.value("backup_show_all_servers", false);
  if (const auto items = settings_raw.find("journal_filter_presets");
      items != settings_raw.end() && items->is_array()) {
    for (const auto& item : *items) {
      if (!item.is_object()) continue;
      const auto str = [&](const char* key) {
        const auto value = item.find(key);
        return value != item.end() && value->is_string() ? value->get<std::string>() : std::string{};
      };
      auto name = trim(str("name"));
      if (name.empty()) continue;
      st.journal_filter_presets.push_back({std::move(name), str("server_key"), str("server_label"), str("query"),
          json_int(item, "result", 0, 0, 3), json_int(item, "period", 0, 0, 3), str("from_date"),
          str("through_date")});
    }
  }
  if (settings_raw.contains("todos") && settings_raw["todos"].is_array()) {
    for (const auto& item : settings_raw["todos"]) {
      if (!item.is_object()) continue;
      TodoItem t;
      t.id = trim(item.value("id", ""));
      if (t.id.empty()) t.id = new_uuid();
      t.text = clip(trim(item.value("text", "")), 200);
      if (t.text.empty()) continue;
      t.done = item.value("done", false);
      st.todos.push_back(std::move(t));
    }
  }
  st.ok_run_tally = std::max(0, settings_raw.value("ok_run_tally", 0));
  st.ok_run_100_seen = settings_raw.value("ok_run_100_seen", false);
  if (settings_raw.contains("hosting_providers") && settings_raw["hosting_providers"].is_array()) {
    for (const auto& item : settings_raw["hosting_providers"]) {
      if (!item.is_string()) continue;
      const auto name = trim(item.get<std::string>());
      if (name.empty() || hosting_list_contains(st.hosting_providers, name)) continue;
      if (hosting_list_contains(builtin_hosting_providers(), name)) continue;
      st.hosting_providers.push_back(name);
    }
  }
  json last_group_raw = settings_raw.value("last_group_by_server", json::object());
  if (!last_group_raw.is_object()) last_group_raw = json::object();
  if (last_group_raw.empty() && settings_raw.contains("last_folder_by_server")) {
    last_group_raw = settings_raw["last_folder_by_server"];
  }
  if (last_group_raw.is_object()) {
    for (auto it = last_group_raw.begin(); it != last_group_raw.end(); ++it) {
      if (it.value().is_string()) {
        st.last_group_by_server[it.key()] = it.value().get<std::string>();
      }
    }
  }
  st.health_auto = settings_raw.value("health_auto", false);
  st.health_interval_sec = json_int(settings_raw, "health_interval_sec", 86400, 300, 30 * 24 * 3600);
  st.health_timeout_sec = json_int(settings_raw, "health_timeout_sec", 20, 5, 120);
  st.health_disk_warn = json_int(settings_raw, "health_disk_warn", 80, 1, 100);
  st.health_disk_crit = json_int(settings_raw, "health_disk_crit", 90, 1, 100);
  st.health_ram_warn = json_int(settings_raw, "health_ram_warn", 80, 1, 100);
  st.health_ram_crit = json_int(settings_raw, "health_ram_crit", 90, 1, 100);
  st.health_swap_warn = json_int(settings_raw, "health_swap_warn", 50, 1, 100);
  st.health_swap_crit = json_int(settings_raw, "health_swap_crit", 80, 1, 100);
  st.health_cpu_warn = json_int(settings_raw, "health_cpu_warn", 80, 1, 100);
  st.health_cpu_crit = json_int(settings_raw, "health_cpu_crit", 95, 1, 100);
  st.health_iowait_warn = json_int(settings_raw, "health_iowait_warn", 25, 1, 100);
  st.health_iowait_crit = json_int(settings_raw, "health_iowait_crit", 50, 1, 100);
  st.health_steal_warn = json_int(settings_raw, "health_steal_warn", 15, 1, 100);
  st.health_steal_crit = json_int(settings_raw, "health_steal_crit", 30, 1, 100);
  st.health_load_warn = json_int(settings_raw, "health_load_warn", 100, 1, 500);
  st.health_load_crit = json_int(settings_raw, "health_load_crit", 150, 1, 500);
  st.health_ssh_warn = json_int(settings_raw, "health_ssh_warn", kHealthSshFailWarn, 0, 100000);
  st.health_ssh_crit = json_int(settings_raw, "health_ssh_crit", kHealthSshFailCrit, 0, 100000);
  if (st.health_ssh_crit < st.health_ssh_warn) st.health_ssh_crit = st.health_ssh_warn;
  st.health_show_cpu = settings_raw.value("health_show_cpu", true);
  st.health_show_ram = settings_raw.value("health_show_ram", true);
  st.health_show_swap = settings_raw.value("health_show_swap", true);
  st.health_show_disk = settings_raw.value("health_show_disk", true);
  st.health_show_load = settings_raw.value("health_show_load", true);
  st.health_show_docker = settings_raw.value("health_show_docker", false);
  st.health_show_docker_disks = settings_raw.value("health_show_docker_disks", false);
  if (vault_ok) {
    cfg.needs_migration = false;
    st.no_master_password = false;
  } else {
    cfg.needs_migration = !st.no_master_password;
  }
  return cfg;
}

void unlock_secrets(Config& config, const SessionVault& vault) {
  if (!vault.unlocked()) {
    throw VaultLocked("Хранилище заблокировано");
  }
  for (auto& server : config.servers) {
    if (!server.password_blob.empty()) {
      server.password = vault.decrypt_secret(server.password_blob);
    }
  }
  for (auto& job : config.backup_jobs) {
    if (!job.db_password_blob.empty()) {
      job.db_password = vault.decrypt_secret(job.db_password_blob);
    }
  }
}

void save_config(Config& config, SessionVault& vault) {
  save_config_to(config, vault, config_path());
}

namespace {

json config_payload(const Config& config, const SessionVault* vault, bool saving) {
  json payload;
  if (vault) {
    payload["vault"] = {
        {"kdf", vault->meta()->kdf},
        {"iterations", vault->meta()->iterations},
        {"salt", vault->meta()->salt},
        {"verifier", vault->meta()->verifier},
    };
  }
  payload["servers"] = json::array();
  for (const auto& s : config.servers) {
    json item = {
        {"id", s.id},
        {"name", s.name},
        {"host", s.host},
        {"port", s.port},
        {"username", s.username},
        {"key_path", s.key_path},
        {"remote_shell", normalize_remote_shell(s.remote_shell)},
        {"health_enabled", s.health_enabled},
        {"health_ignore", health_ignore_json(s.health_ignore)},
        {"ui_colour_dark", s.ui_colour_dark},
        {"ui_colour_light", s.ui_colour_light},
        {"ui_font", s.ui_font},
        {"ui_font_pt", s.ui_font_pt},
        {"notes", s.notes},
        {"created_at", s.created_at},
        {"provider", s.provider},
        {"environment", server_environment_key(s.environment)},
        {"archived", s.archived},
        {"general_working_dir", s.general_working_dir},
        {"sftp_bookmarks", s.sftp_bookmarks},
        {"app_dir", s.app_dir},
        {"git_branch", s.git_branch},
        {"pm2_name", s.pm2_name},
    };
    if (vault) {
      item["password_vault"] = s.password.empty() ? "" : vault->encrypt_secret(s.password);
    } else if (saving) {
      item["password_vault"] = "";
      item["password_encrypted"] = s.password.empty() ? "" : dpapi_protect(s.password);
    }
    payload["servers"].push_back(std::move(item));
  }
  payload["commands"] = json::array();
  for (const auto& c : config.commands) {
    json cmd = {
        {"id", c.id},
        {"name", c.name},
        {"comment", c.comment},
        {"server_id", c.server_id},
        {"command", c.command},
        {"group_id", c.group_id},
        {"working_dir", c.working_dir},
        {"timeout_sec", c.timeout_sec},
        {"login_shell", c.login_shell},
        {"confirm_before_run", c.confirm_before_run},
        {"cd_before_run", c.cd_before_run},
    };
    if (!trim(c.remote_shell).empty()) {
      cmd["remote_shell"] = normalize_remote_shell(c.remote_shell);
    }
    payload["commands"].push_back(std::move(cmd));
  }
  payload["groups"] = json::array();
  for (const auto& g : config.groups) {
    payload["groups"].push_back({
        {"id", g.id},
        {"server_id", g.server_id},
        {"name", g.name},
        {"working_dir", g.working_dir},
    });
  }
  payload["bundles"] = json::array();
  for (const auto& b : config.bundles) {
    json item = json::object();
    item["id"] = b.id;
    item["name"] = b.name;
    item["server_id"] = b.server_id;
    item["interval_sec"] = b.interval_sec;
    item["command_ids"] = b.command_ids;
    payload["bundles"].push_back(std::move(item));
  }
  payload["presets"] = json::array();
  for (const auto& t : config.presets) {
    payload["presets"].push_back({
        {"id", t.id},
        {"name", t.name},
        {"comment", t.comment},
        {"command", t.command},
        {"working_dir", t.working_dir},
        {"category", normalize_preset_category(t.category)},
        {"timeout_sec", t.timeout_sec},
        {"login_shell", t.login_shell},
        {"confirm_before_run", t.confirm_before_run},
    });
  }
  payload["backup_jobs"] = json::array();
  for (const auto& j : config.backup_jobs) {
    json actions = json::array();
    for (auto a : j.overflow_actions) actions.push_back(backup_action_key(a));
    json item = {
        {"id", j.id},
        {"name", j.name},
        {"enabled", j.enabled},
        {"source_server_id", j.source_server_id},
        {"kind", backup_kind_key(j.kind)},
        {"paths", j.paths},
        {"exclude_globs", j.exclude_globs},
        {"db_engine", backup_db_engine_key(j.db_engine)},
        {"db_name", j.db_name},
        {"db_user", j.db_user},
        {"db_port", j.db_port},
        {"docker_container", j.docker_container},
        {"dest_kind", backup_dest_key(j.dest_kind)},
        {"dest_path", j.dest_path},
        {"dest_server_id", j.dest_server_id},
        {"schedule_mode", backup_schedule_key(j.schedule_mode)},
        {"interval_sec", j.interval_sec},
        {"cron_installed", j.cron_installed},
        {"cron_interval_sec", j.cron_interval_sec},
        {"last_cron_result_unix", j.last_cron_result_unix},
        {"max_total_bytes", j.max_total_bytes},
        {"overflow_at_pct", j.overflow_at_pct},
        {"overflow_actions", actions},
        {"stride_delete", j.stride_delete},
        {"stride_keep", j.stride_keep},
        {"delete_bytes_amount", j.delete_bytes_amount},
        {"max_single_archive_bytes", j.max_single_archive_bytes},
        {"min_dest_free_bytes", j.min_dest_free_bytes},
        {"last_run_unix", j.last_run_unix},
        {"last_status", j.last_status},
        {"last_error", j.last_error},
        {"last_success_unix", j.last_success_unix},
        {"last_archive_name", j.last_archive_name},
        {"last_archive_bytes", j.last_archive_bytes},
    };
    if (j.cron_utc_offset_minutes) item["cron_utc_offset_minutes"] = *j.cron_utc_offset_minutes;
    if (j.last_success_duration_sec) item["last_success_duration_sec"] = *j.last_success_duration_sec;
    if (vault) {
      item["db_password_vault"] =
          j.db_password.empty() ? j.db_password_blob : vault->encrypt_secret(j.db_password);
    } else if (saving) {
      item["db_password_vault"] = "";
      item["db_password_encrypted"] = j.db_password.empty() ? "" : dpapi_protect(j.db_password);
    }
    payload["backup_jobs"].push_back(std::move(item));
  }
  json todos_json = json::array();
  for (const auto& t : config.settings.todos) {
    todos_json.push_back({{"id", t.id}, {"text", t.text}, {"done", t.done}});
  }
  json filter_presets = json::array();
  for (const auto& preset : config.settings.journal_filter_presets) {
    filter_presets.push_back({{"name", preset.name}, {"server_key", preset.server_key},
        {"server_label", preset.server_label}, {"query", preset.query}, {"result", preset.result},
        {"period", preset.period}, {"from_date", preset.from_date}, {"through_date", preset.through_date}});
  }
  json settings = {
      {"confirm_before_run", config.settings.confirm_before_run},
      {"check_updates_on_start", config.settings.check_updates_on_start},
      {"last_update_check", config.settings.last_update_check},
      {"skipped_update_version", config.settings.skipped_update_version},
      {"last_seen_version", config.settings.last_seen_version},
      {"window_geometry", config.settings.window_geometry},
      {"window_state", config.settings.window_state},
      {"sash_pos", config.settings.sash_pos},
      {"vsash_pos", config.settings.vsash_pos},
      {"last_server_id", config.settings.last_server_id},
      {"last_command_id", config.settings.last_command_id},
      {"dialog_geometry", config.settings.dialog_geometry},
      {"column_widths", config.settings.column_widths},
      {"column_order", config.settings.column_order},
      {"putty_path", config.settings.putty_path},
      {"winscp_path", config.settings.winscp_path},
      {"ssh_path", config.settings.ssh_path},
      {"extra_programs", extra_programs_json(config.settings.extra_programs)},
      {"default_command_timeout", config.settings.default_command_timeout},
      {"journal_max_entries", config.settings.journal_max_entries},
      {"journal_filter_presets", std::move(filter_presets)},
      {"clear_output_before_run", config.settings.clear_output_before_run},
      {"quick_history_per_group", config.settings.quick_history_per_group},
      {"sort_servers_by_usage", config.settings.sort_servers_by_usage},
      {"quick_history", config.settings.quick_history},
      {"automation_to_shell_when_connected", config.settings.automation_to_shell_when_connected},
      {"shell_follow_command_cwd", config.settings.shell_follow_command_cwd},
      {"advance_command_after_run", config.settings.advance_command_after_run},
      {"allow_short_master_password", config.settings.allow_short_master_password},
      {"no_master_password", saving ? vault == nullptr : config.settings.no_master_password},
      {"master_password_max_attempts", config.settings.master_password_max_attempts},
      {"master_password_lockout_minutes", config.settings.master_password_lockout_minutes},
      {"theme", config.settings.theme},
      {"terminal_font_pt", config.settings.terminal_font_pt},
      {"terminal_font_default_10", true},
      {"show_command_folder_column", config.settings.show_command_folder_column},
      {"extended_command_columns", config.settings.extended_command_columns},
      {"console_collapsed", config.settings.console_collapsed},
      {"result_fade_sec", config.settings.result_fade_sec},
      {"result_fade_pct", config.settings.result_fade_pct},
      {"notify_when_unfocused", config.settings.notify_when_unfocused},
      {"backup_enabled", config.settings.backup_enabled},
      {"last_backup", config.settings.last_backup},
      {"last_group_by_server", config.settings.last_group_by_server},
      {"workspace_mode", config.settings.workspace_mode},
      {"backup_show_all_servers", config.settings.backup_show_all_servers},
      {"todos", std::move(todos_json)},
      {"ok_run_tally", config.settings.ok_run_tally},
      {"ok_run_100_seen", config.settings.ok_run_100_seen},
      {"hosting_providers", config.settings.hosting_providers},
      {"health_auto", config.settings.health_auto},
      {"health_interval_sec", config.settings.health_interval_sec},
      {"health_timeout_sec", config.settings.health_timeout_sec},
      {"health_disk_warn", config.settings.health_disk_warn},
      {"health_disk_crit", config.settings.health_disk_crit},
      {"health_ram_warn", config.settings.health_ram_warn},
      {"health_ram_crit", config.settings.health_ram_crit},
      {"health_swap_warn", config.settings.health_swap_warn},
      {"health_swap_crit", config.settings.health_swap_crit},
      {"health_cpu_warn", config.settings.health_cpu_warn},
      {"health_cpu_crit", config.settings.health_cpu_crit},
      {"health_iowait_warn", config.settings.health_iowait_warn},
      {"health_iowait_crit", config.settings.health_iowait_crit},
      {"health_steal_warn", config.settings.health_steal_warn},
      {"health_steal_crit", config.settings.health_steal_crit},
      {"health_load_warn", config.settings.health_load_warn},
      {"health_load_crit", config.settings.health_load_crit},
      {"health_ssh_warn", config.settings.health_ssh_warn},
      {"health_ssh_crit", config.settings.health_ssh_crit},
      {"health_show_cpu", config.settings.health_show_cpu},
      {"health_show_ram", config.settings.health_show_ram},
      {"health_show_swap", config.settings.health_show_swap},
      {"health_show_disk", config.settings.health_show_disk},
      {"health_show_load", config.settings.health_show_load},
      {"health_show_docker", config.settings.health_show_docker},
      {"health_show_docker_disks", config.settings.health_show_docker_disks},
  };
  payload["settings"] = std::move(settings);
  return payload;
}

std::string describe_collection_changes(const json& current, const json& restored, const json& old_servers,
                                        const json& new_servers, const char* heading) {
  const auto by_id = [](const json& objects) {
    std::unordered_map<std::string, const json*> map;
    for (const auto& item : objects) map.emplace(item.at("id").get<std::string>(), &item);
    return map;
  };
  const auto label = [](const json& item, const auto& servers) {
    auto name = item.value("name", item.value("text", std::string{}));
    if (name.empty()) name = item.value("host", std::string("Без названия"));
    const auto server = servers.find(item.value("server_id", item.value("source_server_id", std::string{})));
    if (server != servers.end()) {
      const auto server_name = server->second->value("name", std::string{});
      if (!server_name.empty()) name += " · " + server_name;
    }
    return "«" + name + "»";
  };
  const auto old_items = by_id(current);
  const auto new_items = by_id(restored);
  const auto old_hosts = by_id(old_servers);
  const auto new_hosts = by_id(new_servers);
  std::vector<std::string> old_order;
  std::vector<std::string> new_order;
  std::string changes;
  for (const auto& item : current) {
    const auto id = item.at("id").get<std::string>();
    const auto next = new_items.find(id);
    if (next == new_items.end()) {
      changes += "− Исчезнет " + label(item, old_hosts) + "\n";
      continue;
    }
    old_order.push_back(id);
    if (item != *next->second) {
      const auto before = label(item, old_hosts);
      const auto after = label(*next->second, new_hosts);
      changes += "↻ Изменится " + before + (before == after ? "" : " → " + after) + "\n";
    }
  }
  for (const auto& item : restored) {
    const auto id = item.at("id").get<std::string>();
    if (old_items.contains(id)) new_order.push_back(id);
    else changes += "+ Появится " + label(item, new_hosts) + "\n";
  }
  if (old_order != new_order) changes += "↻ Изменится порядок существующих записей\n";
  return changes.empty() ? std::string{} : std::string(heading) + "\n" + changes + "\n";
}

}  // namespace

std::string describe_profile_changes(const Config& current, const Config& restored) {
  auto before = config_payload(current, nullptr, false);
  auto after = config_payload(restored, nullptr, false);
  for (auto* profile : {&before, &after}) {
    for (auto& job : (*profile)["backup_jobs"]) {
      for (const auto* key : {"last_run_unix", "last_status", "last_error", "last_success_unix", "last_archive_name",
                              "last_archive_bytes", "last_success_duration_sec", "last_cron_result_unix",
                              "cron_utc_offset_minutes"}) job.erase(key);
    }
  }
  std::string changes;
  for (const auto& [key, title] : {std::pair{"servers", "VPS"}, {"groups", "Группы"}, {"commands", "Команды"},
                                  {"bundles", "Связки"}, {"backup_jobs", "Задания бэкапа"}, {"presets", "Пресеты"}}) {
    changes += describe_collection_changes(before[key], after[key], before["servers"], after["servers"], title);
  }
  const auto& old_settings = before["settings"];
  const auto& new_settings = after["settings"];
  changes += describe_collection_changes(old_settings["todos"], new_settings["todos"],
                                         before["servers"], after["servers"], "Локальные задачи");
  static const std::map<std::string_view, std::string_view> names = {
      {"confirm_before_run", "Подтверждение запуска команд"}, {"check_updates_on_start", "Проверка обновлений при запуске"},
      {"putty_path", "Путь к PuTTY"}, {"winscp_path", "Путь к WinSCP"}, {"ssh_path", "Путь к SSH"},
      {"extra_programs", "Внешние программы"}, {"default_command_timeout", "Таймаут команд"},
      {"journal_max_entries", "Размер журнала"}, {"clear_output_before_run", "Очистка вывода перед запуском"},
      {"journal_filter_presets", "Сохранённые фильтры журнала"},
      {"quick_history_per_group", "Раздельная история по группам"}, {"quick_history", "История быстрых команд"},
      {"sort_servers_by_usage", "Автоматический порядок VPS"}, {"automation_to_shell_when_connected", "Вывод команд в Shell"},
      {"shell_follow_command_cwd", "Переход Shell в каталог команды"}, {"advance_command_after_run", "Переход к следующей команде"},
      {"allow_short_master_password", "Короткий мастер-пароль"}, {"master_password_max_attempts", "Число попыток ввода пароля"},
      {"master_password_lockout_minutes", "Длительность блокировки"}, {"theme", "Тема"},
      {"terminal_font_pt", "Размер шрифта терминала"}, {"show_command_folder_column", "Колонка каталога команд"},
      {"extended_command_columns", "Подробные колонки команд"}, {"notify_when_unfocused", "Уведомления о завершении"},
      {"backup_enabled", "Автоматические копии профиля"}, {"backup_show_all_servers", "Показ заданий всех VPS"},
      {"health_auto", "Автопроверка состояния"}, {"health_interval_sec", "Интервал проверки состояния"},
      {"health_timeout_sec", "Таймаут проверки состояния"}, {"hosting_providers", "Пользовательские провайдеры"},
      {"column_widths", "Ширина колонок"}, {"column_order", "Порядок колонок"}, {"workspace_mode", "Рабочая область"},
      {"console_collapsed", "Отображение панели вывода"}, {"result_fade_pct", "Контраст старых результатов"},
      {"result_fade_sec", "Время затухания результатов"},
  };
  std::string settings;
  if (current.has_vault != restored.has_vault || (current.has_vault &&
      (current.vault.salt != restored.vault.salt || current.vault.verifier != restored.vault.verifier))) {
    settings += "↻ Изменится защита профиля\n";
  }
  bool health_limits = false;
  bool health_metrics = false;
  for (auto it = old_settings.begin(); it != old_settings.end(); ++it) {
    if (it.value() == new_settings.at(it.key())) continue;
    if (const auto name = names.find(it.key()); name != names.end()) {
      settings += "↻ " + std::string(name->second);
      if (it.value().is_boolean()) {
        settings += " → ";
        settings += new_settings.at(it.key()).get<bool>() ? "включено" : "выключено";
      } else if (it.value().is_number() || it.key() == "theme") {
        const auto value = [](const json& raw) {
          if (raw == "dark") return std::string("тёмная");
          if (raw == "light") return std::string("светлая");
          return raw.dump();
        };
        settings += ": " + value(it.value()) + " → " + value(new_settings.at(it.key()));
      }
      settings += "\n";
    } else if (it.key().ends_with("_warn") || it.key().ends_with("_crit")) {
      health_limits = true;
    } else if (it.key().starts_with("health_show_")) {
      health_metrics = true;
    }
  }
  if (health_limits) settings += "↻ Пороги предупреждений о состоянии VPS\n";
  if (health_metrics) settings += "↻ Метрики состояния VPS\n";
  if (!settings.empty()) changes += "Настройки\n" + settings;
  return changes;
}

void save_config_to(Config& config, SessionVault& vault, const std::filesystem::path& path) {
  const bool use_vault = vault.unlocked() && vault.meta() != nullptr;
  if (config.has_vault && !use_vault) {
    throw VaultLocked("Нельзя сохранить конфиг без мастер-пароля");
  }
  for (auto& job : config.backup_jobs) clamp_backup_job(job);
  const auto payload = config_payload(config, use_vault ? &vault : nullptr, true);
  try {
    atomic_write_text(path, payload.dump(2));
  } catch (const std::exception& exc) {
    log_error(std::string("save_config_to: ") + path.string() + ": " + exc.what());
    throw;
  }
  for (std::size_t i = 0; i < config.servers.size(); ++i) {
    config.servers[i].password_blob = payload["servers"][i]["password_vault"].get<std::string>();
  }
  for (std::size_t i = 0; i < config.backup_jobs.size(); ++i) {
    config.backup_jobs[i].db_password_blob = payload["backup_jobs"][i]["db_password_vault"].get<std::string>();
  }
  if (use_vault) {
    config.vault = *vault.meta();
    config.has_vault = true;
    config.settings.no_master_password = false;
  } else {
    config.vault = VaultMeta{};
    config.has_vault = false;
    config.settings.no_master_password = true;
  }
  config.needs_migration = false;
}

void clear_config_secrets(Config& config) {
  for (auto& server : config.servers) {
    server.password.clear();
    server.password_blob.clear();
  }
  for (auto& job : config.backup_jobs) {
    job.db_password.clear();
    job.db_password_blob.clear();
  }
  config.vault = VaultMeta{};
  config.has_vault = false;
  config.settings.no_master_password = false;
  config.needs_migration = true;
}

void wipe_secrets_from_config_file(const std::filesystem::path& path) {
  const auto target = path.empty() ? config_path() : path;
  if (!std::filesystem::exists(target)) return;
  json data;
  try {
    data = json::parse(read_text_file(target), nullptr, true, true);
  } catch (const std::exception& exc) {
    log_error(std::string("wipe_secrets_from_config_file parse: ") + target.string() + ": " + exc.what());
    throw;
  }
  if (!data.is_object()) {
    throw std::runtime_error("wipe_secrets_from_config_file: корень конфига не объект");
  }
  data.erase("vault");
  if (data.contains("servers") && data["servers"].is_array()) {
    for (auto& raw : data["servers"]) {
      if (!raw.is_object()) continue;
      raw["password_vault"] = "";
      raw.erase("password_encrypted");
      raw.erase("password");
    }
  }
  if (data.contains("backup_jobs") && data["backup_jobs"].is_array()) {
    for (auto& raw : data["backup_jobs"]) {
      if (!raw.is_object()) continue;
      raw["db_password_vault"] = "";
      raw.erase("db_password_encrypted");
      raw.erase("db_password");
    }
  }
  if (data.contains("settings") && data["settings"].is_object()) {
    data["settings"]["no_master_password"] = false;
  }
  try {
    atomic_write_text(target, data.dump(2));
  } catch (const std::exception& exc) {
    log_error(std::string("wipe_secrets_from_config_file: ") + target.string() + ": " + exc.what());
    throw;
  }
}

void reset_config_fresh(Config& config) {
  config = Config{};
  config.presets = builtin_preset_templates();
  config.has_vault = false;
  config.settings.no_master_password = false;
  config.needs_migration = true;
}

void delete_config_file() {
  std::error_code ec;
  if (std::filesystem::exists(config_path())) {
    std::filesystem::remove(config_path(), ec);
    if (ec) {
      log_error(std::string("delete_config_file: ") + config_path().string() + ": " + ec.message());
      throw std::runtime_error("Не удалось удалить config.json");
    }
  }
}

}  // namespace fatty
