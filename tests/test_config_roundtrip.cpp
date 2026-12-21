#include "tests/test.hpp"
#include "core/config_io.hpp"
#include "core/store.hpp"
#include "core/util.hpp"
#include "core/vault.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

using namespace fatty;

namespace fatty::test {

void test_config_roundtrip() {
  const auto dir = std::filesystem::temp_directory_path() / ("fatty-test-" + new_uuid());
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const auto path = dir / "config.json";

  Config cfg;
  auto s = Server::make_new();
  s.name = "srv";
  s.host = "10.0.0.2";
  s.username = "root";
  s.remote_shell = "sh";
  s.environment = ServerEnvironment::Production;
  s.sftp_bookmarks = {"/etc", "/var/www"};
  cfg.servers.push_back(s);

  auto grp = CommandGroup::make_new(s.id, "deploy");
  cfg.groups.push_back(grp);

  auto c1 = Command::make_new(s.id);
  c1.name = "pull";
  c1.command = "git pull";
  c1.group_id = grp.id;
  c1.working_dir = "/var/www/app";
  c1.remote_shell = "bash";
  cfg.commands.push_back(c1);

  auto bundle = Bundle::make_new(s.id);
  bundle.name = "Deploy";
  bundle.interval_sec = 7;
  bundle.command_ids = {c1.id};
  cfg.bundles.push_back(bundle);

  ExtraProgram tool;
  tool.id = "t1";
  tool.name = "WinSCP";
  tool.path = "C:\\WinSCP\\WinSCP.exe";
  tool.args = "{sftp_url}";
  cfg.settings.extra_programs.push_back(tool);
  cfg.settings.last_group_by_server[s.id] = grp.id;
  cfg.settings.extended_command_columns = true;
  cfg.settings.journal_filter_presets.push_back({"Ошибки VPS", s.id, s.name, "ошибка", 1, 3,
                                                  "2026-01-01", "2026-01-02"});
  cfg.settings.sort_servers_by_usage = true;
  cfg.settings.console_collapsed = true;
  cfg.settings.health_auto = true;
  cfg.settings.health_interval_sec = 3600;
  cfg.settings.health_timeout_sec = 25;
  cfg.settings.health_disk_warn = 70;
  cfg.settings.health_show_load = false;
  cfg.settings.health_show_docker_disks = true;
  cfg.settings.last_seen_version = "1.2.3";
  {
    TodoItem todo;
    todo.id = "todo-1";
    todo.text = "check backup";
    todo.done = true;
    cfg.settings.todos.push_back(todo);
  }
  cfg.servers[0].health_enabled = false;
  cfg.servers[0].archived = true;
  cfg.servers[0].general_working_dir = "/home/shared";
  cfg.servers[0].app_dir = "/var/www/site";
  cfg.servers[0].git_branch = "develop";
  cfg.servers[0].pm2_name = "web";
  cfg.presets = builtin_preset_templates();
  cfg.presets[0].name = "CustomDeploy";

  SessionVault vault;
  vault.create("roundtrip-password");
  save_config_to(cfg, vault, path);

  Config loaded = load_config_from(path);
  expect(loaded.servers.size() == 1, "roundtrip server count");
  expect(loaded.servers[0].remote_shell == "sh", "roundtrip server shell");
  expect(loaded.servers[0].environment == ServerEnvironment::Production, "roundtrip production environment");
  expect(loaded.servers[0].sftp_bookmarks == s.sftp_bookmarks, "roundtrip per-server SFTP bookmarks");
  expect(describe_profile_changes(cfg, loaded).empty(), "restoration compares normalized profiles");
  Config restored = loaded;
  restored.commands.clear();
  restored.settings.sort_servers_by_usage = false;
  restored.servers[0].notes = "different";
  restored.servers[0].password = "synthetic-secret";
  const auto changes = describe_profile_changes(loaded, restored);
  expect(changes.find("Исчезнет «pull · srv»") != std::string::npos && changes.find("Изменится «srv»") != std::string::npos &&
         changes.find("Автоматический порядок VPS → выключено") != std::string::npos &&
         changes.find("synthetic-secret") == std::string::npos, "restoration shows changed objects and settings without credentials");
  expect(loaded.settings.extended_command_columns, "roundtrip extended command columns");
  expect(loaded.settings.journal_filter_presets.size() == 1 &&
         loaded.settings.journal_filter_presets.front().server_key == s.id &&
         loaded.settings.journal_filter_presets.front().period == 3 &&
         loaded.settings.journal_filter_presets.front().through_date == "2026-01-02" &&
         loaded.settings.journal_filter_presets.front().query == "ошибка", "roundtrip journal filter preset");
  expect(loaded.settings.sort_servers_by_usage, "roundtrip automatic VPS ordering preference");
  expect(loaded.settings.console_collapsed, "roundtrip console collapsed");
  expect(loaded.settings.terminal_font_pt == 10, "roundtrip default terminal font");
  const auto export_path = dir / "export.json";
  write_export(export_path, cfg, false, false);
  Config imported;
  import_into_config(imported, read_export(export_path), "merge", false);
  expect(imported.servers.size() == 1 && imported.servers[0].environment == ServerEnvironment::Production,
         "export and import preserve production environment");
  expect(imported.servers[0].sftp_bookmarks == s.sftp_bookmarks, "export and import preserve SFTP bookmarks");
  expect(loaded.servers[0].archived, "roundtrip server archived");
  expect(loaded.servers[0].general_working_dir == "/home/shared", "roundtrip general_working_dir");
  expect(loaded.servers[0].app_dir == "/var/www/site", "roundtrip app_dir");
  expect(loaded.servers[0].git_branch == "develop", "roundtrip git_branch");
  expect(loaded.servers[0].pm2_name == "web", "roundtrip pm2_name");
  expect(loaded.presets.size() == cfg.presets.size(), "roundtrip presets count");
  expect(loaded.presets[0].name == "CustomDeploy", "roundtrip preset name");
  expect(loaded.presets[0].command.find("{branch}") != std::string::npos, "roundtrip preset placeholders");
  expect(loaded.groups.size() == 1, "roundtrip group count");
  expect(loaded.groups[0].name == "deploy", "roundtrip group name");
  expect(loaded.commands.size() == 1, "roundtrip command count");
  expect(loaded.commands[0].group_id == grp.id, "roundtrip command group");
  expect(loaded.commands[0].working_dir == "/var/www/app", "roundtrip working_dir");
  expect(loaded.commands[0].remote_shell == "bash", "roundtrip command shell");
  expect(loaded.bundles.size() == 1, "roundtrip bundle count");
  expect(loaded.bundles[0].command_ids.size() == 1, "roundtrip bundle steps");
  expect(loaded.bundles[0].interval_sec == 7, "roundtrip bundle pause");
  expect(loaded.settings.extra_programs.size() == 1, "roundtrip extra program");
  expect(loaded.settings.last_group_by_server[s.id] == grp.id, "roundtrip last group");
  expect(!loaded.servers[0].health_enabled, "roundtrip server health off");
  expect(loaded.settings.health_auto, "roundtrip health_auto");
  expect(loaded.settings.health_interval_sec == 3600, "roundtrip health interval");
  expect(loaded.settings.health_timeout_sec == 25, "roundtrip health timeout");
  expect(loaded.settings.health_disk_warn == 70, "roundtrip disk warn");
  expect(!loaded.settings.health_show_load, "roundtrip hide load");
  expect(loaded.settings.health_show_docker_disks, "roundtrip docker disks");
  expect(loaded.settings.last_seen_version == "1.2.3", "roundtrip last_seen_version");
  expect(loaded.settings.todos.size() == 1, "roundtrip todos count");
  expect(loaded.settings.todos[0].id == "todo-1", "roundtrip todo id");
  expect(loaded.settings.todos[0].text == "check backup", "roundtrip todo text");
  expect(loaded.settings.todos[0].done, "roundtrip todo done");

  nlohmann::json legacy = nlohmann::json::parse(R"({
    "vault": {},
    "servers": [{"id":"s1","name":"legacy","host":"1.1.1.1","username":"u"}],
    "commands": [{"id":"c1","server_id":"s1","name":"x","command":"whoami","folder_id":"g1"}],
    "folders": [{"id":"g1","server_id":"s1","name":"old-group"}],
    "bundles": ["bad"],
    "settings": {"last_folder_by_server":{"s1":"g1"}}
  })");
  std::filesystem::path legacy_path = dir / "legacy.json";
  atomic_write_text(legacy_path, legacy.dump(2));
  Config migrated = load_config_from(legacy_path);
  expect(migrated.servers[0].environment == ServerEnvironment::Unspecified, "legacy server environment default");
  expect(!migrated.settings.sort_servers_by_usage, "automatic VPS ordering is opt-in");
  expect(!migrated.settings.extended_command_columns && !migrated.settings.console_collapsed,
         "legacy layout defaults to compact columns and open console");
  expect(migrated.settings.terminal_font_pt == 10, "legacy missing font size defaults to 10");

  nlohmann::json old_font = nlohmann::json::parse(R"({
    "vault": {},
    "servers": [],
    "settings": {"terminal_font_pt": 12}
  })");
  std::filesystem::path old_font_path = dir / "old-font.json";
  atomic_write_text(old_font_path, old_font.dump(2));
  Config old_font_cfg = load_config_from(old_font_path);
  expect(old_font_cfg.settings.terminal_font_pt == 10, "stored old default font 12 becomes 10");

  nlohmann::json kept_font = nlohmann::json::parse(R"({
    "vault": {},
    "servers": [],
    "settings": {"terminal_font_pt": 12, "terminal_font_default_10": true}
  })");
  std::filesystem::path kept_font_path = dir / "kept-font.json";
  atomic_write_text(kept_font_path, kept_font.dump(2));
  Config kept_font_cfg = load_config_from(kept_font_path);
  expect(kept_font_cfg.settings.terminal_font_pt == 12, "explicit font 12 stays after the default change");
  expect(migrated.groups.size() == 1, "legacy folders -> groups");
  expect(migrated.commands[0].group_id == "g1", "legacy folder_id -> group_id");
  expect(migrated.settings.last_group_by_server["s1"] == "g1", "legacy last_folder_by_server");

  {
    cfg.servers[0].password = "secret-pass";
    cfg.servers[0].key_path = "C:\\keys\\id_rsa";
    SessionVault with_secret;
    with_secret.create("roundtrip-password");
    save_config_to(cfg, with_secret, path);
    Config locked = load_config_from(path);
    expect(locked.has_vault, "vault present before wipe");
    expect(!locked.servers[0].password_blob.empty(), "password blob before wipe");
    clear_config_secrets(locked);
    wipe_secrets_from_config_file(path);
    expect(!locked.has_vault, "vault cleared in memory");
    expect(locked.servers[0].password.empty(), "password cleared in memory");
    expect(locked.servers[0].password_blob.empty(), "blob cleared in memory");
    expect(locked.servers[0].key_path == "C:\\keys\\id_rsa", "key_path kept after clear");
    Config after = load_config_from(path);
    expect(!after.has_vault, "vault removed from file");
    expect(after.servers.size() == 1, "servers kept after wipe");
    expect(after.servers[0].password_blob.empty(), "password wiped from file");
    expect(after.servers[0].key_path == "C:\\keys\\id_rsa", "key_path kept on disk");
    expect(after.commands.size() == 1, "commands kept after wipe");
    expect(after.settings.todos.size() == 1, "settings kept after wipe");
    reset_config_fresh(locked);
    expect(locked.servers.empty(), "fresh reset clears servers");
    expect(!locked.presets.empty(), "fresh reset keeps builtin presets");
    expect(!locked.has_vault, "fresh reset has no vault");
  }

  {
    Config no_vault;
    auto ns = Server::make_new();
    ns.name = "dpapi-srv";
    ns.host = "10.0.0.9";
    ns.username = "root";
    ns.password = "plain-secret";
    no_vault.servers.push_back(ns);
    auto job = BackupJob::make_new(ns.id);
    job.name = "db";
    job.db_password = "db-secret";
    job.last_status = "error";
    job.last_success_unix = 12345;
    job.last_success_duration_sec = 2.5;
    no_vault.backup_jobs.push_back(job);
    no_vault.settings.no_master_password = true;
    no_vault.has_vault = false;
    SessionVault empty_vault;
    const auto dpapi_path = dir / "no-vault.json";
    save_config_to(no_vault, empty_vault, dpapi_path);
    expect(!no_vault.has_vault, "no-vault save keeps has_vault false");
    expect(no_vault.settings.no_master_password, "no-vault save sets opt-out");
    expect(!no_vault.needs_migration, "no-vault save clears migration");

    auto raw = nlohmann::json::parse(read_text_file(dpapi_path));
    expect(!raw.contains("vault"), "no vault key in no-master config");
    expect(raw["settings"].value("no_master_password", false), "opt-out persisted");
    expect(raw["servers"][0].value("password_vault", std::string{}) == "", "password_vault empty");
    expect(!raw["servers"][0].value("password_encrypted", std::string{}).empty(), "DPAPI password stored");
    expect(!raw["backup_jobs"][0].value("db_password_encrypted", std::string{}).empty(),
           "DPAPI db password stored");

    Config reloaded = load_config_from(dpapi_path);
    expect(!reloaded.has_vault, "reload without vault");
    expect(reloaded.settings.no_master_password, "reload opt-out");
    expect(!reloaded.needs_migration, "reload no migration when opted out");
    expect(reloaded.servers[0].password == "plain-secret", "DPAPI password roundtrip");
    expect(reloaded.backup_jobs[0].db_password == "db-secret", "DPAPI db password roundtrip");
    expect(reloaded.backup_jobs[0].last_success_duration_sec == 2.5 &&
           reloaded.backup_jobs[0].last_status == "error", "last successful backup duration survives a later error");
  }

  std::filesystem::remove_all(dir, ec);
}

}  // namespace fatty::test
