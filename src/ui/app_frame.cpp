#include "ui/app_frame.hpp"

#include "app/quirks.hpp"
#include "app/single_instance.hpp"
#include "app/version.hpp"
#include "app/whats_new.hpp"
#include "core/config_io.hpp"
#include "core/backup.hpp"
#include "core/paths.hpp"
#include "core/presets.hpp"
#include "core/quote.hpp"
#include "core/util.hpp"
#include "net/sftp_session.hpp"
#include "net/updates.hpp"
#include "putty/putty.hpp"
#include "ui/command_transfer.hpp"
#include "ui/dialogs.hpp"
#include "ui/files_window.hpp"
#include "ui/help_window.hpp"
#include "ui/about_dialog.hpp"
#include "ui/todo_dialog.hpp"
#include "ui/backup_monitor.hpp"
#include "ui/backup_window.hpp"
#include "ui/health_monitor.hpp"
#include "ui/health_window.hpp"
#include "ui/journal_window.hpp"
#include "ui/bundle_steps_window.hpp"
#include "ui/bundle_controller.hpp"
#include "ui/run_controller.hpp"
#include "ui/layout.hpp"
#include "ui/settings_dialog.hpp"
#include "ui/striped_list.hpp"
#include "ui/theme.hpp"
#include "ui/toast.hpp"
#include "ui/widgets.hpp"
#include "ui/workspace_mode.hpp"

#include <wx/app.h>
#include <wx/bookctrl.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choicdlg.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/window.h>
#include <wx/sizer.h>
#include <wx/scrolwin.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textdlg.h>
#include <wx/wrapsizer.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <limits>
#include <thread>

#ifdef __WXMSW__
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <richedit.h>
#endif

namespace fatty {
namespace {

class RunOutput : public wxTextCtrl {
 public:
  explicit RunOutput(wxWindow* parent)
      : wxTextCtrl(parent, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                   wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2 | wxTE_WORDWRAP | wxBORDER_NONE) {}

  std::function<void(bool)> on_follow_changed;

  void append_chunk(const wxString& text) {
#ifdef __WXMSW__
    if (!at_end()) {
      POINT scroll{};
      const auto window = static_cast<HWND>(GetHWND());
      if (SendMessageW(window, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll))) {
        long start = 0, finish = 0;
        GetSelection(&start, &finish);
        Freeze();
        AppendText(text);
        SetSelection(start, finish);
        SendMessageW(window, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
        Thaw();
        notify();
        return;
      }
    }
#endif
    AppendText(text);
    ShowPosition(GetLastPosition());
    notify();
  }

  void follow_output() {
    ShowPosition(GetLastPosition());
    notify();
  }

#ifdef __WXMSW__
 protected:
  WXLRESULT MSWWindowProc(WXUINT message, WXWPARAM wparam, WXLPARAM lparam) override {
    const auto result = wxTextCtrl::MSWWindowProc(message, wparam, lparam);
    if ((message == WM_MOUSEWHEEL || message == WM_VSCROLL || message == WM_KEYDOWN ||
         message == WM_LBUTTONUP || message == WM_SETTEXT || message == WM_SIZE) &&
        on_follow_changed && !notice_pending_) {
      notice_pending_ = true;
      CallAfter([this] {
        notice_pending_ = false;
        notify();
      });
    }
    return result;
  }
#endif

 private:
  bool at_end() const {
#ifdef __WXMSW__
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_PAGE | SIF_POS | SIF_RANGE;
    if (::GetScrollInfo(static_cast<HWND>(GetHWND()), SB_VERT, &info)) {
      const auto last = info.nMax - (info.nPage > 0 ? static_cast<int>(info.nPage) - 1 : 0);
      return info.nPos >= last - 1;
    }
#endif
    return true;
  }

  void notify() {
    if (on_follow_changed) on_follow_changed(at_end());
  }

  bool notice_pending_ = false;
};

wxString server_address(const Server& server) {
  return wxString::FromUTF8(server.username + "@" + server.host + ":" + std::to_string(server.port));
}

wxString server_target(const Server& server) {
  return wxString::FromUTF8(server.name.empty() ? server.host : server.name) + L" · " +
         server_address(server) + L" · " + wxString::FromUTF8(server_environment_label(server.environment));
}

bool confirm_saved_run(wxWindow* parent, const Command& cmd, const Server& server,
                       const std::string* journal_command = nullptr) {
  const bool production = server.environment == ServerEnvironment::Production;
  if (!cmd.confirm_before_run && !production) return true;
  auto message = L"Выполнить «" + wxString::FromUTF8(cmd.name) + L"»?\nVPS: " + server_target(server);
  if (!cmd.comment.empty()) message += L"\n\n" + wxString::FromUTF8(cmd.comment);
  return ask_confirm(parent, L"Запуск", message, L"Запустить", !production, BtnIcon::Play,
                     production ? wxString::FromUTF8(journal_command ? *journal_command : cmd.command) : wxString{});
}

wxString profile_inventory(const Config& config, const Config* existing = nullptr) {
  wxString description;
  for (const auto& server : config.servers) {
    wxString content;
    for (const auto& group : config.groups) {
      if (group.server_id != server.id || (existing && existing->group_by_id(group.id))) continue;
      content += L"  Группа: " + wxString::FromUTF8(group.name) + L"\n";
    }
    for (const auto& command : config.commands) {
      if (command.server_id != server.id || (existing && existing->command_by_id(command.id))) continue;
      const auto* group = config.group_by_id(command.group_id);
      content += L"  Команда: " + wxString::FromUTF8(command.name) + L" · " +
                 (group ? wxString::FromUTF8(group->name) : wxString(L"Общее")) + L"\n";
    }
    for (const auto& bundle : config.bundles) {
      if (bundle.server_id != server.id || (existing && existing->bundle_by_id(bundle.id))) continue;
      content += L"  Связка: " + wxString::FromUTF8(bundle.name) + L"\n";
    }
    const bool known = existing && existing->server_by_id(server.id);
    if (!known || !content.empty()) {
      description += server_target(server);
      if (known) description += L" · существующий VPS";
      description += L"\n" + content + L"\n";
    }
  }
  return description.empty() ? wxString(L"Нет изменений в VPS, группах, командах и связках.") : description;
}

std::vector<std::string> moved_ids(std::vector<std::string> ids, int from, int to_before) {
  if (from < 0 || from >= static_cast<int>(ids.size())) return ids;
  to_before = std::clamp(to_before, 0, static_cast<int>(ids.size()));
  if (to_before == from || to_before == from + 1) return ids;
  auto id = ids[static_cast<std::size_t>(from)];
  ids.erase(ids.begin() + from);
  int insert = to_before > from ? to_before - 1 : to_before;
  ids.insert(ids.begin() + insert, std::move(id));
  return ids;
}

void fill_row(StripedListCtrl* list, long row, const std::vector<std::string>& ids,
              const std::map<std::string, wxString>& cells) {
  for (int col = 0; col < static_cast<int>(ids.size()); ++col) {
    auto it = cells.find(ids[static_cast<std::size_t>(col)]);
    list->SetItem(row, col, it == cells.end() ? wxString{} : it->second);
  }
}

wxColour health_badge_colour(HealthLevel level) {
  switch (level) {
    case HealthLevel::Ok:
      return Theme::ok();
    case HealthLevel::Warn:
      return Theme::warn();
    case HealthLevel::Crit:
    case HealthLevel::Offline:
      return Theme::err();
    default:
      return Theme::muted();
  }
}

HealthThresholds health_thresholds_of(const AppSettings& st) {
  HealthThresholds t;
  t.disk_warn = st.health_disk_warn;
  t.disk_crit = st.health_disk_crit;
  t.ram_warn = st.health_ram_warn;
  t.ram_crit = st.health_ram_crit;
  t.swap_warn = st.health_swap_warn;
  t.swap_crit = st.health_swap_crit;
  t.cpu_warn = st.health_cpu_warn;
  t.cpu_crit = st.health_cpu_crit;
  t.iowait_warn = st.health_iowait_warn;
  t.iowait_crit = st.health_iowait_crit;
  t.steal_warn = st.health_steal_warn;
  t.steal_crit = st.health_steal_crit;
  t.load_warn = st.health_load_warn;
  t.load_crit = st.health_load_crit;
  t.ssh_warn = st.health_ssh_warn;
  t.ssh_crit = st.health_ssh_crit;
  return t;
}

}  // namespace

AppFrame::AppFrame(Config config, SessionVault vault)
    : AppFrame(std::make_shared<Profile>(Profile{std::move(config), std::move(vault)}), nullptr, nullptr) {}

AppFrame::AppFrame(std::shared_ptr<Profile> profile, AppFrame* owner, wxWindow* host)
    : wxFrame(owner, wxID_ANY, wxString::FromUTF8(std::string(kAppName) + " " + resolve_version()),
              wxDefaultPosition, wxDefaultSize, owner ? wxFRAME_NO_TASKBAR : wxDEFAULT_FRAME_STYLE),
      profile_(std::move(profile)),
      owner_(owner),
      workspace_host_(host),
      config_(profile_->config),
      vault_(profile_->vault),
      journal_(owner ? owner->journal_ : std::make_shared<Journal>(journal_path(), config_.settings.journal_max_entries)),
      backup_journal_(owner ? owner->backup_journal_ : std::make_shared<BackupJournal>(backup_journal_path())) {
  if (!owner_) {
    set_icon(this);
    SetMinSize(FromDIP(wxSize(860, 560)));
    SetSize(FromDIP(wxSize(1100, 720)));
    Centre();
    workspace_server_id_ = config_.settings.last_server_id;
    workspace_command_id_ = config_.settings.last_command_id;
  }
  {
    auto snap = journal_->stats_snapshot();
    command_stats_ = std::move(snap.commands);
    bundle_stats_ = std::move(snap.bundles);
    server_usage_ = std::move(snap.server_usage);
  }
  // Слушателя может дёрнуть фоновый поток команды, поэтому на главный поток
  // возвращаемся через wxTheApp и проверяем живой-токен.
  journal_->add_listener([this, alive = alive_, journal = journal_] {
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, journal] {
      if (!alive->load()) return;
      auto snap = journal->stats_snapshot();
      command_stats_ = std::move(snap.commands);
      bundle_stats_ = std::move(snap.bundles);
      const bool reorder = config_.settings.sort_servers_by_usage && server_usage_ != snap.server_usage;
      server_usage_ = std::move(snap.server_usage);
      if (reorder) refresh_servers(workspace_server_id_);
      else refresh_commands();
      for (auto& [id, win] : bundle_steps_windows_) {
        if (win) win->refresh();
      }
    });
  });
  if (!owner_) build_menu();
  set_mono_point_size(config_.settings.terminal_font_pt);
  build_ui();
  init_run_controllers();
  if (owner_) {
    health_ = owner_->health_;
    backups_ = owner_->backups_;
    const auto* main_server = owner_->selected_server();
    const auto candidate = std::find_if(config_.servers.begin(), config_.servers.end(), [main_server](const Server& server) {
      return !server.archived && (!main_server || server.id != main_server->id);
    });
    apply_theme(workspace_panel_);
    refresh_servers(candidate != config_.servers.end() ? candidate->id : std::string{});
    set_compact_workspace(true);
    restoring_ = false;
    set_workspace_mode(WorkspaceMode::Health, false);
    return;
  }
  init_health_monitor();
  init_backup_monitor();
  if (!config_.settings.window_geometry.empty() && geometry_on_screen(config_.settings.window_geometry)) {
    restore_window_geometry(this, config_.settings.window_geometry, true);
  }
  // Размеры оконного режима и признак «развёрнуто» храним отдельно, чтобы
  // максимизация не перезатирала последнюю оконную геометрию.
  window_maximized_ = config_.settings.window_state == "zoomed";
  normal_geometry_ = window_geometry(this);
  Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
    track_window_state();
    e.Skip();
  });
  Bind(wxEVT_MOVE, [this](wxMoveEvent& e) {
    track_window_state();
    e.Skip();
  });
  apply_dark(this);
  register_window(GetHWND());
  refresh_servers(workspace_server_id_);
  Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
    if (e.CanVeto() && !closing_for_install_) {
      if (backup_maintenance_busy()) {
        wxMessageBox(L"Дождитесь завершения операции с cron.", L"Резервные копии", wxOK | wxICON_INFORMATION, this);
        e.Veto();
        return;
      }
      if (is_busy()) {
        if (!ask_confirm(this, L"Выход", L"Команда ещё выполняется. Выйти?", L"Выйти", false)) {
          e.Veto();
          return;
        }
      } else if (quirk_chance(100)) {
        if (!ask_confirm(this, L"Выход", wxString::FromUTF8(std::string(exit_quirk_confirm())), L"Выйти",
                         false)) {
          e.Veto();
          return;
        }
      }
    }
    if (!closing_for_install_ && !persist() && e.CanVeto() &&
        !ask_confirm(this, L"Выход", L"Изменения не сохранены.\n" + wxString::FromUTF8(config_save_error_) +
                     L"\n\nВыйти без сохранения?", L"Выйти без сохранения", false)) {
      e.Veto();
      return;
    }
    if (second_workspace_) second_workspace_->stop_workspace();
    stop_workspace();
    for (int waited = 0; health_ && health_->worker_busy() && waited < 3000; waited += 20) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    e.Skip();
  });
  Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) { focused_workspace()->handle_workspace_key(e); });
  CallAfter([this] {
    if (config_.settings.window_state == "zoomed") Maximize();
    if (config_.settings.sash_pos > 0) hsplit_->SetSashPosition(config_.settings.sash_pos);
    if (config_.settings.vsash_pos > 0) vsplit_->SetSashPosition(config_.settings.vsash_pos);
    if (config_.settings.console_collapsed) set_console_collapsed(true);
    restore_columns();
    restoring_ = false;
    activate_shell_for_selected();
    set_workspace_mode(workspace_mode_from_key(config_.settings.workspace_mode), false);
    maybe_show_whats_new();
    if (config_.settings.check_updates_on_start) {
      using clock = std::chrono::system_clock;
      double now = std::chrono::duration<double>(clock::now().time_since_epoch()).count();
      if (now - config_.settings.last_update_check >= 24 * 3600) {
        check_updates_async(false);
      }
    }
  });
  maybe_run_backup();
}

AppFrame::~AppFrame() {
  stop_workspace();
  second_workspace_.reset();
  if (workspace_host_ && workspace_panel_) {
    if (auto* sizer = workspace_panel_->GetContainingSizer()) sizer->Detach(workspace_panel_);
    delete workspace_panel_;
  }
}

void AppFrame::stop_workspace() {
  if (!alive_->load()) return;
  if (session_) session_->cancel();
  if (bundle_run_) bundle_run_->cancel();
  if (runs_) runs_->clear_run_queue();
  alive_->store(false);
  if (!owner_) {
    if (health_) health_->stop();
    if (backups_) backups_->stop();
  }
  stop_all_shells();
  busy_timer_.Stop();
  result_fade_timer_.Stop();
  for (int waited = 0; worker_running_->load() && waited < 3000; waited += 20) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

bool AppFrame::is_busy() const {
  return busy_ || (second_workspace_ && second_workspace_->busy_);
}

bool AppFrame::server_busy(const std::string& id) const {
  return !id.empty() && (busy_server_id_ == id || (second_workspace_ && second_workspace_->busy_server_id_ == id));
}

AppFrame* AppFrame::focused_workspace() {
  auto* focus = wxWindow::FindFocus();
  if (focus && second_workspace_ && desk_split_->IsSplit() &&
      second_workspace_->workspace_panel_->IsDescendant(focus)) {
    return second_workspace_.get();
  }
  return this;
}

void AppFrame::handle_workspace_key(wxKeyEvent& e) {
  if (auto* focus = wxWindow::FindFocus()) {
    if (auto* tlw = wxGetTopLevelParent(focus); tlw && tlw != (owner_ ? owner_ : this)) {
      e.Skip();
      return;
    }
    if (terminal_ && (focus == terminal_ || terminal_->IsDescendant(focus))) {
      e.Skip();
      return;
    }
  }
  if (e.GetKeyCode() == WXK_F5) {
    if (workspace_mode_ == WorkspaceMode::Commands) request_saved_runs();
    else e.Skip();
    return;
  }
  if (e.GetKeyCode() == WXK_F2) {
    if (workspace_mode_ != WorkspaceMode::Commands) {
      e.Skip();
      return;
    }
    if (auto* c = selected_command()) {
      CommandDialog dlg(this, *c, config_, wxString::FromUTF8("Команда: " + c->name));
      dlg.setup_layout(&config_.settings, "command", true, [this] { persist(); });
      if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
        *config_.command_by_id(c->id) = dlg.result;
        config_.settings.last_group_by_server[dlg.result.server_id] = dlg.result.group_id;
        persist();
        refresh_servers(dlg.result.server_id);
      }
    }
    return;
  }
  if (e.GetKeyCode() == WXK_F1) {
    show_help();
    return;
  }
  if (e.ControlDown() && (e.GetKeyCode() == 'J' || e.GetKeyCode() == 'j')) {
    show_journal();
    return;
  }
  if (e.ControlDown() && !e.AltDown() && !e.ShiftDown() && (e.GetKeyCode() == 'H' || e.GetKeyCode() == 'h')) {
    set_workspace_mode(WorkspaceMode::Health);
    return;
  }
  if (e.ControlDown() && !e.AltDown() && !e.ShiftDown() && (e.GetKeyCode() == 'B' || e.GetKeyCode() == 'b')) {
    set_workspace_mode(WorkspaceMode::Backup);
    return;
  }
  if (e.ControlDown() && e.GetKeyCode() == ',') {
    (owner_ ? owner_ : this)->open_settings();
    return;
  }
  if (e.ControlDown() && !e.AltDown() && !e.ShiftDown() &&
      (e.GetKeyCode() == WXK_UP || e.GetKeyCode() == WXK_NUMPAD_UP || e.GetKeyCode() == WXK_DOWN ||
       e.GetKeyCode() == WXK_NUMPAD_DOWN)) {
    if (auto* focus = wxWindow::FindFocus()) {
      const int delta =
          (e.GetKeyCode() == WXK_UP || e.GetKeyCode() == WXK_NUMPAD_UP) ? -1 : 1;
      if (commands_ && (focus == commands_ || commands_->IsDescendant(focus))) {
        move_selected_command(delta);
        return;
      }
      if (servers_ && (focus == servers_ || servers_->IsDescendant(focus))) {
        move_selected_server(delta);
        return;
      }
    }
  }
  e.Skip();
}

void AppFrame::build_menu() {
  menu_bar_ = new ThemedMenuBar(this);
  auto* file = new wxMenu();
  file->Append(1001, L"Открыть папку конфига");
  file->Append(1002, L"Журнал команд…\tCtrl+J");
  file->Append(1005, L"Состояние VPS…\tCtrl+H");
  file->Append(1006, L"Резервные копии VPS…\tCtrl+B");
  file->AppendSeparator();
  file->Append(1003, L"Экспорт…");
  file->Append(1004, L"Импорт…");
  file->Append(1007, L"Восстановить профиль из копии…");
  file->AppendSeparator();
  file->Append(wxID_EXIT, L"Выход");
  menu_bar_->AddMenu(L"Файл", file);
  auto* opt = new wxMenu();
  opt->Append(1010, L"Настройки…\tCtrl+,");
  opt->AppendSeparator();
  master_pw_menu_item_ =
      opt->Append(1011, config_.has_vault ? L"Сменить мастер-пароль…" : L"Задать мастер-пароль…");
  menu_bar_->AddMenu(L"Настройки", opt);
  auto* help = new wxMenu();
  help->Append(1020, L"Содержание\tF1");
  help->Append(1021, L"Частые команды");
  help->AppendSeparator();
  help->Append(1022, L"Проверить обновления…");
  help->Append(1023, L"Что нового…");
  help->Append(1024, L"Задачи…");
  help->AppendSeparator();
  help->Append(wxID_ABOUT, L"О программе");
  menu_bar_->AddMenu(L"Справка", help);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_directory(app_dir()); }, 1001);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_journal(); }, 1002);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { focused_workspace()->set_workspace_mode(WorkspaceMode::Health); }, 1005);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { focused_workspace()->set_workspace_mode(WorkspaceMode::Backup); }, 1006);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { export_config(); }, 1003);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { import_config(); }, 1004);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { restore_profile(); }, 1007);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(); }, 1010);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    if (config_.has_vault) {
      ChangeMasterDialog d(this, vault_, config_.settings.allow_short_master_password);
      d.setup_layout(&config_.settings, "change_master", false, [this] { persist(); });
      if (d.ShowModal() == wxID_OK && d.ok) {
        persist();
        wxMessageBox(L"Мастер-пароль обновлён.", L"Мастер-пароль");
      }
    } else {
      CreateMasterDialog d(this, config_, vault_, config_.settings.allow_short_master_password);
      d.setup_layout(&config_.settings, "create_master", false, [this] { persist(); });
      if (d.ShowModal() == wxID_OK && d.ok) {
        persist();
        if (master_pw_menu_item_) master_pw_menu_item_->SetItemLabel(L"Сменить мастер-пароль…");
        wxMessageBox(L"Мастер-пароль задан. При следующем запуске понадобится ввести его.",
                     L"Мастер-пароль");
      }
    }
  }, 1011);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_help(); }, 1020);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_help("Команды"); }, 1021);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { check_updates_interactive(); }, 1022);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_whats_new(); }, 1023);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    TodoDialog dlg(this, config_.settings.todos, [this] { persist(); });
    dlg.setup_layout(&config_.settings, "todos", true, [this] { persist(); });
    dlg.ShowModal();
  }, 1024);
  Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_about_dialog(this, resolve_version()); }, wxID_ABOUT);
}

void AppFrame::build_ui() {
  const int pad = FromDIP(10);
  const int gap = FromDIP(8);
  auto add_btn = [gap](wxSizer* sz, wxWindow* btn) {
    sz->Add(btn, 0, wxRIGHT | wxBOTTOM, gap);
  };
  auto* panel = workspace_panel_ = new wxPanel(workspace_host_ ? workspace_host_ : this);
  wxWindow* split_parent = panel;
  if (!owner_) {
    desk_split_ = new wxSplitterWindow(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
    desk_split_->SetSashGravity(0.5);
    desk_split_->SetMinimumPaneSize(FromDIP(360));
    desk_primary_ = new wxPanel(desk_split_);
    split_parent = desk_primary_;
  }
  vsplit_ = new wxSplitterWindow(split_parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
  auto* top = new wxPanel(vsplit_);
  hsplit_ = new wxSplitterWindow(top, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
  auto* left = new wxPanel(hsplit_);
  server_sidebar_ = left;
  left->SetName(L"chrome");
  auto* right = workspace_ = new wxPanel(hsplit_);
  server_search_ = new wxTextCtrl(left, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
#if wxCHECK_VERSION(3, 1, 0)
  server_search_->SetHint(L"Поиск VPS…");
#endif
  auto* servers_card = new RoundedCard(left);
  servers_ = new StripedListCtrl(servers_card, wxID_ANY,
                                 wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  setup_server_columns();
  auto* servers_sz = new wxBoxSizer(wxVERTICAL);
  servers_sz->Add(servers_, 1, wxEXPAND);
  servers_card->SetSizer(servers_sz);
  auto* sbtns = new wxWrapSizer(wxHORIZONTAL);
  auto* sadd = make_button(left, L"Добавить", BtnIcon::Plus);
  auto* tools = make_button(left, L"Инструменты", BtnIcon::Terminal);
  tools->SetToolTip(L"Консоль, PuTTY, WinSCP, проверка связи. Также — правый клик по VPS.");
  add_btn(sbtns, sadd);
  add_btn(sbtns, tools);
  extra_tools_parent_ = left;
  extra_tools_sizer_ = new wxWrapSizer(wxHORIZONTAL);
  auto* ls = new wxBoxSizer(wxVERTICAL);
  servers_section_ = section_label(left, L"VPS-серверы");
  ls->Add(servers_section_, 0, wxBOTTOM, gap);
  auto* search_row = new wxBoxSizer(wxHORIZONTAL);
  search_row->Add(server_search_, 1, wxEXPAND | wxRIGHT, gap);
  server_archive_cb_ = new ThemedCheckBox(left, wxID_ANY, L"Архив");
  server_archive_cb_->SetToolTip(L"Показать архивные VPS вместо рабочих");
  search_row->Add(server_archive_cb_, 0, wxALIGN_CENTER_VERTICAL);
  ls->Add(search_row, 0, wxEXPAND | wxBOTTOM, gap);
  ls->Add(servers_card, 1, wxEXPAND);
  ls->Add(sbtns, 0, wxTOP, pad);
  ls->Add(extra_tools_sizer_, 0);
  left->SetSizer(ls);
  // Внешние программы гасятся на время SSH; списки команд/связок доступны —
  // новый запуск встаёт в общую очередь. Правка VPS — двойной клик и меню.
  busy_disable_ = {tools};
  rebuild_extra_tools();

  mode_stack_ = new wxPanel(right);
  mode_stack_->SetName(L"card-page");
  commands_workspace_ = new wxPanel(mode_stack_);
  commands_workspace_->SetName(L"card-page");
  files_host_ = new wxPanel(mode_stack_);
  files_host_->SetName(L"card-page");
  files_host_sz_ = new wxBoxSizer(wxVERTICAL);
  files_host_->SetSizer(files_host_sz_);
  files_host_->Hide();

  auto* right_nb = command_sections_ = new RoundedNotebook(commands_workspace_);

  auto* groups_page = new wxPanel(right_nb);
  groups_page->SetName(L"card-page");
  groups_page->SetBackgroundColour(Theme::elevated());
  groups_page->SetForegroundColour(Theme::text());
  groups_nb_ = new RoundedNotebook(groups_page);
  auto* first_page = new wxPanel(groups_nb_);
  first_page->SetName(L"card-page");
  first_page->SetBackgroundColour(Theme::elevated());
  first_page->SetForegroundColour(Theme::text());
  auto* page_sz = new wxBoxSizer(wxVERTICAL);
  commands_ = new StripedListCtrl(first_page, wxID_ANY, wxLC_REPORT | wxBORDER_NONE);
  setup_command_columns();
  page_sz->Add(commands_, 1, wxEXPAND);
  first_page->SetSizer(page_sz);
  groups_nb_->AddPage(first_page, L"Общее");
  group_tab_ids_.push_back("");
  auto* cadd = add_command_btn_ = make_button(groups_page, L"Добавить", BtnIcon::Plus);
  auto* presets = presets_btn_ = make_button(groups_page, L"Пресеты…", BtnIcon::List);
  auto* gadd = make_button(groups_page, L"Группа", BtnIcon::FolderPlus);
  gadd->SetToolTip(L"Новая группа. Правый клик по вкладке — переименовать или удалить.");
  // Пара — одно окно для переноса: на узкой панели «Запустить» и «Стоп» не разъезжаются.
  auto* run_pair = new wxPanel(groups_page, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
  run_pair->SetName(L"card-page");
  run_pair->SetBackgroundColour(Theme::elevated());
  stop_btn_ = make_button(run_pair, L"Стоп", BtnIcon::Stop);
  stop_btn_->SetToolTip(L"Остановить текущую команду");
  run_btn_ = accent_button(run_pair, L"Запустить", BtnIcon::Play);
  run_btn_->SetToolTip(L"F5, Enter или двойной клик");
  stop_btn_->Enable(false);
  auto* pair_sz = new wxBoxSizer(wxHORIZONTAL);
  pair_sz->Add(run_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  pair_sz->Add(stop_btn_, 0, wxALIGN_CENTER_VERTICAL);
  run_pair->SetSizer(pair_sz);
  // Без wxEXTEND_LAST_ON_EACH_LINE: иначе последняя кнопка ряда растягивается на всю ширину.
  auto* cbtns = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
  add_btn(cbtns, run_pair);
  add_btn(cbtns, cadd);
  add_btn(cbtns, presets);
  add_btn(cbtns, gadd);
  auto* gs = new wxBoxSizer(wxVERTICAL);
  auto* command_search_row = new wxBoxSizer(wxHORIZONTAL);
  command_search_ = new wxTextCtrl(groups_page, wxID_ANY);
  command_search_->SetHint(L"Поиск команд");
  command_search_->SetToolTip(L"Поиск по названию и тексту команды");
  search_all_groups_ = new ThemedCheckBox(groups_page, wxID_ANY, L"Все группы");
  command_search_row->Add(command_search_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  command_search_row->Add(search_all_groups_, 0, wxALIGN_CENTER_VERTICAL);
  command_search_->SetMinSize(FromDIP(wxSize(190, -1)));
  cbtns->Add(command_search_row, 0, wxALIGN_CENTER_VERTICAL | wxBOTTOM, gap);
  gs->Add(cbtns, 0, wxEXPAND);
  gs->Add(groups_nb_, 1, wxEXPAND);
  command_search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { refresh_commands(); });
  search_all_groups_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { refresh_commands(); });
  command_details_ = new wxTextCtrl(groups_page, wxID_ANY, L"", wxDefaultPosition, FromDIP(wxSize(-1, 76)),
                                    wxTE_MULTILINE | wxTE_READONLY);
  command_details_->SetName(L"Детали команды");
  style_text(command_details_, true);
  gs->Add(command_details_, 0, wxEXPAND | wxTOP, gap);
  command_details_->Hide();
  groups_page->SetSizer(gs);

  auto* bundles_page = new wxPanel(right_nb);
  bundles_page->SetName(L"card-page");
  bundles_page->SetBackgroundColour(Theme::elevated());
  bundles_page->SetForegroundColour(Theme::text());
  auto* bundles_card = new RoundedCard(bundles_page);
  bundles_ = new StripedListCtrl(bundles_card, wxID_ANY, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  bundles_->AppendColumn(L"Название", wxLIST_FORMAT_LEFT, FromDIP(160));
  bundles_->AppendColumn(L"Команд", wxLIST_FORMAT_LEFT, FromDIP(70));
  bundles_->AppendColumn(L"Пауза", wxLIST_FORMAT_LEFT, FromDIP(70));
  bundles_->AppendColumn(L"Последний раз", wxLIST_FORMAT_LEFT, FromDIP(160));
  auto* bundles_sz = new wxBoxSizer(wxVERTICAL);
  bundles_sz->Add(bundles_, 1, wxEXPAND);
  bundles_card->SetSizer(bundles_sz);
  auto* bbtns = new wxWrapSizer(wxHORIZONTAL);
  auto* badd = make_button(bundles_page, L"Добавить", BtnIcon::Plus);
  auto* bedit = make_button(bundles_page, L"Изменить", BtnIcon::Pencil);
  auto* bsteps = make_button(bundles_page, L"По шагам", BtnIcon::List);
  auto* bdel = make_button(bundles_page, L"Удалить", BtnIcon::Trash);
  auto* brun = make_button(bundles_page, L"Запустить связку", BtnIcon::Play);
  bundle_run_btn_ = brun;
  bundles_stop_btn_ = make_button(bundles_page, L"Остановить текущий", BtnIcon::Stop);
  bundles_stop_btn_->Enable(false);
  add_btn(bbtns, badd);
  add_btn(bbtns, bedit);
  add_btn(bbtns, bsteps);
  add_btn(bbtns, bdel);
  add_btn(bbtns, brun);
  add_btn(bbtns, bundles_stop_btn_);
  auto* bs = new wxBoxSizer(wxVERTICAL);
  bs->Add(bundles_card, 1, wxEXPAND);
  bs->Add(bbtns, 0, wxTOP, gap);
  bundles_page->SetSizer(bs);

  right_nb->AddPage(groups_page, L"Группы");
  right_nb->AddPage(bundles_page, L"Связки");
  right_nb->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this, right_nb, bundles_page](wxBookCtrlEvent& e) {
    const int sel = e.GetSelection();
    if (sel >= 0 && right_nb->GetPage(static_cast<std::size_t>(sel)) == bundles_page) {
      refresh_bundles();
    }
    e.Skip();
  });

  auto* server_header = server_header_ = new wxPanel(right);
  server_header->SetName(L"server-header");
  server_header->SetBackgroundColour(Theme::elevated());
  server_heading_ = new wxStaticText(server_header, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                                    wxST_ELLIPSIZE_END);
  server_heading_->SetName(L"heading");
  server_meta_ = new wxStaticText(server_header, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                                 wxST_ELLIPSIZE_END);
  server_meta_->SetName(L"muted");
  auto* head = new wxBoxSizer(wxVERTICAL);
  head->Add(server_heading_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
  head->AddSpacer(FromDIP(2));
  head->Add(server_meta_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, gap);
  server_header->SetSizer(head);

  auto* mode_row = new wxBoxSizer(wxHORIZONTAL);
  mode_nav_ = mode_row;
  mode_btns_.clear();
  for (int i = 0; i < kWorkspaceModeCount; ++i) {
    const auto mode = workspace_mode_from_int(i);
    auto* btn = make_button(right, workspace_mode_label(mode));
    btn->SetModeTab(mode == workspace_mode_);
    btn->SetToolTip(i == 0   ? L"Команды и связки выбранного VPS"
                    : i == 1 ? L"Состояние выбранного VPS (Ctrl+H)"
                    : i == 2 ? L"Резервные копии VPS (Ctrl+B)"
                             : L"Файлы выбранного VPS по SFTP");
    mode_btns_.push_back(btn);
    mode_row->Add(btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    if (mode == WorkspaceMode::Health) {
      health_alert_count_ = new wxStaticText(right, wxID_ANY, L"", wxDefaultPosition,
                                             FromDIP(wxSize(30, -1)), wxALIGN_CENTER | wxST_NO_AUTORESIZE);
      health_alert_count_->SetMinSize(FromDIP(wxSize(30, -1)));
      mode_row->Add(health_alert_count_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    }
    btn->Bind(wxEVT_BUTTON, [this, mode](wxCommandEvent&) { set_workspace_mode(mode); });
  }
  if (mode_btns_.size() > static_cast<std::size_t>(WorkspaceMode::Health)) {
    health_btn_ = mode_btns_[static_cast<std::size_t>(WorkspaceMode::Health)];
  }

  auto* qrow = new wxBoxSizer(wxHORIZONTAL);
  qrow->Add(new wxStaticText(commands_workspace_, wxID_ANY, L"Разовая команда:"), 0, wxALIGN_CENTER_VERTICAL);
  quick_ = new wxTextCtrl(commands_workspace_, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
  auto* qrun = make_button(commands_workspace_, L"Выполнить", BtnIcon::Play);
  quick_run_btn_ = qrun;
  quick_->SetMinSize(wxSize(-1, qrun->GetBestSize().GetHeight()));
  qrow->Add(quick_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, pad);
  qrow->Add(qrun, 0, wxALIGN_CENTER_VERTICAL);
  auto* cws = new wxBoxSizer(wxVERTICAL);
  cws->Add(right_nb, 1, wxEXPAND);
  cws->Add(qrow, 0, wxEXPAND | wxTOP, pad);
  commands_workspace_->SetSizer(cws);

  auto* mode_stack_sz = new wxBoxSizer(wxVERTICAL);
  mode_stack_sz->Add(commands_workspace_, 1, wxEXPAND);
  mode_stack_sz->Add(files_host_, 1, wxEXPAND);
  mode_stack_->SetSizer(mode_stack_sz);

  auto* rs = new wxBoxSizer(wxVERTICAL);
  workspace_server_picker_ = new ThemedChoice(right, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxArrayString{});
  workspace_server_picker_->SetToolTip(L"VPS этой рабочей панели");
  workspace_server_picker_->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) {
    const auto index = static_cast<std::size_t>(event.GetSelection());
    if (index >= workspace_picker_ids_.size() || workspace_picker_ids_[index] == workspace_server_id_) return;
    const auto id = workspace_picker_ids_[index];
    const auto* server = config_.server_by_id(id);
    if (!server) return;
    show_archived_servers_ = server->archived;
    server_archive_cb_->SetValue(show_archived_servers_);
    servers_section_->SetLabel(show_archived_servers_ ? L"Архив VPS" : L"VPS-серверы");
    server_filter_.clear();
    server_search_->ChangeValue(wxString{});
    refresh_servers(id);
  });
  rs->Add(workspace_server_picker_, 0, wxALIGN_RIGHT | wxBOTTOM, gap);
  workspace_server_picker_->Hide();
  rs->Add(server_header, 0, wxEXPAND | wxBOTTOM, gap);
  rs->Add(mode_row, 0, wxEXPAND | wxBOTTOM, gap);
  rs->Add(mode_stack_, 1, wxEXPAND);
  right->SetSizer(rs);
  hsplit_->SplitVertically(left, right, FromDIP(400));
  auto* ts = new wxBoxSizer(wxVERTICAL);
  ts->Add(hsplit_, 1, wxEXPAND);
  top->SetSizer(ts);

  auto* bottom = bottom_panel_ = new wxPanel(vsplit_);
  bottom_nb_ = new RoundedNotebook(bottom);

  auto* outp = new wxPanel(bottom_nb_);
  cwd_label_ = new wxStaticText(outp, wxID_ANY, L"Каталог: ~");
  cwd_label_->SetName(L"muted");
  cwd_reset_ = make_button(outp, L"Сбросить в ~", BtnIcon::Home);
  cwd_reset_->Enable(false);
  auto* clear = make_button(outp, L"Очистить", BtnIcon::Clear);
  auto* jbtn = make_button(outp, L"Журнал", BtnIcon::List);
  auto* out_card = new RoundedCard(outp);
  auto* run_output = new RunOutput(out_card);
  output_ = run_output;
  auto* follow_output = make_button(outp, L"К последним строкам", BtnIcon::None);
  follow_output->Hide();
  follow_output->Bind(wxEVT_BUTTON, [run_output](wxCommandEvent&) { run_output->follow_output(); });
  run_output->on_follow_changed = [follow_output](bool following) {
    if (follow_output->IsShown() == !following) return;
    follow_output->Show(!following);
    follow_output->GetParent()->Layout();
  };
  style_text(output_, true);
  auto* out_card_sz = new wxBoxSizer(wxVERTICAL);
  out_card_sz->Add(output_, 1, wxEXPAND);
  out_card->SetSizer(out_card_sz);
  bind_copy_on_select(output_, [this](const std::string& t) {
    status_->SetLabel(wxString::Format(L"Скопировано в буфер (%d симв.)", (int)t.size()));
  });
  auto* ot = new wxBoxSizer(wxHORIZONTAL);
  ot->Add(section_label(outp, L"Вывод"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  ot->Add(cwd_label_, 1, wxALIGN_CENTER_VERTICAL);
  ot->Add(cwd_reset_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
  ot->AddStretchSpacer();
  ot->Add(follow_output, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  ot->Add(jbtn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  ot->Add(clear, 0, wxALIGN_CENTER_VERTICAL);
  auto* os = new wxBoxSizer(wxVERTICAL);
  os->Add(ot, 0, wxEXPAND | wxALL, pad);
  auto* context_row = new wxBoxSizer(wxHORIZONTAL);
  output_context_ = new wxStaticText(outp, wxID_ANY, L"Нет вывода команд", wxDefaultPosition, wxDefaultSize,
                                     wxST_ELLIPSIZE_END);
  output_details_ = make_button(outp, L"Подробности", BtnIcon::List);
  output_details_->Disable();
  output_details_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_journal(output_entry_.id); });
  context_row->Add(output_context_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  context_row->Add(output_details_, 0, wxALIGN_CENTER_VERTICAL);
  os->Add(context_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  os->Add(out_card, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  outp->SetSizer(os);

  auto* shellp = new wxPanel(bottom_nb_);
  shell_connect_btn_ = make_button(shellp, L"Подключить", BtnIcon::Terminal);
  shell_disconnect_btn_ = make_button(shellp, L"Отключить", BtnIcon::Stop);
  shell_disconnect_btn_->Enable(false);
  shell_automation_cb_ = new ThemedCheckBox(shellp, wxID_ANY, L"Вывод команд сюда");
  shell_automation_cb_->SetValue(true);
  shell_automation_cb_->SetToolTip(
      L"Пока включено, F5 и связки пишут в Shell выбранного VPS (если он подключён). "
      L"У каждого VPS свой Shell. При каждом запуске FaTTY галочка снова включена.");
  shell_status_ = new wxStaticText(shellp, wxID_ANY, L"Выберите VPS и нажмите «Подключить»");
  shell_status_->SetName(L"muted");
  auto* shell_card = new RoundedCard(shellp);
  shell_stack_ = new wxPanel(shell_card);
  shell_stack_sz_ = new wxBoxSizer(wxVERTICAL);
  shell_stack_->SetSizer(shell_stack_sz_);
  auto* shell_card_sz = new wxBoxSizer(wxVERTICAL);
  shell_card_sz->Add(shell_stack_, 1, wxEXPAND);
  shell_card->SetSizer(shell_card_sz);
  auto* st = new wxBoxSizer(wxHORIZONTAL);
  st->Add(section_label(shellp, L"Shell"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  st->Add(shell_connect_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  st->Add(shell_disconnect_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  st->Add(shell_automation_cb_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  auto* ss = new wxBoxSizer(wxVERTICAL);
  ss->Add(st, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  ss->Add(shell_status_, 0, wxEXPAND | wxALL, pad);
  auto* shell_context_row = new wxBoxSizer(wxHORIZONTAL);
  shell_context_ = new wxStaticText(shellp, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
  shell_details_ = make_button(shellp, L"Подробности", BtnIcon::List);
  shell_details_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (auto it = shell_output_entries_.find(shell_active_id_); it != shell_output_entries_.end()) {
      show_journal(it->second.id);
    }
  });
  shell_context_row->Add(shell_context_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  shell_context_row->Add(shell_details_, 0, wxALIGN_CENTER_VERTICAL);
  ss->Add(shell_context_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  shell_context_->Hide();
  shell_details_->Hide();
  ss->Add(shell_card, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  shellp->SetSizer(ss);

  bottom_nb_->AddPage(outp, L"Вывод", true);
  bottom_nb_->AddPage(shellp, L"Shell", false);
  bottom_nb_->SetSideBySide(true);
  auto* bottom_sz = new wxBoxSizer(wxVERTICAL);
  bottom_sz->Add(bottom_nb_, 1, wxEXPAND);
  bottom->SetSizer(bottom_sz);
  vsplit_->SetWindowStyleFlag(vsplit_->GetWindowStyleFlag() & ~wxSP_PERMIT_UNSPLIT);
  vsplit_->SplitHorizontally(top, bottom, FromDIP(420));
  vsplit_->Bind(wxEVT_SPLITTER_DOUBLECLICKED, [](wxSplitterEvent& e) { e.Veto(); });
  vsplit_->Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
    bottom_nb_->SetSideBySide(!compact_workspace_ && event.GetSize().x >= FromDIP(1000));
    event.Skip();
  });

  shell_connect_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { shell_connect(); });
  shell_disconnect_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { shell_disconnect(); });
  shell_automation_cb_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
    session_automation_to_shell_ = shell_automation_cb_->GetValue();
    if (auto* term = active_terminal()) term->SetFocus();
  });
  bottom_nb_->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent& e) {
    if (e.GetSelection() == 1) focus_workspace_terminal();
    e.Skip();
  });

  auto* status_bar = new wxPanel(panel);
  status_bar->SetName(L"chrome");
  status_ = new wxStaticText(status_bar, wxID_ANY, L"Готово");
  status_->SetName(L"muted");
  status_->SetForegroundColour(Theme::muted());
  busy_gauge_ = new wxGauge(status_bar, wxID_ANY, 100, wxDefaultPosition, FromDIP(wxSize(120, 12)),
                            wxGA_HORIZONTAL | wxGA_SMOOTH);
  busy_gauge_->Hide();
  config_save_notice_ = new wxStaticText(status_bar, wxID_ANY, L"Изменения не сохранены",
                                        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
  config_retry_btn_ = make_button(status_bar, L"Повторить", BtnIcon::Refresh);
  config_save_notice_->Hide();
  config_retry_btn_->Hide();
  config_retry_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!persist()) wxMessageBox(wxString::FromUTF8(config_save_error_), L"Изменения не сохранены",
                                 wxOK | wxICON_ERROR, this);
  });
  queue_btn_ = make_button(status_bar, L"Очередь", BtnIcon::List);
  queue_btn_->Disable();
  queue_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { open_queue(); });
  console_btn_ = make_button(status_bar, L"Свернуть консоль", BtnIcon::None);
  console_btn_->SetToolTip(L"Свернуть или открыть панель «Вывод / Shell»");
  console_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    set_console_collapsed(vsplit_->IsSplit());
    persist();
  });
  fleet_btn_ = make_button(status_bar, L"Требуют внимания");
  fleet_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    show_fleet_summary(!fleet_panel_ || !fleet_panel_->IsShown());
  });
  auto* sbs = new wxBoxSizer(wxHORIZONTAL);
  sbs->Add(status_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, pad);
  sbs->Add(config_save_notice_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  sbs->Add(config_retry_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  sbs->Add(fleet_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  if (!owner_) {
    second_workspace_btn_ = make_button(status_bar, L"Две панели");
    second_workspace_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { toggle_second_workspace(); });
    sbs->Add(second_workspace_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  }
  sbs->Add(queue_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  sbs->Add(console_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  sbs->Add(busy_gauge_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
  status_bar->SetSizer(sbs);
  status_bar->SetMinSize(wxSize(-1, FromDIP(26)));
  busy_timer_.SetOwner(this);
  result_fade_timer_.SetOwner(this);
  title_quirk_timer_.SetOwner(this);
  Bind(wxEVT_TIMER, [this](wxTimerEvent& e) {
    if (&e.GetTimer() == &busy_timer_) update_busy_indicator();
    else if (&e.GetTimer() == &result_fade_timer_) {
      refresh_result_colours();
      refresh_server_health();
    }
    else if (&e.GetTimer() == &title_quirk_timer_) {
      if (!title_before_quirk_.empty()) {
        SetTitle(wxString::FromUTF8(title_before_quirk_));
        title_before_quirk_.clear();
      }
    }
  });
  result_fade_timer_.Start(15000);

  auto* root = new wxBoxSizer(wxVERTICAL);
  if (desk_split_) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(vsplit_, 1, wxEXPAND | wxALL, pad);
    desk_primary_->SetSizer(layout);
    desk_split_->Initialize(desk_primary_);
    desk_split_->Bind(wxEVT_SPLITTER_DOUBLECLICKED, [](wxSplitterEvent& e) { e.Veto(); });
    root->Add(desk_split_, 1, wxEXPAND);
  } else {
    root->Add(vsplit_, 1, wxEXPAND | wxALL, pad);
  }
  root->Add(status_bar, 0, wxEXPAND);
  panel->SetSizer(root);
  if (workspace_host_) {
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(panel, 1, wxEXPAND);
    workspace_host_->SetSizer(layout);
  } else {
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(menu_bar_, 0, wxEXPAND);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);
  }

  server_search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
    server_filter_ = trim(std::string(server_search_->GetValue().utf8_string()));
    refresh_servers({}, true);
  });
  server_archive_cb_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
    show_archived_servers_ = server_archive_cb_->GetValue();
    if (servers_section_) {
      servers_section_->SetLabel(show_archived_servers_ ? L"Архив VPS" : L"VPS-серверы");
    }
    refresh_servers();
  });
  auto refresh_server_context = [this](wxListEvent&) {
    sync_quick_draft();
    const auto* server = selected_server();
    workspace_server_id_ = server ? server->id : std::string{};
    server_selection_required_ = !server;
    update_workspace_picker();
    rebuild_group_tabs();
    refresh_commands();
    activate_shell_for_selected();
    sync_mode_panels_to_server();
  };
  servers_->Bind(wxEVT_LIST_ITEM_SELECTED, refresh_server_context);
  servers_->Bind(wxEVT_LIST_ITEM_DESELECTED, refresh_server_context);
  servers_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) {
    auto* s = selected_server();
    if (!s) return;
    auto providers =
        hosting_provider_choices(config_.settings.hosting_providers, config_.servers, s->provider);
    ServerDialog dlg(this, *s, wxString::FromUTF8("VPS: " + s->name), false, std::move(providers));
    dlg.setup_layout(&config_.settings, "server", false, [this] { persist(); });
    if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
      *s = dlg.result;
      remember_hosting_provider(config_.settings, s->provider);
      persist();
      if (health_) health_->reevaluate_cached();
      refresh_servers(s->id);
      if (health_panel_) health_panel_->reload();
    }
  });
  auto on_command_selection = [this](wxListEvent&) { update_command_details(); };
  commands_->Bind(wxEVT_LIST_ITEM_SELECTED, on_command_selection);
  commands_->Bind(wxEVT_LIST_ITEM_DESELECTED, on_command_selection);
  commands_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { request_saved_runs(); });
  commands_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& e) {
    const auto ids = command_column_ids();
    const int col = e.GetColumn();
    if (col < 0 || col >= static_cast<int>(ids.size())) return;
    sort_visible_commands(ids[static_cast<std::size_t>(col)], true);
  });
  servers_->Bind(wxEVT_LIST_COL_END_DRAG, [this](wxListEvent& e) {
    if (e.GetInt() >= 0) {
      config_.settings.column_order["servers"] =
          moved_ids(server_column_ids(), e.GetColumn(), e.GetInt());
    }
    if (!restoring_) persist();
  });
  commands_->Bind(wxEVT_LIST_COL_END_DRAG, [this](wxListEvent& e) {
    if (e.GetInt() >= 0) {
      config_.settings.column_order[config_.settings.extended_command_columns ? "commands" : "commands_compact"] =
          moved_ids(command_column_ids(), e.GetColumn(), e.GetInt());
      apply_command_sort_visual();
    }
    if (!restoring_) persist();
  });

  sadd->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto draft = Server::make_new();
    suggest_server_ui_colours(config_.servers, draft.ui_colour_dark, draft.ui_colour_light);
    auto providers = hosting_provider_choices(config_.settings.hosting_providers, config_.servers);
    ServerDialog dlg(this, draft, L"Новый VPS", true, std::move(providers));
    dlg.setup_layout(&config_.settings, "server", false, [this] { persist(); });
    if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
      remember_hosting_provider(config_.settings, dlg.result.provider);
      const bool first_server = config_.servers.empty();
      config_.servers.push_back(dlg.result);
      refresh_servers(dlg.result.id);
      if (persist() && first_server && ask_confirm(this, L"VPS добавлен",
                                   L"Проверить подключение к " + server_target(dlg.result) + L"?",
                                   L"Проверить подключение", false, BtnIcon::Play)) {
        run_command(dlg.result, "echo OK && hostname && whoami && pwd", 30, true,
                    "Проверка " + dlg.result.name, "", "test");
      }
    }
  });
  tools->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_tools_menu(); });
  gadd->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_group(); });
  groups_nb_->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent& e) {
    if (updating_groups_) return;
    if (config_.settings.quick_history_per_group) {
      if (quick_hist_pos_ >= 0) quick_->ChangeValue(wxString::FromUTF8(quick_draft_));
      reset_quick_history_nav();
    }
    attach_commands_page(e.GetSelection());
    if (auto* s = selected_server()) {
      config_.settings.last_group_by_server[s->id] = current_group_id();
    }
    refresh_commands();
  });
  cadd->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) {
      wxMessageBox(L"Сначала выберите или добавьте VPS.", L"Команда");
      return;
    }
    auto cmd = Command::make_new(s->id);
    cmd.timeout_sec = config_.settings.default_command_timeout;
    cmd.group_id = current_group_id();
    CommandDialog dlg(this, cmd, config_, L"Новая команда");
    dlg.setup_layout(&config_.settings, "command", true, [this] { persist(); });
    if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
      config_.commands.push_back(dlg.result);
      config_.settings.last_group_by_server[dlg.result.server_id] = dlg.result.group_id;
      persist();
      refresh_servers(dlg.result.server_id);
    }
  });
  presets->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) {
      wxMessageBox(L"Сначала выберите или добавьте VPS.", L"Пресеты");
      return;
    }
    PresetDialog dlg(this, config_, s->id, current_group_id());
    dlg.setup_layout(&config_.settings, "preset", false, [this] { persist(); });
    dlg.ShowModal();
    if (dlg.dirty()) {
      persist();
      rebuild_group_tabs();
      refresh_commands();
    }
    if (dlg.added_count() || dlg.updated_count() || dlg.skipped_count()) {
      status_->SetLabel(wxString::Format(L"Пресеты: добавлено %d, обновлено %d, пропущено %d", dlg.added_count(),
                                         dlg.updated_count(), dlg.skipped_count()));
    } else if (dlg.dirty()) {
      status_->SetLabel(L"Пресеты: библиотека и параметры VPS сохранены");
    }
  });
  run_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s || selected_commands().empty()) {
      wxMessageBox(L"Выберите VPS и команду.", L"Запуск");
      return;
    }
    request_saved_runs();
  });
  auto on_stop = [this](wxCommandEvent&) {
    if (runs_) runs_->pause_queue();
    if (bundle_run_ && bundle_run_->active()) {
      bundle_run_->cancel();
      if (session_) {
        session_->cancel();
      } else if (bundle_run_) {
        bundle_run_->finish("прервано");
      }
      return;
    }
    if (session_) session_->cancel();
  };
  stop_btn_->Bind(wxEVT_BUTTON, on_stop);
  bundles_stop_btn_->Bind(wxEVT_BUTTON, on_stop);
  qrun->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* s = selected_server();
    auto cmd = trim(std::string(quick_->GetValue().utf8_string()));
    if (!s || cmd.empty()) return;
    if ((config_.settings.confirm_before_run || s->environment == ServerEnvironment::Production) &&
        !ask_confirm(this, L"Разовая команда", L"VPS: " + server_target(*s), L"Запустить", false,
                     BtnIcon::Play, wxString::FromUTF8(cmd))) return;
    if (run_command(*s, cmd, config_.settings.default_command_timeout, true, "разовая команда", "", "quick")) {
      push_quick_history(cmd);
      quick_->ChangeValue(wxEmptyString);
    }
  });
  quick_->Bind(wxEVT_TEXT_ENTER, [this, qrun](wxCommandEvent&) {
    wxCommandEvent ev(wxEVT_BUTTON);
    qrun->GetEventHandler()->ProcessEvent(ev);
  });
  quick_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
    const int key = e.GetKeyCode();
    if (key == WXK_UP) {
      if (navigate_quick_history(-1)) return;
    } else if (key == WXK_DOWN) {
      if (navigate_quick_history(+1)) return;
    } else if (quick_hist_pos_ >= 0 && key != WXK_LEFT && key != WXK_RIGHT && key != WXK_HOME && key != WXK_END &&
               key != WXK_SHIFT && key != WXK_CONTROL && key != WXK_ALT) {
      // Начали править выбранную из истории строку — дальше это уже черновик.
      quick_hist_pos_ = -1;
      quick_draft_.clear();
    }
    e.Skip();
  });
  quick_->SetToolTip(L"↑/↓ — история разовых команд этого VPS");
  cwd_reset_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    remote_cwd_.erase(s->id);
    update_cwd_label();
    status_->SetLabel(L"Рабочий каталог сброшен в домашний");
  });
  clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    output_->Clear();
    output_entry_ = {};
    refresh_output_context(false);
  });
  jbtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_journal(); });

  auto edit_bundle = [this](bool is_new) {
    auto* s = selected_server();
    if (!s) {
      wxMessageBox(L"Сначала выберите или добавьте VPS.", L"Связка");
      return;
    }
    if (config_.commands_for(s->id).empty()) {
      wxMessageBox(L"Сначала добавьте хотя бы одну команду.", L"Связка");
      return;
    }
    Bundle src;
    wxString title = L"Новая связка";
    if (is_new) {
      src = Bundle::make_new(s->id);
    } else {
      auto* b = selected_bundle();
      if (!b) {
        wxMessageBox(L"Выберите связку.", L"Связка");
        return;
      }
      src = *b;
      title = wxString::FromUTF8("Связка: " + b->name);
    }
    BundleDialog dlg(this, src, config_, title);
    dlg.setup_layout(&config_.settings, "bundle", true, [this] { persist(); });
    if (dlg.ShowModal() != wxID_OK || !dlg.accepted) return;
    if (is_new) {
      config_.bundles.push_back(dlg.result);
    } else if (auto* b = config_.bundle_by_id(dlg.result.id)) {
      *b = dlg.result;
    }
    persist();
    refresh_bundles();
  };
  badd->Bind(wxEVT_BUTTON, [edit_bundle](wxCommandEvent&) { edit_bundle(true); });
  bedit->Bind(wxEVT_BUTTON, [edit_bundle](wxCommandEvent&) { edit_bundle(false); });
  bsteps->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { open_bundle_steps(); });
  bdel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto* b = selected_bundle();
    if (!b) return;
    if (!ask_confirm(this, L"Связка", L"Удалить связку «" + wxString::FromUTF8(b->name) + L"»?", L"Удалить",
                     false, BtnIcon::Trash))
      return;
    auto id = b->id;
    config_.bundles.erase(std::remove_if(config_.bundles.begin(), config_.bundles.end(),
                                         [&](const Bundle& x) { return x.id == id; }),
                          config_.bundles.end());
    persist();
    refresh_bundles();
  });
  brun->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { start_bundle(); });
  bundles_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { open_bundle_steps(); });
  servers_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) { show_servers_context_menu(e.GetIndex()); });
  commands_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) { show_commands_context_menu(e.GetIndex()); });
  bundles_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) { show_bundles_context_menu(e.GetIndex()); });
  groups_nb_->Bind(wxEVT_TAB_RIGHT_CLICK, [this](wxCommandEvent& e) { show_group_tab_context_menu(e.GetInt()); });
  right_nb->Bind(wxEVT_TAB_RIGHT_CLICK, [this, right_nb, groups_page, bundles_page](wxCommandEvent& e) {
    show_sections_tab_context_menu(e.GetInt(), groups_page, bundles_page);
  });
}

void AppFrame::show_journal(const std::string& entry_id) {
  if (!journal_window_) {
    journal_window_ = new JournalWindow(this, journal_, [this](const JournalEntry& e) {
      if (e.kind == "health") {
        if (!e.server_id.empty()) {
          refresh_servers(e.server_id);
        }
        set_workspace_mode(WorkspaceMode::Health);
        return;
      }
      auto* s = config_.server_by_id(e.server_id);
      if (!s) {
        wxMessageBox(L"VPS из этой записи больше нет в списке.", L"Журнал", wxOK | wxICON_ERROR, this);
        return;
      }
      if (e.kind == "bundle") {
        if (!config_.bundle_by_id(e.command_id)) {
          wxMessageBox(L"Связки из этой записи больше нет.", L"Журнал", wxOK | wxICON_ERROR, this);
          return;
        }
        start_bundle(e.command_id);
        return;
      }
      const auto* live = config_.command_by_id(e.command_id);
      const auto target = *s;
      Command command;
      command.id = e.command_id;
      command.name = e.title.empty() ? "Команда из журнала" : e.title;
      command.command = e.command;
      command.timeout_sec = e.timeout_sec;
      command.login_shell = e.login_shell;
      command.remote_shell = e.remote_shell;
      command.cd_before_run = true;
      auto directory = e.start_cwd && !e.start_cwd->empty() ? *e.start_cwd : "~";
      bool use_current = false;
      if (live && live->server_id == e.server_id) {
        const auto candidate = *live;
        const auto candidate_dir = command_run_working_dir(config_, candidate);
        const bool changed = candidate.command != e.command || candidate.login_shell != e.login_shell ||
                             candidate.timeout_sec != e.timeout_sec ||
                             (!e.remote_shell.empty() && effective_remote_shell(target, candidate) != e.remote_shell) ||
                             (candidate.cd_before_run && e.start_cwd && candidate_dir != *e.start_cwd);
        if (changed) {
          const wxArrayString choices{L"Версия из журнала", L"Текущая сохранённая команда"};
          wxSingleChoiceDialog choose(this, L"Текст или параметры запуска изменились. Какую версию показать перед запуском?",
                                      L"Повтор запуска", choices);
          choose.SetSelection(0);
          if (choose.ShowModal() != wxID_OK) return;
          use_current = choose.GetSelection() == 1;
          if (use_current) {
            command = candidate;
            directory = command.cd_before_run ? candidate_dir : std::string{};
          }
        }
      }
      wxString message = L"VPS: " + server_target(target);
      if (!e.host.empty() && e.target() != std::string(server_address(target).utf8_string())) {
        message += L"\nВ исходной записи: " + wxString::FromUTF8(e.target());
      }
      message += use_current ? L"\nВерсия: сохранённая команда" : L"\nВерсия: из журнала";
      message += L"\nКаталог: " + (directory.empty() ? wxString(L"текущий на VPS") : wxString::FromUTF8(directory));
      if (!e.start_cwd && !use_current) message += L" (в старой записи каталог запуска не сохранён)";
      if (!ask_confirm(this, L"Повтор запуска", message, L"Запустить", false,
                       BtnIcon::Play, wxString::FromUTF8(command.command))) return;
      run_command(target, command.command, command.timeout_sec, command.login_shell, command.name, command.id,
                  e.kind, {}, directory, command.cd_before_run, use_current ? effective_remote_shell(target, command)
                                                                            : (command.remote_shell.empty()
                                                                                   ? target.remote_shell : command.remote_shell));
    }, &config_.settings, [this] { return persist(); },
       [this](const JournalEntry& entry) { return reveal_journal_command(entry); },
       [this] {
         wxWindow* parent = journal_window_ ? static_cast<wxWindow*>(journal_window_) : this;
         return confirm_export_access(parent, vault_, config_);
       });
    journal_window_->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
      journal_window_ = nullptr;
      ev.Skip();
    });
  }
  journal_window_->Show();
  journal_window_->Raise();
  journal_window_->focus_entry(entry_id);
}

bool AppFrame::reveal_journal_command(const JournalEntry& entry) {
  const auto* command = config_.command_by_id(entry.command_id);
  if (!command || (!entry.server_id.empty() && command->server_id != entry.server_id)) return false;
  const auto* server = config_.server_by_id(command->server_id);
  if (!server) return false;
  const auto id = command->id;
  const auto server_id = server->id;
  const bool switch_mode = workspace_mode_ != WorkspaceMode::Commands;
  if (switch_mode) set_workspace_mode(WorkspaceMode::Commands, false);
  show_archived_servers_ = server->archived;
  server_archive_cb_->SetValue(show_archived_servers_);
  servers_section_->SetLabel(show_archived_servers_ ? L"Архив VPS" : L"VPS-серверы");
  server_search_->ChangeValue(L"");
  server_filter_.clear();
  command_search_->ChangeValue(L"");
  config_.settings.last_group_by_server[server_id] = command->group_id;
  workspace_command_id_ = id;
  if (!owner_) config_.settings.last_server_id = server_id;
  refresh_servers(server_id);
  command_sections_->SetSelection(0);
  const auto item = std::find(visible_command_ids_.begin(), visible_command_ids_.end(), id);
  if (item == visible_command_ids_.end()) return false;
  const auto row = static_cast<long>(std::distance(visible_command_ids_.begin(), item));
  commands_->SetItemState(row, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
  update_command_details();
  if (switch_mode && !owner_) {
    config_.settings.workspace_mode = workspace_mode_key(WorkspaceMode::Commands);
    if (!restoring_) persist();
  }
  CallAfter([this, id, alive = alive_] {
    if (!alive->load()) return;
    (owner_ ? owner_ : this)->Raise();
    const auto item = std::find(visible_command_ids_.begin(), visible_command_ids_.end(), id);
    if (item != visible_command_ids_.end()) commands_->focus_row(static_cast<long>(item - visible_command_ids_.begin()));
  });
  return true;
}

void AppFrame::init_backup_monitor() {
  BackupMonitor::Deps d;
  d.config = [this]() -> Config& { return config_; };
  d.server_busy = [this](const std::string& id) { return server_busy(id); };
  d.alive = alive_;
  d.journal = backup_journal_;
  d.persist = [this] { persist(); };
  d.on_change = [this, alive = alive_] {
    if (!alive->load()) return;
    if (backup_panel_) backup_panel_->reload();
    refresh_fleet_summary();
    if (second_workspace_) {
      if (second_workspace_->backup_panel_) second_workspace_->backup_panel_->reload();
      second_workspace_->refresh_fleet_summary();
    }
  };
  d.on_log = [this, alive = alive_](const std::string& /*job_id*/, const std::string& line) {
    if (!alive->load()) return;
    if (backup_panel_) backup_panel_->append_log(line);
    if (second_workspace_ && second_workspace_->backup_panel_) second_workspace_->backup_panel_->append_log(line);
  };
  backups_ = std::make_shared<BackupMonitor>(std::move(d));
  backups_->start();
}

void AppFrame::ensure_mode_panels() {
  if (!mode_stack_) return;
  if (!health_panel_ && health_) {
    health_panel_ = new HealthWindow(
        mode_stack_, health_.get(), &config_,
        [this](const std::string& id) {
          if (health_) health_->refresh(id);
        },
        [this] {
          if (health_) health_->refresh_all();
        },
        &config_.settings, [this] { persist(); });
    if (auto* sz = mode_stack_->GetSizer()) sz->Add(health_panel_, 1, wxEXPAND);
    health_panel_->Hide();
  }
  if (!backup_panel_ && backups_) {
    auto* s = selected_server();
    backup_panel_ = new BackupWindow(mode_stack_, &config_, backups_.get(), backup_journal_, &config_.settings,
                                     [this] { persist(); }, s ? s->id : std::string{},
                                     [this] { return confirm_export_access(this, vault_, config_); });
    if (auto* sz = mode_stack_->GetSizer()) sz->Add(backup_panel_, 1, wxEXPAND);
    backup_panel_->Hide();
  }
}

void AppFrame::open_files_for_selected() {
  if (!files_host_) return;
  auto* s = selected_server();
  for (auto& [id, win] : files_windows_) {
    if (win) win->Hide();
  }
  if (!s) {
    files_host_->Layout();
    return;
  }
  auto it = files_windows_.find(s->id);
  if (it != files_windows_.end() && it->second) {
    it->second->Show();
    files_host_->Layout();
    return;
  }
  auto start = guess_start_path(config_.commands_for(s->id));
  auto* win = new FilesWindow(files_host_, *s, start, &config_, [this] { return persist(); });
  files_windows_[s->id] = win;
  files_host_sz_->Add(win, 1, wxEXPAND);
  win->Show();
  files_host_->Layout();
}

void AppFrame::show_tools_menu() {
  wxMenu menu;
  menu.Append(2101, L"Открыть консоль");
  menu.Append(2102, L"PuTTY");
  menu.Append(2103, L"WinSCP");
  menu.AppendSeparator();
  menu.Append(2104, L"Проверить связь");
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_system_console(*s, config_.settings.ssh_path);
      status_->SetLabel(wxString::FromUTF8("Консоль открыта → " + s->name));
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"Консоль", wxOK | wxICON_ERROR, this);
    }
  }, 2101);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_putty_console(*s, config_.settings.putty_path);
      status_->SetLabel(wxString::FromUTF8("PuTTY открыт → " + s->name));
    } catch (const PuttyNotFoundError&) {
      const auto choice = ask_missing_tool(this, L"PuTTY");
      if (choice == MissingTool::Download) open_url(kPuttyDownloadUrl);
      else if (choice == MissingTool::Locate) {
        wxFileDialog dlg(this, L"putty.exe", L"", L"putty.exe", L"PuTTY|putty.exe", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
          config_.settings.putty_path = std::string(dlg.GetPath().utf8_string());
          persist();
          open_putty_console(*s, config_.settings.putty_path);
        }
      }
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"PuTTY", wxOK | wxICON_ERROR, this);
    }
  }, 2102);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_winscp(*s, config_.settings.winscp_path);
      status_->SetLabel(wxString::FromUTF8("WinSCP открыт → " + s->name));
    } catch (const WinSCPNotFoundError&) {
      const auto choice = ask_missing_tool(this, L"WinSCP");
      if (choice == MissingTool::Download) open_url(kWinscpDownloadUrl);
      else if (choice == MissingTool::Locate) {
        wxFileDialog dlg(this, L"WinSCP.exe", L"", L"WinSCP.exe", L"WinSCP|WinSCP.exe", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
          config_.settings.winscp_path = std::string(dlg.GetPath().utf8_string());
          persist();
          open_winscp(*s, config_.settings.winscp_path);
        }
      }
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"WinSCP", wxOK | wxICON_ERROR, this);
    }
  }, 2103);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (s) run_command(*s, "echo OK && hostname && whoami && pwd", 30, true, "Проверка " + s->name, "", "test");
  }, 2104);
  show_themed_menu(this, &menu);
}

void AppFrame::update_workspace_mode_ui() {
  ensure_mode_panels();
  if (commands_workspace_) commands_workspace_->Show(workspace_mode_ == WorkspaceMode::Commands);
  if (health_panel_) health_panel_->Show(workspace_mode_ == WorkspaceMode::Health);
  if (backup_panel_) backup_panel_->Show(workspace_mode_ == WorkspaceMode::Backup);
  if (files_host_) files_host_->Show(workspace_mode_ == WorkspaceMode::Files);
  if (mode_stack_) mode_stack_->Layout();
  for (std::size_t i = 0; i < mode_btns_.size(); ++i) {
    auto* btn = mode_btns_[i];
    if (!btn) continue;
    if (health_btn_ && btn == health_btn_) continue;
    const bool active = static_cast<int>(workspace_mode_) == static_cast<int>(i);
    btn->SetModeTab(active);
  }
  update_health_button();
}

void AppFrame::sync_mode_panels_to_server() {
  auto* s = selected_server();
  if (health_panel_) {
    if (s) health_panel_->select_server(s->id);
    health_panel_->reload();
  }
  if (backup_panel_) backup_panel_->set_preferred_server(s ? s->id : std::string{});
  if (workspace_mode_ == WorkspaceMode::Files) open_files_for_selected();
}

void AppFrame::set_workspace_mode(WorkspaceMode mode, bool user_action) {
  show_fleet_summary(false);
  workspace_mode_ = mode;
  if (user_action && !owner_) {
    config_.settings.workspace_mode = workspace_mode_key(mode);
    if (!restoring_) persist();
  }
  ensure_mode_panels();
  update_workspace_mode_ui();
  sync_mode_panels_to_server();
  if (status_ && !busy_) {
    status_->SetLabel(wxString::Format(L"Режим: %s", workspace_mode_label(workspace_mode_)));
  }
}

void AppFrame::show_help(const std::string& tab) {
  if (!help_window_) {
    help_window_ = new HelpWindow(this, [this](const std::string& cmd) { quick_->SetValue(wxString::FromUTF8(cmd)); },
                                &config_.settings, [this] { persist(); });
    help_window_->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
      help_window_ = nullptr;
      ev.Skip();
    });
  }
  help_window_->Show();
  if (!tab.empty()) help_window_->show_tab(tab);
  help_window_->Raise();
}

void AppFrame::maybe_show_whats_new() {
  auto current = release_version_id(resolve_version());
  if (!should_show_whats_new(config_.settings.last_seen_version, current)) {
    if (!current.empty() && config_.settings.last_seen_version != current) {
      config_.settings.last_seen_version = current;
      persist();
    }
    return;
  }
  show_whats_new();
}

void AppFrame::show_whats_new() {
  auto current = release_version_id(resolve_version());
  auto full = resolve_version();
  auto shown = current.empty() ? full : current;
  auto notes = whats_new_notes_for_build(kWhatsNew, full);
  if (trim(notes).empty()) notes = "В этой сборке коротких заметок пока нет.";
  WhatsNewDialog dlg(this, shown, notes);
  dlg.ShowModal();
  if (!current.empty() && config_.settings.last_seen_version != current) {
    config_.settings.last_seen_version = current;
    persist();
  }
}

void AppFrame::flash_quirk_title() {
  if (title_before_quirk_.empty()) {
    title_before_quirk_ = GetTitle().utf8_string();
  }
  const auto joke = quirk_chance(2) ? title_quirk_a() : title_quirk_b();
  SetTitle(wxString::FromUTF8(std::string(joke)));
  title_quirk_timer_.StartOnce(1600);
}

void AppFrame::note_successful_run(const std::string& status, const std::string& kind) {
  if (status != "ok") return;
  if (kind == "health" || kind == "backup") return;
  ++config_.settings.ok_run_tally;
  if (kind == "test" && quirk_chance(12)) {
    CallAfter([this] {
      if (status_) status_->SetLabel(wxString::FromUTF8(std::string(connection_ok_quirk_status())));
    });
  }
  bool hit_100 = false;
  if (config_.settings.ok_run_tally >= 100 && !config_.settings.ok_run_100_seen) {
    config_.settings.ok_run_100_seen = true;
    hit_100 = true;
    wxMessageBox(wxString::FromUTF8(std::string(milestone_100_message())), L"FaTTY", wxOK | wxICON_INFORMATION,
                 this);
  }
  if (hit_100 || config_.settings.ok_run_tally % 10 == 0) persist();
}

#ifdef __WXMSW__
WXLRESULT AppFrame::MSWWindowProc(WXUINT message, WXWPARAM wParam, WXLPARAM lParam) {
  if (message == WM_NCLBUTTONDOWN && wParam == HTSYSMENU && (::GetKeyState(VK_SHIFT) & 0x8000)) {
    flash_quirk_title();
    return 0;
  }
  return wxFrame::MSWWindowProc(message, wParam, lParam);
}
#endif

void AppFrame::check_updates_interactive() { check_updates_async(true); }

void AppFrame::check_updates_async(bool interactive) {
  if (checking_updates_) {
    if (interactive) status_->SetLabel(L"Проверка обновлений уже идёт…");
    return;
  }
  checking_updates_ = true;
  if (interactive) status_->SetLabel(L"Проверка обновлений…");
  auto alive = alive_;
  std::thread([this, alive, interactive] {
    UpdateCheckResult r;
    std::string err;
    try {
      r = check_for_updates(resolve_version());
    } catch (const std::exception& exc) {
      err = exc.what();
    }
    // На главный поток идём через wxTheApp: если окно уже закрыто, alive == false
    // и мы не трогаем this.
    wxTheApp->CallAfter([this, alive, interactive, r, err] {
      if (!alive->load()) return;
      checking_updates_ = false;
      if (!err.empty()) {
        if (interactive) {
          auto text = wxString::FromUTF8(err) + L"\n\nОткрыть страницу релизов в браузере?";
          if (ask_confirm(this, L"Обновления", text, L"Открыть страницу", true)) {
            open_url(std::string("https://github.com/") + kGithubOwner + "/" + kGithubRepo + "/releases");
          }
        } else {
          status_->SetLabel(L"Готово");
        }
        return;
      }
      bool persist_needed = false;
      if (r.status == "update") {
        std::string latest = r.latest.value_or("");
        const bool already_skipped =
            !interactive && !latest.empty() && latest == config_.settings.skipped_update_version;
        if (already_skipped) {
          status_->SetLabel(L"Готово");
        } else {
          status_->SetLabel(wxString::FromUTF8("Доступна версия " + (latest.empty() ? "?" : latest)));
          UpdateAvailableDialog dlg(this, r.current, latest);
          int ans = dlg.ShowModal();
          if (ans == wxID_YES) {
            status_->SetLabel(L"Скачивание установщика…");
            checking_updates_ = true;
            auto dest = std::filesystem::temp_directory_path() /
                        ("FaTTY-" + (latest.empty() ? std::string("update") : latest) + "-Setup.exe");
            auto preferred = r.download_url;
            std::thread([this, alive, latest, preferred, dest] {
              std::string err;
              try {
                download_installer(latest, preferred, dest);
              } catch (const std::exception& exc) {
                err = exc.what();
              }
              wxTheApp->CallAfter([this, alive, dest, err] {
                if (!alive->load()) return;
                checking_updates_ = false;
                if (!err.empty()) {
                  auto text = wxString::FromUTF8(err) + L"\n\nОткрыть страницу релизов в браузере?";
                  if (ask_confirm(this, L"Обновления", text, L"Открыть страницу", true)) {
                    open_url(std::string("https://github.com/") + kGithubOwner + "/" + kGithubRepo + "/releases");
                  }
                  status_->SetLabel(L"Готово");
                  return;
                }
                status_->SetLabel(L"Запуск установщика…");
                open_path(dest);
              });
            }).detach();
          } else if (dlg.dont_remind() && !latest.empty()) {
            if (config_.settings.skipped_update_version != latest) {
              config_.settings.skipped_update_version = latest;
              persist_needed = true;
            }
          } else if (config_.settings.skipped_update_version == latest) {
            config_.settings.skipped_update_version.clear();
            persist_needed = true;
          }
        }
      } else if (interactive && r.status == "current") {
        wxMessageBox(L"У вас актуальная версия.", L"Обновления", wxOK | wxICON_INFORMATION, this);
      } else if (interactive) {
        wxMessageBox(L"На GitHub пока нет опубликованных релизов.", L"Обновления", wxOK | wxICON_INFORMATION, this);
      } else {
        status_->SetLabel(L"Готово");
      }
      if (!interactive) {
        config_.settings.last_update_check =
            std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        persist_needed = true;
      }
      if (persist_needed) persist();
    });
  }).detach();
}

void AppFrame::open_settings() {
  SettingsDialog dlg(this, config_, vault_,
                     [this] {
                       journal_->max_entries = config_.settings.journal_max_entries;
                       apply_ui_theme();
                       rebuild_extra_tools();
                       refresh_result_colours();
                       persist();
                       if (health_) {
                         health_->reevaluate_cached();
                         health_->wake();
                       }
                       if (health_panel_) health_panel_->reload();
                       if (config_.settings.automation_to_shell_when_connected && active_shell() &&
                           active_shell()->running()) {
                         session_automation_to_shell_ = true;
                         update_shell_ui();
                       }
                     },
                     [this] {
                       if (config_.has_vault) {
                         ChangeMasterDialog d(this, vault_, config_.settings.allow_short_master_password);
                         d.setup_layout(&config_.settings, "change_master", false, [this] { persist(); });
                         if (d.ShowModal() == wxID_OK && d.ok) persist();
                       } else {
                         CreateMasterDialog d(this, config_, vault_,
                                              config_.settings.allow_short_master_password);
                         d.setup_layout(&config_.settings, "create_master", false, [this] { persist(); });
                         if (d.ShowModal() == wxID_OK && d.ok) {
                           persist();
                           if (master_pw_menu_item_) {
                             master_pw_menu_item_->SetItemLabel(L"Сменить мастер-пароль…");
                           }
                         }
                       }
                     },
                     [this] { check_updates_interactive(); }, [this] { refresh_servers(); });
  dlg.setup_layout(&config_.settings, "settings", true, [this] { persist(); });
  dlg.ShowModal();
}

bool AppFrame::backup_maintenance_busy() const {
  return (backup_panel_ && backup_panel_->maintenance_busy()) ||
         (second_workspace_ && second_workspace_->backup_maintenance_busy());
}

bool AppFrame::files_busy() const {
  if (backup_maintenance_busy() || (second_workspace_ && second_workspace_->files_busy())) return true;
  for (const auto& pair : files_windows_) {
    if (pair.second && pair.second->is_busy()) return true;
  }
  return false;
}

bool AppFrame::request_close_for_install() {
  if (backup_maintenance_busy() || !persist()) return false;
  closing_for_install_ = true;
  if (session_) session_->cancel();
  if (second_workspace_ && second_workspace_->session_) second_workspace_->session_->cancel();
  if (health_) health_->stop();
  wxWindowList top = wxTopLevelWindows;
  for (wxWindow* w : top) {
    if (auto* dlg = wxDynamicCast(w, wxDialog); dlg && dlg->IsModal()) {
      dlg->EndModal(wxID_CANCEL);
    }
  }
  return Close(true);
}

// Габариты запоминаем только в оконном режиме: в развёрнутом и свёрнутом
// состоянии актуальные размеры окна не отражают оконный режим.
void AppFrame::track_window_state() {
  if (IsIconized()) return;
  window_maximized_ = IsMaximized();
  if (window_maximized_ || IsFullScreen()) return;
  normal_geometry_ = window_geometry(this);
}

void AppFrame::remember_primary_layout() {
  track_window_state();
  if (!normal_geometry_.empty()) config_.settings.window_geometry = normal_geometry_;
  config_.settings.window_state = window_maximized_ ? "zoomed" : "normal";
  if (hsplit_->IsSplit()) config_.settings.sash_pos = hsplit_->GetSashPosition();
  if (vsplit_->IsSplit()) config_.settings.vsash_pos = vsplit_->GetSashPosition();
  store_list_columns(servers_, config_.settings, "servers", server_column_ids());
  store_list_columns(commands_, config_.settings,
                     config_.settings.extended_command_columns ? "commands" : "commands_compact", command_column_ids());
  if (!workspace_server_id_.empty()) config_.settings.last_server_id = workspace_server_id_;
  if (const auto* command = selected_command()) workspace_command_id_ = command->id;
  if (!workspace_command_id_.empty()) config_.settings.last_command_id = workspace_command_id_;
}

bool AppFrame::persist() {
  if (auto* s = selected_server()) config_.settings.last_group_by_server[s->id] = current_group_id();
  if (auto* c = selected_command()) workspace_command_id_ = c->id;
  (owner_ ? owner_ : this)->remember_primary_layout();
  try {
    save_config(config_, vault_);
    config_save_error_.clear();
  } catch (const std::exception& exc) {
    config_save_error_ = exc.what();
  }
  const bool saved = config_save_error_.empty();
  config_save_notice_->Show(!saved);
  config_retry_btn_->Show(!saved);
  if (!saved) {
    config_save_notice_->SetForegroundColour(Theme::err());
    config_save_notice_->SetLabel(L"Изменения не сохранены: " + wxString::FromUTF8(config_save_error_));
    config_save_notice_->SetToolTip(wxString::FromUTF8(config_save_error_));
    config_retry_btn_->SetToolTip(wxString::FromUTF8(config_save_error_));
  }
  config_save_notice_->GetParent()->Layout();
  if (saved) {
    try {
      maybe_run_backup();
    } catch (const std::exception& exc) {
      log_error(exc.what());
    }
  }
  sync_peer_after_save();
  return saved;
}

std::string AppFrame::quick_history_key() {
  auto* s = selected_server();
  if (!s) return {};
  if (!config_.settings.quick_history_per_group) return s->id;
  return s->id + '\x1f' + current_group_id();
}

void AppFrame::sync_quick_draft() {
  const auto* server = selected_server();
  const auto id = server ? server->id : std::string{};
  if (!quick_) return;
  quick_->Enable(!id.empty());
  if (id == quick_server_id_) return;
  if (!quick_server_id_.empty()) {
    const auto value = quick_hist_pos_ >= 0 ? quick_draft_ : std::string(quick_->GetValue().utf8_string());
    if (value.empty()) quick_drafts_.erase(quick_server_id_);
    else quick_drafts_[quick_server_id_] = value;
  }
  quick_server_id_ = id;
  reset_quick_history_nav();
  const auto draft = quick_drafts_.find(id);
  quick_->ChangeValue(draft == quick_drafts_.end() ? wxString{} : wxString::FromUTF8(draft->second));
  quick_->SetInsertionPointEnd();
}

void AppFrame::reset_quick_history_nav() {
  quick_hist_pos_ = -1;
  quick_draft_.clear();
}

void AppFrame::push_quick_history(const std::string& cmd) {
  const auto key = quick_history_key();
  if (key.empty() || cmd.empty()) return;
  auto& hist = config_.settings.quick_history[key];
  if (!hist.empty() && hist.back() == cmd) {
    reset_quick_history_nav();
    return;
  }
  hist.push_back(cmd);
  constexpr std::size_t kMaxQuickHistory = 50;
  if (hist.size() > kMaxQuickHistory) {
    hist.erase(hist.begin(), hist.begin() + static_cast<std::ptrdiff_t>(hist.size() - kMaxQuickHistory));
  }
  reset_quick_history_nav();
  persist();
}

bool AppFrame::navigate_quick_history(int delta) {
  if (!quick_ || delta == 0) return false;
  const auto key = quick_history_key();
  if (key.empty()) return false;
  auto it = config_.settings.quick_history.find(key);
  if (it == config_.settings.quick_history.end() || it->second.empty()) return false;
  const auto& hist = it->second;
  const int n = static_cast<int>(hist.size());

  if (quick_hist_pos_ < 0) {
    if (delta > 0) return false;
    quick_draft_ = std::string(quick_->GetValue().utf8_string());
    quick_hist_pos_ = n - 1;
  } else {
    int next = quick_hist_pos_ + delta;
    if (next < 0) next = 0;
    if (next >= n) {
      quick_hist_pos_ = -1;
      quick_->ChangeValue(wxString::FromUTF8(quick_draft_));
      quick_->SetInsertionPointEnd();
      return true;
    }
    quick_hist_pos_ = next;
  }
  quick_->ChangeValue(wxString::FromUTF8(hist[static_cast<std::size_t>(quick_hist_pos_)]));
  quick_->SetInsertionPointEnd();
  return true;
}

void AppFrame::rebuild_extra_tools() {
  if (!extra_tools_sizer_ || !extra_tools_parent_) return;
  const int gap = extra_tools_parent_->FromDIP(8);
  for (auto* w : extra_tool_btns_) {
    extra_tools_sizer_->Detach(w);
    w->Destroy();
  }
  extra_tool_btns_.clear();
  for (const auto& prog : config_.settings.extra_programs) {
    auto* btn = make_button(extra_tools_parent_, wxString::FromUTF8(prog.name), BtnIcon::App);
    extra_tools_sizer_->Add(btn, 0, wxRIGHT | wxBOTTOM, gap);
    extra_tool_btns_.push_back(btn);
    btn->Enable(!busy_);
    const std::string id = prog.id;
    btn->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) {
      auto* s = selected_server();
      if (!s) return;
      ExtraProgram* prog = nullptr;
      for (auto& p : config_.settings.extra_programs) {
        if (p.id == id) {
          prog = &p;
          break;
        }
      }
      if (!prog) return;
      try {
        open_extra_program(*prog, *s);
        status_->SetLabel(wxString::FromUTF8(prog->name + " открыт → " + s->name));
      } catch (const ExternalProgramNotFoundError&) {
        wxFileDialog dlg(this, wxString::FromUTF8(prog->name), L"", L"", L"EXE|*.exe|Все|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
          prog->path = std::string(dlg.GetPath().utf8_string());
          persist();
          try {
            open_extra_program(*prog, *s);
          } catch (const std::exception& exc) {
            wxMessageBox(wxString::FromUTF8(exc.what()), wxString::FromUTF8(prog->name), wxOK | wxICON_ERROR, this);
          }
        }
      } catch (const std::exception& exc) {
        wxMessageBox(wxString::FromUTF8(exc.what()), wxString::FromUTF8(prog->name), wxOK | wxICON_ERROR, this);
      }
    });
  }
  extra_tools_parent_->Layout();
  if (auto* parent = extra_tools_parent_->GetParent()) parent->Layout();
}

void AppFrame::maybe_run_backup() {
  try {
    auto result = maybe_backup_config(config_.settings);
    if (result.made) {
      save_config(config_, vault_);
    }
  } catch (...) {
  }
}

void AppFrame::refresh_servers(const std::string& keep_id, bool filter_changed) {
  std::string keep = keep_id.empty() ? workspace_server_id_ : keep_id;
  if (keep.empty() && !owner_ && !filter_changed && !server_selection_required_) keep = config_.settings.last_server_id;
  servers_->DeleteAllItems();
  visible_server_ids_.clear();
  const auto q = wxString::FromUTF8(server_filter_).Lower();
  const auto ids = server_column_ids();
  const int health_col = static_cast<int>(std::find(ids.begin(), ids.end(), "health") - ids.begin());
  const auto thresholds = health_thresholds_of(config_.settings);
  long sel = -1;
  long row = 0;
  bool any_active = false;
  bool any_archived = false;
  std::vector<std::size_t> order;
  order.reserve(config_.servers.size());
  for (std::size_t i = 0; i < config_.servers.size(); ++i) order.push_back(i);
  if (config_.settings.sort_servers_by_usage && !show_archived_servers_) {
    const auto usage = [this](std::size_t index) {
      auto it = server_usage_.find(config_.servers[index].id);
      return it == server_usage_.end() ? 0 : it->second;
    };
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return usage(a) > usage(b); });
  }
  for (const auto i : order) {
    const auto& s = config_.servers[i];
    if (s.archived) any_archived = true;
    else any_active = true;
    if (s.archived != show_archived_servers_) continue;
    if (!q.empty()) {
      const auto hay = wxString::FromUTF8(s.name + " " + s.username + " " + s.host + " " + s.provider +
                                        " " + s.notes + " " + server_environment_label(s.environment) + " " +
                                        s.created_at).Lower();
      if (!hay.Contains(q)) continue;
    }
    visible_server_ids_.push_back(s.id);
    servers_->InsertItem(row, L"");
    fill_row(servers_, row, ids,
             {{"name", wxString::FromUTF8(s.name)},
              {"host", wxString::FromUTF8(s.username + "@" + s.host + ":" + std::to_string(s.port))},
              {"provider", wxString::FromUTF8(s.provider.empty() ? "—" : s.provider)},
              {"environment", wxString::FromUTF8(server_environment_label(s.environment))},
              {"health", L""}});
    update_server_health_cell(row, health_col, s, thresholds);
    style_list_row(servers_, row, s.archived ? Theme::muted() : Theme::text());
    if (s.id == keep) sel = row;
    ++row;
  }
  if ((filter_changed || !q.empty()) && sel < 0) server_selection_required_ = true;
  if (sel < 0 && !server_selection_required_ && servers_->GetItemCount() > 0) sel = 0;
  if (sel >= 0) server_selection_required_ = false;
  if (config_.servers.empty()) {
    servers_->set_empty_hint(L"Пока нет VPS.\nНажмите «Добавить».");
  } else if (servers_->GetItemCount() == 0) {
    if (!q.empty()) {
      servers_->set_empty_hint(L"Ничего не найдено.");
    } else if (show_archived_servers_) {
      servers_->set_empty_hint(L"Архив пуст.");
    } else if (any_archived && !any_active) {
      servers_->set_empty_hint(L"Все VPS в архиве.\nОтметьте «Архив».");
    } else {
      servers_->set_empty_hint(L"Ничего не найдено.");
    }
  } else {
    servers_->set_empty_hint(L"");
  }
  if (sel >= 0) servers_->SetItemState(sel, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  const auto* server = selected_server();
  workspace_server_id_ = server ? server->id : std::string{};
  update_workspace_picker();
  sync_quick_draft();
  rebuild_group_tabs();
  refresh_commands();
  apply_server_appearance();
  sync_mode_panels_to_server();
  update_health_button();
  activate_shell_for_selected();
}

void AppFrame::restore_columns() {
  setup_server_columns();
  setup_command_columns();
  refresh_servers(workspace_server_id_);
}

void AppFrame::maybe_notify_run_finished(const std::string& title, const std::string& detail,
                                         const std::string& status) {
  if (!config_.settings.notify_when_unfocused) return;
  if (app_is_foreground()) return;
  show_completion_toast(this, title, detail, status);
}

void AppFrame::refresh_result_colours() {
  if (commands_) {
    for (long row = 0; row < commands_->GetItemCount(); ++row) {
      if (row >= static_cast<long>(visible_command_ids_.size())) break;
      const auto& id = visible_command_ids_[static_cast<std::size_t>(row)];
      wxColour colour = Theme::text();
      auto it = command_stats_.find(id);
      if (it != command_stats_.end()) {
        colour = Theme::run_status_aged(it->second.latest.status, journal_age_sec(it->second.latest),
                                        config_.settings.result_fade_sec, config_.settings.result_fade_pct);
      }
      commands_->set_row_text(row, colour);
    }
  }
  if (bundles_) {
    auto* s = selected_server();
    if (!s) return;
    auto list = config_.bundles_for(s->id);
    for (long row = 0; row < bundles_->GetItemCount() && row < static_cast<long>(list.size()); ++row) {
      wxColour colour = Theme::text();
      auto it = bundle_stats_.find(list[static_cast<std::size_t>(row)].id);
      if (it != bundle_stats_.end()) {
        colour = Theme::run_status_aged(it->second.latest.status, journal_age_sec(it->second.latest),
                                        config_.settings.result_fade_sec, config_.settings.result_fade_pct);
      }
      bundles_->set_row_text(row, colour);
    }
  }
}

void AppFrame::apply_ui_theme() {
  set_theme(config_.settings.theme);
  set_mono_point_size(config_.settings.terminal_font_pt);
  set_surface_accent(wxNullColour);
  apply_theme(owner_ ? static_cast<wxWindow*>(workspace_panel_) : this);
  style_list(servers_);
  style_list(commands_);
  if (bundles_) style_list(bundles_);
  if (journal_window_) apply_theme(journal_window_);
  if (health_panel_) apply_theme(health_panel_);
  if (backup_panel_) apply_theme(backup_panel_);
  if (help_window_) apply_theme(help_window_);
  for (auto& [id, win] : bundle_steps_windows_) {
    if (win) win->apply_server_look();
  }
  for (auto& [id, win] : files_windows_) {
    if (win) apply_theme(win);
  }
  for (auto& [id, slot] : shells_) {
    if (slot.terminal) {
      apply_theme(slot.terminal);
      slot.terminal->sync_font();
    }
  }
  setup_server_columns();
  setup_command_columns();
  refresh_servers(workspace_server_id_);
  if (second_workspace_) second_workspace_->apply_ui_theme();
}

std::string AppFrame::current_group_id() const {
  if (!groups_nb_) return {};
  int sel = groups_nb_->GetSelection();
  if (sel < 0 || sel >= static_cast<int>(group_tab_ids_.size())) return {};
  return group_tab_ids_[static_cast<std::size_t>(sel)];
}

void AppFrame::attach_commands_page(int index) {
  if (!groups_nb_ || !commands_ || index < 0 || index >= static_cast<int>(groups_nb_->GetPageCount())) return;
  auto* page = groups_nb_->GetPage(static_cast<std::size_t>(index));
  if (!page) return;
  commands_->Reparent(page);
  style_list(commands_);
  if (!page->GetSizer()) {
    page->SetSizer(new wxBoxSizer(wxVERTICAL));
  }
  page->GetSizer()->Clear(false);
  page->GetSizer()->Add(commands_, 1, wxEXPAND);
  page->Layout();
  groups_nb_->Layout();
}

void AppFrame::rebuild_group_tabs() {
  if (!groups_nb_ || !commands_) return;
  updating_groups_ = true;
  std::string keep;
  if (auto* s = selected_server()) {
    auto it = config_.settings.last_group_by_server.find(s->id);
    if (it != config_.settings.last_group_by_server.end()) keep = it->second;
  }
  commands_->Reparent(groups_nb_);
  while (groups_nb_->GetPageCount() > 0) {
    groups_nb_->DeletePage(0);
  }
  group_tab_ids_.clear();
  auto add_page = [&](const wxString& title, const std::string& id) {
    auto* page = new wxPanel(groups_nb_);
    page->SetName(L"card-page");
    page->SetBackgroundColour(Theme::elevated());
    page->SetForegroundColour(Theme::text());
    page->SetSizer(new wxBoxSizer(wxVERTICAL));
    groups_nb_->AddPage(page, title);
    group_tab_ids_.push_back(id);
  };
  add_page(L"Общее", "");
  if (auto* s = selected_server()) {
    for (const auto& f : config_.groups_for(s->id)) {
      add_page(wxString::FromUTF8(f.name), f.id);
    }
  }
  int sel = 0;
  for (std::size_t i = 0; i < group_tab_ids_.size(); ++i) {
    if (group_tab_ids_[i] == keep) sel = static_cast<int>(i);
  }
  attach_commands_page(sel);
  groups_nb_->SetSelection(sel);
  updating_groups_ = false;
}

void AppFrame::refresh_commands() {
  const auto* previous = selected_command();
  const auto keep = previous ? previous->id : workspace_command_id_;
  commands_->DeleteAllItems();
  visible_command_ids_.clear();
  auto* s = selected_server();
  const std::string group = current_group_id();
  run_btn_->Enable(s != nullptr);
  quick_run_btn_->Enable(s != nullptr);
  bundle_run_btn_->Enable(s != nullptr);
  if (!command_sort_by_.empty() &&
      (!s || s->id != command_sort_server_id_ || group != command_sort_group_id_)) {
    command_sort_by_.clear();
    command_sort_asc_ = true;
    command_sort_server_id_.clear();
    command_sort_group_id_.clear();
    if (status_) status_->SetLabel(L"Показан сохранённый порядок");
  }
  if (!s) {
    update_command_details();
    commands_->set_empty_hint(L"Сначала выберите VPS слева.");
    apply_command_sort_visual();
    update_server_heading();
    update_cwd_label();
    refresh_bundles();
    return;
  }
  const auto query = command_search_->GetValue().Strip(wxString::both).Lower();
  const bool searching = !query.empty();
  auto cmds = searching && search_all_groups_->GetValue() ? config_.commands_for(s->id) :
                                                           config_.commands_for(s->id, group);
  if (searching) {
    std::erase_if(cmds, [&query](const Command& c) {
      return !wxString::FromUTF8(c.name + "\n" + c.command).Lower().Contains(query);
    });
  }
  add_command_btn_->SetLabel(cmds.empty() ? L"Добавить команду" : L"Добавить");
  presets_btn_->SetLabel(cmds.empty() ? L"Выбрать пресет…" : L"Пресеты…");
  if (cmds.empty()) {
    commands_->set_empty_hint(searching ? L"Команды не найдены." : L"В этой группе ещё нет команд.");
  } else {
    commands_->set_empty_hint(L"");
  }
  if (!command_sort_by_.empty()) apply_command_view_sort(cmds);
  long sel = -1;
  for (std::size_t i = 0; i < cmds.size(); ++i) {
    const auto& c = cmds[i];
    auto preview = c.command;
    if (preview.size() > 90) preview = preview.substr(0, 87) + "…";
    auto comment = c.comment;
    if (comment.size() > 60) comment = comment.substr(0, 57) + "…";
    long row = commands_->InsertItem(static_cast<long>(i), L"");
    wxString last = L"—";
    wxString avg = L"—";
    wxString result;
    wxColour colour = Theme::text();
    auto it = command_stats_.find(c.id);
    if (it != command_stats_.end()) {
      last = wxString::FromUTF8(it->second.latest.last_run_label());
      result = wxString::FromUTF8(status_label(it->second.latest.status));
      colour = Theme::run_status_aged(it->second.latest.status, journal_age_sec(it->second.latest),
                                      config_.settings.result_fade_sec, config_.settings.result_fade_pct);
      if (it->second.run_count > 0) {
        avg = wxString::FromUTF8(format_duration(it->second.average_sec));
      }
    }
    fill_row(commands_, row, command_column_ids(),
             {{"result", result},
              {"name", wxString::FromUTF8(c.name)},
              {"comment", wxString::FromUTF8(comment)},
              {"folder", wxString::FromUTF8(command_display_folder(config_, c))},
              {"command", wxString::FromUTF8(preview)},
              {"last", last},
              {"avg", avg}});
    style_list_row(commands_, row, colour);
    visible_command_ids_.push_back(c.id);
    if (c.id == keep) sel = row;
  }
  apply_command_sort_visual();
  if (sel >= 0) {
    commands_->SetItemState(sel, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                            wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
  update_command_details();
  update_server_heading();
  update_cwd_label();
  refresh_bundles();
}

void AppFrame::update_server_heading() {
  if (!server_heading_) return;
  auto* s = selected_server();
  if (!s) {
    server_heading_->SetLabel(L"Нет VPS");
    if (server_meta_) {
      server_meta_->SetLabel(L"");
      server_meta_->UnsetToolTip();
    }
    server_heading_->UnsetToolTip();
  } else {
    server_heading_->SetLabel(wxString::FromUTF8(s->name.empty() ? s->host : s->name));
    if (server_meta_) {
      const auto meta = wxString::FromUTF8(server_environment_label(s->environment)) + L"  ·  " + server_address(*s);
      server_meta_->SetLabel(meta);
      if (!s->notes.empty()) {
        server_meta_->SetToolTip(meta + L"\n" + wxString::FromUTF8(s->notes));
      } else {
        server_meta_->SetToolTip(meta);
      }
    }
    if (!s->notes.empty()) {
      server_heading_->SetToolTip(wxString::FromUTF8(s->notes));
    } else {
      server_heading_->UnsetToolTip();
    }
  }
  apply_server_appearance();
  workspace_->Layout();
}

void AppFrame::apply_server_appearance() {
  auto* s = selected_server();
  wxColour accent;
  const bool has_colour = s && server_ui_colour(s->ui_colour_dark, s->ui_colour_light, accent);
  apply_theme(owner_ ? static_cast<wxWindow*>(workspace_panel_) : this);
  style_list(servers_);
  style_list(commands_);
  if (bundles_) style_list(bundles_);
  if (server_heading_) {
    const wxColour base = Theme::elevated();
    const wxColour background = has_colour
        ? Theme::blend(base, accent, theme_is_dark() ? 0.16f : 0.10f)
        : base;
    server_header_->SetBackgroundColour(background);
    server_heading_->SetBackgroundColour(background);
    server_meta_->SetBackgroundColour(background);
    server_meta_->SetForegroundColour(Theme::text());
  }
  const wxFont list_font =
      s ? server_list_font(s->ui_font, s->ui_font_pt) : Theme::ui();
  if (commands_) {
    commands_->SetFont(list_font);
    style_list(commands_);
  }
  if (bundles_) {
    bundles_->SetFont(list_font);
    style_list(bundles_);
  }
  if (quick_) {
    style_text(quick_);
    quick_->SetFont(list_font);
  }
  if (output_) style_text(output_, true);
  if (terminal_) apply_theme(terminal_);
  for (auto& [id, win] : bundle_steps_windows_) {
    if (win) win->apply_server_look();
  }
  Refresh();
}

std::vector<std::string> AppFrame::command_column_ids() const {
  if (!config_.settings.extended_command_columns) {
    std::vector<std::string> available{"name", "result", "last"};
    auto saved = config_.settings.column_order.find("commands_compact");
    return saved == config_.settings.column_order.end() ? available : prefer_order(available, saved->second);
  }
  std::vector<std::string> available{"result", "name", "command", "comment", "last", "avg"};
  if (config_.settings.show_command_folder_column) {
    available = {"result", "folder", "name", "command", "comment", "last", "avg"};
  }
  auto it = config_.settings.column_order.find("commands");
  if (it == config_.settings.column_order.end()) return available;
  const auto& saved = it->second;
  static const std::vector<std::string> old_default_with_folder{"name", "comment", "folder", "command", "last"};
  static const std::vector<std::string> old_default_no_folder{"name", "comment", "command", "last"};
  if (saved == old_default_with_folder || saved == old_default_no_folder) return available;
  auto order = prefer_order(available, saved);
  if (std::find(saved.begin(), saved.end(), "result") == saved.end()) {
    order.erase(std::remove(order.begin(), order.end(), "result"), order.end());
    order.insert(order.begin(), "result");
  }
  return order;
}

std::vector<std::string> AppFrame::server_column_ids() const {
  std::vector<std::string> available{"name", "health", "environment", "host", "provider"};
  auto it = config_.settings.column_order.find("servers");
  if (it == config_.settings.column_order.end()) return available;
  return prefer_order(available, it->second);
}

void AppFrame::setup_server_columns() {
  if (!servers_) return;
  servers_->DeleteAllItems();
  while (servers_->GetColumnCount() > 0) {
    servers_->DeleteColumn(0);
  }
  const auto ids = server_column_ids();
  const int status_width = FromDIP(142);
  for (const auto& id : ids) {
    if (id == "host") {
      servers_->AppendColumn(L"Адрес", wxLIST_FORMAT_LEFT, FromDIP(180));
    } else if (id == "health") {
      servers_->AppendColumn(L"Состояние", wxLIST_FORMAT_LEFT, status_width);
    } else if (id == "environment") {
      servers_->AppendColumn(L"Окружение", wxLIST_FORMAT_LEFT, FromDIP(105));
    } else if (id == "provider") {
      servers_->AppendColumn(L"Провайдер", wxLIST_FORMAT_LEFT, FromDIP(110));
    } else {
      servers_->AppendColumn(L"Имя", wxLIST_FORMAT_LEFT, FromDIP(130));
    }
  }
  auto it = config_.settings.column_widths.find("servers");
  if (it != config_.settings.column_widths.end()) {
    apply_list_columns(servers_, it->second, ids);
    const auto legacy = it->second.find("health");
    const auto column = std::find(ids.begin(), ids.end(), "health");
    if (legacy != it->second.end() && (legacy->second == 78 || legacy->second == FromDIP(78)) && column != ids.end()) {
      servers_->SetColumnWidth(static_cast<int>(column - ids.begin()), status_width);
    }
  }
}

void AppFrame::update_server_health_cell(long row, int column, const Server& server,
                                        const HealthThresholds& thresholds) {
  if (column < 0 || column >= servers_->GetColumnCount()) return;
  if (server.archived || !server.health_enabled) {
    servers_->SetItem(row, column, server.archived ? L"Архив" : L"Выключено");
    servers_->SetItemBadges(row, column, {});
    return;
  }

  auto snap = health_ ? health_->snapshot(server.id) : HealthSnapshot{};
  apply_health_thresholds(snap, thresholds, server.health_ignore);
  auto level = snap.checking ? HealthLevel::Checking : snap.level;
  wxString status;
  switch (level) {
    case HealthLevel::Ok: status = L"Доступен"; break;
    case HealthLevel::Warn: status = L"Предупреждение"; break;
    case HealthLevel::Crit: status = L"Критично"; break;
    case HealthLevel::Offline: status = L"Нет связи"; break;
    case HealthLevel::Unsupported: status = L"Нет метрик"; break;
    case HealthLevel::Checking: status = L"Проверяется"; break;
    default: status = L"Нет данных"; break;
  }
  if (level != HealthLevel::Offline && level != HealthLevel::Checking &&
      health_data_stale(snap, config_.settings.health_interval_sec)) {
    level = HealthLevel::Unknown;
    status = L"Устарело";
  }
  wxString tooltip = status;
  if (!snap.error.empty()) tooltip += L"\n" + wxString::FromUTF8(snap.error);
  for (const auto& badge : health_list_badges(snap, thresholds, true)) {
    if (!badge.tip.empty()) tooltip += L"\n" + wxString::FromUTF8(badge.tip);
  }
  servers_->SetItem(row, column, status);
  servers_->SetItemBadges(row, column, {{health_badge_colour(level), tooltip}});
}

void AppFrame::refresh_server_health() {
  if (!servers_ || !health_) return;
  const auto ids = server_column_ids();
  const int column = static_cast<int>(std::find(ids.begin(), ids.end(), "health") - ids.begin());
  const auto thresholds = health_thresholds_of(config_.settings);
  for (long row = 0; row < servers_->GetItemCount(); ++row) {
    if (static_cast<std::size_t>(row) >= visible_server_ids_.size()) break;
    if (const auto* server = config_.server_by_id(visible_server_ids_[static_cast<std::size_t>(row)])) {
      update_server_health_cell(row, column, *server, thresholds);
    }
  }
}

void AppFrame::setup_command_columns() {
  if (!commands_) return;
  commands_->DeleteAllItems();
  while (commands_->GetColumnCount() > 0) {
    commands_->DeleteColumn(0);
  }
  const auto ids = command_column_ids();
  for (const auto& id : ids) {
    if (id == "result") {
      commands_->AppendColumn(L"Итог", wxLIST_FORMAT_LEFT, FromDIP(88));
    } else if (id == "comment") {
      commands_->AppendColumn(L"Комментарий", wxLIST_FORMAT_LEFT, FromDIP(180));
    } else if (id == "folder") {
      commands_->AppendColumn(L"Каталог", wxLIST_FORMAT_LEFT, FromDIP(180));
    } else if (id == "command") {
      commands_->AppendColumn(L"Команда", wxLIST_FORMAT_LEFT, FromDIP(320));
    } else if (id == "last") {
      commands_->AppendColumn(L"Последний раз", wxLIST_FORMAT_LEFT, FromDIP(140));
    } else if (id == "avg") {
      commands_->AppendColumn(L"Ср. время", wxLIST_FORMAT_LEFT, FromDIP(100));
    } else {
      commands_->AppendColumn(L"Название", wxLIST_FORMAT_LEFT, FromDIP(160), true);
    }
  }
  auto it = config_.settings.column_widths.find(config_.settings.extended_command_columns ? "commands" : "commands_compact");
  if (it != config_.settings.column_widths.end()) {
    apply_list_columns(commands_, it->second, ids);
  }
  apply_command_sort_visual();
}

void AppFrame::sort_visible_commands(const std::string& by, bool toggle) {
  auto* s = selected_server();
  if (!s) return;
  if (by != "name" && by != "command" && by != "comment" && by != "folder" && by != "avg" &&
      by != "last" && by != "result") {
    return;
  }
  const bool same = toggle && command_sort_by_ == by && command_sort_server_id_ == s->id &&
                    command_sort_group_id_ == current_group_id();
  if (same) {
    if (command_sort_asc_) {
      command_sort_asc_ = false;
    } else {
      clear_command_sort();
      refresh_commands();
      if (status_) status_->SetLabel(L"Показан сохранённый порядок");
      return;
    }
  } else {
    command_sort_by_ = by;
    command_sort_asc_ = true;
  }
  command_sort_server_id_ = s->id;
  command_sort_group_id_ = current_group_id();
  refresh_commands();
  if (status_) status_->SetLabel(L"Список отсортирован — сохранённый порядок не изменился");
}

void AppFrame::apply_command_view_sort(std::vector<Command>& group) {
  const std::string by = command_sort_by_;
  const bool asc = command_sort_asc_;
  auto avg_of = [this](const std::string& id) -> double {
    auto it = command_stats_.find(id);
    if (it == command_stats_.end() || it->second.run_count <= 0) return -1;
    return it->second.average_sec;
  };
  auto last_of = [this](const std::string& id) -> std::string {
    auto it = command_stats_.find(id);
    if (it == command_stats_.end()) return {};
    return it->second.latest.started_at;
  };
  auto result_of = [this](const std::string& id) -> std::string {
    auto it = command_stats_.find(id);
    if (it == command_stats_.end()) return {};
    return status_label(it->second.latest.status);
  };
  auto text_key = [this, &by](const Command& c) -> std::string {
    if (by == "command") return to_lower(trim(c.command));
    if (by == "comment") return to_lower(trim(c.comment));
    if (by == "folder") {
      if (c.cd_before_run) return to_lower(command_run_working_dir(config_, c));
      return {};
    }
    return to_lower(trim(c.name));
  };
  std::sort(group.begin(), group.end(), [&](const Command& a, const Command& b) {
    if (by == "avg" || by == "last" || by == "result") {
      if (by == "avg") {
        const double da = avg_of(a.id);
        const double db = avg_of(b.id);
        const bool a_missing = da < 0;
        const bool b_missing = db < 0;
        if (a_missing != b_missing) return !a_missing;
        if (da != db) return asc ? da < db : da > db;
      } else if (by == "result") {
        const auto ra = result_of(a.id);
        const auto rb = result_of(b.id);
        const bool a_missing = ra.empty();
        const bool b_missing = rb.empty();
        if (a_missing != b_missing) return !a_missing;
        if (ra != rb) return asc ? ra < rb : ra > rb;
      } else {
        const auto sa = last_of(a.id);
        const auto sb = last_of(b.id);
        const bool a_missing = sa.empty();
        const bool b_missing = sb.empty();
        if (a_missing != b_missing) return !a_missing;
        if (sa != sb) return asc ? sa < sb : sa > sb;
      }
      auto na = to_lower(trim(a.name));
      auto nb = to_lower(trim(b.name));
      if (na != nb) return na < nb;
      return a.id < b.id;
    }
    auto ka = text_key(a);
    auto kb = text_key(b);
    if (ka != kb) return asc ? ka < kb : ka > kb;
    auto na = to_lower(trim(a.name));
    auto nb = to_lower(trim(b.name));
    if (na != nb) return na < nb;
    auto ca = to_lower(trim(a.command));
    auto cb = to_lower(trim(b.command));
    if (ca != cb) return ca < cb;
    return a.id < b.id;
  });
}

void AppFrame::apply_command_sort_visual() {
  if (!commands_) return;
  if (command_sort_by_.empty()) {
    commands_->set_sort_column(-1, true);
    return;
  }
  const auto ids = command_column_ids();
  for (int i = 0; i < static_cast<int>(ids.size()); ++i) {
    if (ids[static_cast<std::size_t>(i)] == command_sort_by_) {
      commands_->set_sort_column(i, command_sort_asc_);
      return;
    }
  }
  commands_->set_sort_column(-1, true);
}

void AppFrame::clear_command_sort() {
  command_sort_by_.clear();
  command_sort_asc_ = true;
  command_sort_server_id_.clear();
  command_sort_group_id_.clear();
  apply_command_sort_visual();
}

Server* AppFrame::selected_server() {
  const long row = servers_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (row < 0 || static_cast<std::size_t>(row) >= visible_server_ids_.size()) return nullptr;
  return config_.server_by_id(visible_server_ids_[static_cast<std::size_t>(row)]);
}

std::vector<Command*> AppFrame::selected_commands() {
  std::vector<Command*> out;
  if (!commands_) return out;
  long i = -1;
  while ((i = commands_->GetNextItem(i, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) != wxNOT_FOUND) {
    if (i < 0 || static_cast<std::size_t>(i) >= visible_command_ids_.size()) continue;
    if (auto* c = config_.command_by_id(visible_command_ids_[static_cast<std::size_t>(i)])) {
      out.push_back(c);
    }
  }
  return out;
}

Command* AppFrame::selected_command() {
  auto sel = selected_commands();
  return sel.empty() ? nullptr : sel.front();
}

Bundle* AppFrame::selected_bundle() {
  if (!bundles_) return nullptr;
  auto* s = selected_server();
  if (!s) return nullptr;
  long row = bundles_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (row < 0) return nullptr;
  auto list = config_.bundles_for(s->id);
  if (row >= static_cast<long>(list.size())) return nullptr;
  return config_.bundle_by_id(list[static_cast<std::size_t>(row)].id);
}

void AppFrame::refresh_bundles() {
  if (!bundles_) return;
  std::string keep;
  if (auto* cur = selected_bundle()) keep = cur->id;
  bundles_->DeleteAllItems();
  auto* s = selected_server();
  if (!s) return;
  auto list = config_.bundles_for(s->id);
  long sel = -1;
  for (std::size_t i = 0; i < list.size(); ++i) {
    const auto& b = list[i];
    int n = 0;
    for (const auto& cid : b.command_ids) {
      if (config_.command_by_id(cid)) ++n;
    }
    wxString last = L"—";
    wxColour colour = Theme::text();
    auto it = bundle_stats_.find(b.id);
    if (it != bundle_stats_.end()) {
      last = wxString::FromUTF8(it->second.latest.last_run_label());
      colour = Theme::run_status_aged(it->second.latest.status, journal_age_sec(it->second.latest),
                                      config_.settings.result_fade_sec, config_.settings.result_fade_pct);
    }
    long row = bundles_->InsertItem(static_cast<long>(i), wxString::FromUTF8(b.name));
    bundles_->SetItem(row, 1, wxString::FromUTF8(std::to_string(n)));
    bundles_->SetItem(row, 2, wxString::FromUTF8(std::to_string(b.interval_sec) + " с"));
    bundles_->SetItem(row, 3, last);
    style_list_row(bundles_, row, colour);
    if (b.id == keep) sel = row;
  }
  if (sel >= 0) {
    bundles_->SetItemState(sel, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                           wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
}

void AppFrame::refresh_output_context(bool shell) {
  auto* label = shell ? shell_context_ : output_context_;
  auto* details = shell ? shell_details_ : output_details_;
  if (!label || !details) return;
  const JournalEntry* entry = &output_entry_;
  if (shell) {
    auto it = shell_output_entries_.find(shell_active_id_);
    entry = it == shell_output_entries_.end() ? nullptr : &it->second;
    label->Show(entry != nullptr);
    details->Show(entry != nullptr);
  }
  if (!entry || entry->id.empty()) {
    label->SetLabel(L"Нет вывода команд");
    details->Disable();
  } else {
    auto caption = entry->server_name + " · " + entry->title + " · " + entry->started_display();
    if (!entry->finished_at.empty()) caption += "   |   " + run_result_detail(*entry);
    label->SetLabel(wxString::FromUTF8(caption));
    label->SetToolTip(wxString::FromUTF8(caption));
    details->Enable(!entry->finished_at.empty());
  }
  label->GetParent()->Layout();
}

void AppFrame::append_output(const std::string& text, const wxColour* colour) {
  if (!vsplit_->IsSplit() && !console_unread_ && !text.empty()) {
    console_unread_ = true;
    update_console_button();
  }
  if (shell_takes_automation()) {
    const std::string id = busy_server_id_;
    TerminalView* term = nullptr;
    auto it = shells_.find(id);
    if (it != shells_.end()) term = it->second.terminal;
    if (bottom_nb_ && bottom_nb_->GetSelection() != 1) bottom_nb_->SetSelection(1);
    if (id == shell_active_id_ && vsplit_->IsSplit()) {
      CallAfter([this] { focus_workspace_terminal(); });
    }
    if (!term) return;
    if (!active_output_entry_.id.empty() && active_output_entry_.server_id == id &&
        shell_output_entries_[id].id != active_output_entry_.id) {
      shell_output_entries_[id] = active_output_entry_;
      if (id == shell_active_id_) refresh_output_context(true);
    }
    std::string chunk = text;
    if (colour) {
      std::string open;
      if (*colour == Theme::ok())
        open = "\x1b[32m";
      else if (*colour == Theme::err())
        open = "\x1b[31m";
      else if (*colour == Theme::meta() || *colour == Theme::warn())
        open = "\x1b[36m";
      if (!open.empty()) chunk = open + text + "\x1b[0m";
    }
    term->feed(chunk);
    return;
  }
  if (!active_output_entry_.id.empty() && output_entry_.id != active_output_entry_.id) {
    output_entry_ = active_output_entry_;
    refresh_output_context(false);
  }
  output_->SetDefaultStyle(wxTextAttr(colour ? *colour : Theme::text()));
  static_cast<RunOutput*>(output_)->append_chunk(wxString::FromUTF8(text));
}

void AppFrame::focus_workspace_terminal() {
  auto* frame = owner_ ? owner_ : this;
  if (frame->focused_workspace() != this || !workspace_panel_->IsShownOnScreen()) return;
  if (auto* terminal = active_terminal(); terminal && terminal->IsShownOnScreen()) terminal->SetFocus();
}

TerminalView* AppFrame::active_terminal() {
  if (shell_active_id_.empty()) return terminal_;
  auto it = shells_.find(shell_active_id_);
  return it == shells_.end() ? terminal_ : it->second.terminal;
}

ShellSession* AppFrame::active_shell() {
  if (shell_active_id_.empty()) return nullptr;
  auto it = shells_.find(shell_active_id_);
  if (it == shells_.end()) return nullptr;
  return it->second.session.get();
}

void AppFrame::ensure_shell_slot(const std::string& server_id) {
  if (server_id.empty() || !shell_stack_ || !shell_stack_sz_) return;
  auto& slot = shells_[server_id];
  if (slot.terminal) return;
  slot.terminal = new TerminalView(shell_stack_);
  shell_stack_sz_->Add(slot.terminal, 1, wxEXPAND);
  slot.terminal->Hide();
  slot.terminal->set_write_callback([this, server_id](const std::string& data) {
    auto it = shells_.find(server_id);
    if (it == shells_.end() || !it->second.session || !it->second.session->running()) return;
    it->second.session->write(data);
  });
  slot.terminal->set_resize_callback([this, server_id](int cols, int rows) {
    auto it = shells_.find(server_id);
    if (it == shells_.end() || !it->second.session || !it->second.session->running()) return;
    it->second.session->resize(cols, rows);
  });
  slot.terminal->set_copy_callback([this](const std::string& t) {
    status_->SetLabel(wxString::Format(L"Скопировано в буфер (%d симв.)", (int)t.size()));
  });
}

void AppFrame::activate_shell_for_selected() {
  auto* s = selected_server();
  if (!s) {
    shell_active_id_.clear();
    terminal_ = nullptr;
    update_shell_ui();
    if (shell_status_) shell_status_->SetLabel(L"Выберите VPS и нажмите «Подключить»");
    return;
  }
  ensure_shell_slot(s->id);
  for (auto& [id, slot] : shells_) {
    if (slot.terminal) slot.terminal->Show(id == s->id);
  }
  shell_active_id_ = s->id;
  terminal_ = shells_[s->id].terminal;
  if (shell_stack_) shell_stack_->Layout();
  update_shell_ui();
  auto* sh = active_shell();
  if (sh && sh->running()) {
    if (shell_status_) {
      shell_status_->SetLabel(wxString::FromUTF8("Shell → " + s->name + " (" + s->host + ")"));
    }
  } else if (shell_status_) {
    shell_status_->SetLabel(wxString::FromUTF8("Shell для «" + s->name + "» не подключён"));
  }
}

void AppFrame::stop_all_shells() {
  for (auto& [id, slot] : shells_) {
    if (slot.session) {
      slot.session->stop();
      slot.session.reset();
    }
  }
  shell_active_id_.clear();
  terminal_ = nullptr;
}

bool AppFrame::shell_takes_automation(const std::string& server_id) const {
  if (!session_automation_to_shell_) return false;
  const std::string& id = !server_id.empty() ? server_id : busy_server_id_;
  if (id.empty()) return false;
  auto it = shells_.find(id);
  if (it == shells_.end() || !it->second.session || !it->second.session->running()) return false;
  return true;
}

void AppFrame::update_shell_ui() {
  refresh_output_context(true);
  auto* sh = active_shell();
  const bool on = sh && sh->running();
  if (shell_connect_btn_) shell_connect_btn_->Enable(!on && selected_server() != nullptr);
  if (shell_disconnect_btn_) shell_disconnect_btn_->Enable(on);
  if (shell_automation_cb_) {
    shell_automation_cb_->Enable(on);
    if (shell_automation_cb_->GetValue() != session_automation_to_shell_) {
      shell_automation_cb_->SetValue(session_automation_to_shell_);
    }
  }
}

void AppFrame::shell_connect() {
  auto* s = selected_server();
  if (!s) {
    wxMessageBox(L"Сначала выберите VPS.", L"Shell", wxOK | wxICON_INFORMATION, this);
    return;
  }
  ensure_shell_slot(s->id);
  activate_shell_for_selected();
  auto& slot = shells_[s->id];
  if (slot.session && slot.session->running()) {
    shell_disconnect();
  }
  if (!slot.terminal) return;
  slot.terminal->reset();
  if (shell_status_) shell_status_->SetLabel(wxString::FromUTF8("Подключение к " + s->name + "…"));
  update_shell_ui();
  if (bottom_nb_) bottom_nb_->SetSelection(1);

  if (config_.settings.automation_to_shell_when_connected) {
    session_automation_to_shell_ = true;
  }

  slot.session = std::make_unique<ShellSession>();
  auto alive = alive_;
  const std::string sid = s->id;
  Server srv = *s;
  const int cols = slot.terminal->cols();
  const int rows = slot.terminal->rows();
  slot.session->start(
      srv, cols, rows,
      [this, alive, sid](const std::string& chunk) {
        wxTheApp->CallAfter([this, alive, sid, chunk] {
          if (!alive->load()) return;
          auto it = shells_.find(sid);
          if (it == shells_.end() || !it->second.terminal) return;
          it->second.terminal->feed(chunk, true);
        });
      },
      [this, alive, sid](const std::string& reason) {
        wxTheApp->CallAfter([this, alive, sid, reason] {
          if (!alive->load()) return;
          auto it = shells_.find(sid);
          if (it != shells_.end()) it->second.session.reset();
          if (sid == shell_active_id_) {
            update_shell_ui();
            if (shell_status_) {
              shell_status_->SetLabel(wxString::FromUTF8(reason.empty() ? "Отключено" : reason));
            }
          }
          if (status_) status_->SetLabel(wxString::FromUTF8("Shell: " + reason));
        });
      });
  if (shell_status_) shell_status_->SetLabel(wxString::FromUTF8("Shell → " + s->name + " (" + s->host + ")"));
  status_->SetLabel(wxString::FromUTF8("Shell подключён → " + s->name));
  update_shell_ui();
  slot.terminal->SetFocus();
}

void AppFrame::shell_disconnect() {
  auto* s = selected_server();
  if (!s) return;
  auto it = shells_.find(s->id);
  if (it != shells_.end() && it->second.session) {
    it->second.session->stop();
    it->second.session.reset();
  }
  update_shell_ui();
  if (shell_status_) shell_status_->SetLabel(wxString::FromUTF8("Shell для «" + s->name + "» отключён"));
  if (status_) status_->SetLabel(L"Shell отключён");
}

void AppFrame::set_busy(bool busy) {
  busy_ = busy;
  update_queue_button();
  stop_btn_->Enable(busy);
  if (bundles_stop_btn_) bundles_stop_btn_->Enable(busy);
  for (wxWindow* w : busy_disable_) {
    if (w) w->Enable(!busy);
  }
  for (wxWindow* w : extra_tool_btns_) {
    if (w) w->Enable(!busy);
  }
  if (busy) {
    run_start_ = std::chrono::steady_clock::now();
    busy_gauge_->Show();
    busy_gauge_->Pulse();
    busy_timer_.Start(250);
    if (shell_takes_automation() && vsplit_->IsSplit()) {
      if (bottom_nb_ && bottom_nb_->GetSelection() != 1) bottom_nb_->SetSelection(1);
      CallAfter([this] { focus_workspace_terminal(); });
    }
  } else {
    const std::string settle_id = busy_server_id_;
    const bool settle = shell_takes_automation(settle_id);
    busy_server_id_.clear();
    busy_timer_.Stop();
    busy_gauge_->Hide();
    refresh_result_colours();
    if (auto* sizer = busy_gauge_->GetContainingSizer()) sizer->Layout();
    if (health_) health_->wake();
    if (settle) {
      busy_server_id_ = settle_id;
      settle_shell_after_run();
      busy_server_id_.clear();
    }
    if (vsplit_->IsSplit() && session_automation_to_shell_ && active_shell() && active_shell()->running() &&
        bottom_nb_ && bottom_nb_->GetSelection() == 1) {
      CallAfter([this] { focus_workspace_terminal(); });
    }
  }
}

void AppFrame::settle_shell_after_run() {
  const std::string id = busy_server_id_;
  auto it = shells_.find(id);
  if (it == shells_.end() || !it->second.session || !it->second.session->running() || !it->second.terminal ||
      it->second.terminal->alt_screen())
    return;
  auto* term = it->second.terminal;
  auto* sh = it->second.session.get();
  std::string echoed;
  if (config_.settings.shell_follow_command_cwd) {
    std::string cwd;
    auto cwd_it = remote_cwd_.find(id);
    if (cwd_it != remote_cwd_.end()) cwd = trim(cwd_it->second);
    if (cwd.empty() || cwd == "~") {
      echoed = "cd";
    } else if (cwd.size() >= 2 && cwd[0] == '~' && cwd[1] == '/') {
      echoed = "cd ~/" + shlex_quote(cwd.substr(2));
    } else {
      echoed = "cd " + shlex_quote(cwd);
    }
  }
  term->expect_prompt_after(echoed);
  sh->write("\x15" + echoed + "\n");
}

void AppFrame::init_run_controllers() {
  RunController::Host rh;
  rh.settings = &config_.settings;
  rh.remote_cwd = &remote_cwd_;
  rh.journal = journal_;
  rh.session = &session_;
  rh.alive = alive_;
  rh.worker_running = worker_running_;
  rh.output = output_;
  rh.busy = &busy_;
  rh.busy_server_id = &busy_server_id_;
  rh.busy_label = &busy_label_;
  rh.bundle_active = [this] { return bundle_run_ && bundle_run_->active(); };
  rh.append_output = [this](const std::string& text, const wxColour* colour) { append_output(text, colour); };
  rh.set_busy = [this](bool v) { set_busy(v); };
  rh.queue_changed = [this] { update_queue_button(); };
  rh.confirm_duplicate = [this](const std::string& label, std::size_t position) {
    const auto message = wxString::Format(L"Такой запуск уже ожидает под номером %zu.\n%s",
                                           position, wxString::FromUTF8(label));
    return ask_confirm(this, L"Повтор в очереди", message, L"Добавить ещё раз", false, BtnIcon::Plus);
  };
  rh.output_context = [this](const JournalEntry& entry, bool finished) {
    active_output_entry_ = entry;
    if (!finished) return;
    if (output_entry_.id == entry.id) {
      output_entry_ = entry;
      refresh_output_context(false);
    }
    auto it = shell_output_entries_.find(entry.server_id);
    if (it != shell_output_entries_.end() && it->second.id == entry.id) {
      it->second = entry;
      if (entry.server_id == shell_active_id_) refresh_output_context(true);
    }
  };
  rh.update_cwd_label = [this] { update_cwd_label(); };
  rh.set_status = [this](const std::string& text) {
    status_->SetLabel(wxString::FromUTF8(text));
  };
  rh.on_command_finished = [this](const std::string& title, const std::string& server_name,
                                  const std::string& status, const std::string& kind) {
    note_successful_run(status, kind);
    if (kind == "health" || kind == "backup") return;
    const std::string label = title.empty() ? "Команда" : title;
    maybe_notify_run_finished(label, status_label(status) + " · " + server_name, status);
  };
  rh.start_bundle = [this](const Server& server, const std::string& bundle_id, const std::string& bundle_name,
                           std::vector<Command> cmds, int interval_sec) {
    if (bundle_run_) bundle_run_->start(server, bundle_id, bundle_name, std::move(cmds), interval_sec);
  };
  runs_ = std::make_unique<RunController>(std::move(rh));

  BundleController::Host bh;
  bh.settings = &config_.settings;
  bh.output = output_;
  bh.busy = &busy_;
  bh.busy_label = &busy_label_;
  bh.runs = runs_.get();
  bh.append_output = [this](const std::string& text, const wxColour* colour) { append_output(text, colour); };
  bh.set_busy = [this](bool v) { set_busy(v); };
  bh.set_status = [this](const std::string& text) { status_->SetLabel(wxString::FromUTF8(text)); };
  bh.run_step = [this](const Server& srv, const Command& cmd, std::function<void(int, std::string)> on_done) {
    run_command(srv, cmd.command, cmd.timeout_sec, cmd.login_shell, cmd.name, cmd.id, "command", std::move(on_done),
                command_run_working_dir(config_, cmd), cmd.cd_before_run, effective_remote_shell(srv, cmd));
  };
  bh.on_finished = [this](const std::string& bundle_id, const std::string& name, const std::string& reason) {
    auto it = bundle_steps_windows_.find(bundle_id);
    if (it != bundle_steps_windows_.end() && it->second) {
      it->second->notify_bundle_finished(bundle_id, name, reason);
    }
    std::string status = "ok";
    if (reason == "ошибка") status = "failed";
    else if (reason == "прервано") status = "cancelled";
    else if (reason != "готово") status = "error";
    const std::string label = name.empty() ? "Связка" : ("Связка «" + name + "»");
    maybe_notify_run_finished(label, reason, status);
  };
  bh.on_begin = [this](const std::string& id, const std::string& server_id, const std::vector<Command>& commands) {
    auto& attempt = bundle_attempts_[id];
    attempt = {server_id, commands, std::vector<std::string>(commands.size()), {}, -1};
    if (auto win = bundle_steps_windows_.find(id); win != bundle_steps_windows_.end()) {
      win->second->show_attempt(&attempt, [this, id] { retry_bundle_step(id); });
    }
  };
  bh.on_step = [this](const std::string& id, int step, const std::string& result) {
    auto& attempt = bundle_attempts_.at(id);
    attempt.results[static_cast<std::size_t>(step)] = result;
    if (result != "ok" && result != "running" && result != "cancelled") {
      attempt.failed_step = step;
      attempt.failed_run = active_output_entry_;
    }
    if (auto win = bundle_steps_windows_.find(id); win != bundle_steps_windows_.end()) {
      win->second->show_attempt(&attempt, [this, id] { retry_bundle_step(id); });
    }
  };
  bh.journal = journal_;
  bundle_run_ = std::make_unique<BundleController>(std::move(bh));
}

void AppFrame::init_health_monitor() {
  HealthMonitor::Deps d;
  d.servers = [this] { return config_.servers; };
  d.settings = [this] { return config_.settings; };
  d.server_busy = [this](const std::string& id) { return server_busy(id); };
  d.alive = alive_;
  d.on_change = [this, alive = alive_] {
    if (!alive->load()) return;
    if (health_panel_) health_panel_->reload();
    refresh_server_health();
    update_health_button();
    if (second_workspace_) {
      if (second_workspace_->health_panel_) second_workspace_->health_panel_->reload();
      second_workspace_->refresh_server_health();
      second_workspace_->update_health_button();
    }
  };
  d.on_level_change = [this, alive = alive_](const HealthSnapshot& previous, const HealthSnapshot& current) {
    if (!alive->load() || !journal_) return;
    JournalEntry e;
    e.id = new_uuid();
    e.started_at = now_iso();
    e.finished_at = e.started_at;
    e.server_id = current.server_id;
    e.server_name = current.server_name;
    if (auto* s = config_.server_by_id(current.server_id)) {
      e.host = s->host;
      e.port = s->port;
      e.username = s->username;
      if (e.server_name.empty()) e.server_name = s->name;
    }
    e.title = "Состояние: " + health_level_label(previous.level) + " → " + health_level_label(current.level);
    e.command = e.title;
    e.kind = "health";
    if (current.level == HealthLevel::Ok) {
      e.status = "ok";
      e.exit_code = 0;
    } else if (current.level == HealthLevel::Warn) {
      e.status = "warn";
      e.exit_code = 1;
    } else {
      e.status = "failed";
      e.exit_code = 2;
    }
    if (!current.error.empty()) e.error = current.error;
    std::string bits;
    if (current.oom_count > 0) {
      bits = "OOM: " + std::to_string(current.oom_count);
      if (!current.oom_last.empty()) bits += " (последний: " + current.oom_last + ")";
    }
    if (current.ssh_fail_count >= kHealthSshFailWarn) {
      if (!bits.empty()) bits += "\n";
      bits += "SSH fail: " + std::to_string(current.ssh_fail_count);
    }
    if (current.net_err_delta > 0) {
      if (!bits.empty()) bits += "\n";
      bits += "сеть +" + std::to_string(current.net_err_delta) + " ошибок/дропов";
    }
    if (current.time_synced == 0 ||
        (current.time_offset_known && std::fabs(current.time_offset_sec) >= kHealthTimeOffsetWarnSec)) {
      if (!bits.empty()) bits += "\n";
      bits += "время";
      if (current.time_synced == 0) bits += " не синхронизировано";
      if (current.time_offset_known) {
        bits += " смещение " + std::to_string(static_cast<int>(current.time_offset_sec)) + " с";
      }
    }
    e.output = std::move(bits);
    journal_->append(std::move(e));
  };
  health_ = std::make_shared<HealthMonitor>(std::move(d));
  update_health_button();
  health_->start();
}

void AppFrame::update_health_button() {
  if (!health_btn_) return;
  const bool active = workspace_mode_ == WorkspaceMode::Health;
  std::vector<std::string> enabled;
  enabled.reserve(config_.servers.size());
  for (const auto& s : config_.servers) {
    if (s.health_enabled && !s.archived) enabled.push_back(s.id);
  }
  const auto alert = health_ ? health_fleet_alert(health_->snapshots(), enabled) : HealthFleetAlert{};
  health_btn_->SetModeTab(active);
  health_alert_count_->SetForegroundColour(Theme::err());
  const int count = alert.total();
  health_alert_count_->SetLabel(count > 99 ? wxString(L"99+") :
                               (count > 0 ? wxString::Format(L"%d", count) : wxString{}));
  if (alert.total() > 0) {
    const auto tip = wxString::Format(L"Проблемы у VPS: %d. Нет связи: %d. Критических: %d.",
                                      alert.total(), alert.offline, alert.crit);
    health_alert_count_->SetToolTip(tip);
    health_btn_->SetToolTip(tip);
  } else {
    health_alert_count_->UnsetToolTip();
    health_btn_->SetToolTip(L"Состояние выбранного VPS (Ctrl+H)");
  }
  refresh_fleet_summary();
}

void AppFrame::show_fleet_summary(bool show) {
  if (!workspace_ || !fleet_btn_) return;
  if (!show && (!fleet_panel_ || !fleet_panel_->IsShown())) return;
  if (!fleet_panel_) {
    fleet_panel_ = new wxScrolledWindow(workspace_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    fleet_panel_->SetScrollRate(0, FromDIP(12));
    fleet_panel_->SetSizer(new wxBoxSizer(wxVERTICAL));
    workspace_->GetSizer()->Add(fleet_panel_, 1, wxEXPAND);
    fleet_server_count_ = -1;
  }
  fleet_panel_->Show(show);
  server_header_->Show(!show);
  mode_nav_->ShowItems(!show);
  mode_stack_->Show(!show);
  refresh_fleet_summary();
  workspace_->Layout();
  if (show) fleet_panel_->SetFocus();
}

void AppFrame::refresh_fleet_summary() {
  if (!fleet_btn_ || !health_) return;
  const auto thresholds = health_thresholds_of(config_.settings);
  decltype(fleet_issues_) issues;
  int server_count = 0;
  for (const auto& server : config_.servers) {
    if (server.archived) continue;
    ++server_count;
    if (!server.health_enabled) continue;
    auto snap = health_->snapshot(server.id);
    apply_health_thresholds(snap, thresholds, server.health_ignore);
    if (!health_level_is_alert(snap.level)) continue;
    auto details = snap.level == HealthLevel::Offline
        ? (snap.error.empty() ? std::string("Нет связи") : snap.error)
        : health_alert_summary(snap, thresholds, 3, server.health_ignore);
    if (details.empty()) details = health_level_label(snap.level);
    issues.push_back({server.id, server.name.empty() ? server.host : server.name, std::move(details), snap.level, {}});
  }
  for (const auto& job : config_.backup_jobs) {
    if ((!job.enabled && !job.cron_installed) || (job.last_status != "error" && job.last_status != "warned")) continue;
    const auto* server = config_.server_by_id(job.source_server_id);
    if (!server || server->archived) continue;
    const auto severity = job.last_status == "error" ? HealthLevel::Crit : HealthLevel::Warn;
    auto details = severity == HealthLevel::Crit ? std::string("Ошибка резервного копирования")
                                                : std::string("Резервное копирование с предупреждением");
    if (!job.last_error.empty()) details += " · " + job.last_error;
    const auto caption = (server->name.empty() ? server->host : server->name) + " · " + job.name;
    issues.push_back({server->id, caption, std::move(details), severity, job.id});
  }
  std::stable_sort(issues.begin(), issues.end(), [](const FleetIssue& a, const FleetIssue& b) {
    return a.level > b.level;
  });
  const bool shown = fleet_panel_ && fleet_panel_->IsShown();
  const wxString caption = shown ? wxString(L"К выбранному VPS") : issues.empty()
      ? wxString(L"Требуют внимания") : wxString::Format(L"Требуют внимания · %zu", issues.size());
  if (fleet_btn_->GetLabel() != caption) {
    fleet_btn_->SetLabel(caption);
    fleet_btn_->GetParent()->Layout();
  }
  if (!shown || (fleet_issues_ == issues && fleet_server_count_ == server_count)) return;
  fleet_issues_ = std::move(issues);
  fleet_server_count_ = server_count;
  auto* sizer = fleet_panel_->GetSizer();
  int scroll_x = 0, scroll_y = 0;
  fleet_panel_->GetViewStart(&scroll_x, &scroll_y);
  sizer->Clear(true);
  const int pad = FromDIP(12);
  auto* title = new wxStaticText(fleet_panel_, wxID_ANY, L"Требуют внимания");
  title->SetName(L"title");
  sizer->Add(title, 0, wxLEFT | wxTOP, pad);
  auto* count = new wxStaticText(
      fleet_panel_, wxID_ANY, wxString::Format(L"VPS: %d   ·   Проблем: %zu", server_count, fleet_issues_.size()));
  count->SetName(L"muted");
  sizer->Add(count, 0, wxALL, pad);
  if (fleet_issues_.empty()) {
    sizer->Add(new wxStaticText(fleet_panel_, wxID_ANY, L"Нет предупреждений по последним проверкам."), 0, wxLEFT | wxBOTTOM, pad);
  }
  for (const auto& [id, name, details, level, job_id] : fleet_issues_) {
    auto* card = new RoundedCard(fleet_panel_);
    auto* line = new wxBoxSizer(wxHORIZONTAL);
    auto* text = new wxBoxSizer(wxVERTICAL);
    text->Add(section_label(card, wxString::FromUTF8(name)), 0, wxEXPAND);
    auto* reason = new wxStaticText(card, wxID_ANY, wxString::FromUTF8(details), wxDefaultPosition, wxDefaultSize,
                                    wxST_ELLIPSIZE_END);
    reason->SetName(level == HealthLevel::Warn ? L"warn" : L"error");
    reason->SetToolTip(wxString::FromUTF8(details));
    text->Add(reason, 0, wxEXPAND | wxTOP, FromDIP(4));
    line->Add(text, 1, wxEXPAND | wxALL, pad);
    auto* open = make_button(card, job_id.empty() ? L"Открыть состояние" : L"Открыть задание");
    open->Bind(wxEVT_BUTTON, [this, target_id = id, backup_id = job_id](wxCommandEvent&) {
      show_archived_servers_ = false;
      server_archive_cb_->SetValue(false);
      servers_section_->SetLabel(L"VPS-серверы");
      server_filter_.clear();
      server_search_->ChangeValue(wxString{});
      refresh_servers(target_id);
      set_workspace_mode(backup_id.empty() ? WorkspaceMode::Health : WorkspaceMode::Backup);
      if (!backup_id.empty() && backup_panel_) backup_panel_->focus_job(backup_id);
    });
    line->Add(open, 0, wxALIGN_CENTER_VERTICAL | wxALL, pad);
    card->SetSizer(line);
    sizer->Add(card, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  }
  apply_theme(fleet_panel_);
  fleet_panel_->FitInside();
  fleet_panel_->Layout();
  fleet_panel_->Scroll(scroll_x, scroll_y);
}

void AppFrame::update_queue_button() {
  if (!queue_btn_ || !runs_) return;
  const auto pending = runs_->queue_size();
  const auto label = pending == 0 ? wxString(L"Очередь") :
      wxString::Format(runs_->queue_paused() ? L"Очередь на паузе · %zu" : L"Очередь · %zu", pending);
  queue_btn_->SetLabel(label);
  queue_btn_->Enable(pending > 0);
  queue_btn_->GetParent()->Layout();
  if (refresh_queue_view_) refresh_queue_view_();
}

void AppFrame::open_queue() {
  if (!runs_) return;
  wxDialog dialog(this, wxID_ANY, L"Очередь запусков", wxDefaultPosition, wxDefaultSize,
                  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
  auto* body = new wxPanel(&dialog);
  auto* list = new wxListCtrl(body, wxID_ANY, wxDefaultPosition, body->FromDIP(wxSize(560, 220)),
                              wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
  list->AppendColumn(L"№", wxLIST_FORMAT_RIGHT, body->FromDIP(42));
  list->AppendColumn(L"Действие", wxLIST_FORMAT_LEFT, body->FromDIP(270));
  list->AppendColumn(L"VPS", wxLIST_FORMAT_LEFT, body->FromDIP(210));
  auto* state = new wxStaticText(body, wxID_ANY, L"");
  auto* resume = make_button(body, L"Продолжить", BtnIcon::Play);
  auto* remove = make_button(body, L"Отменить выбранное", BtnIcon::Trash);
  auto* clear = make_button(body, L"Очистить очередь", BtnIcon::Clear);
  auto* close = make_button(body, L"Закрыть", BtnIcon::None, wxID_CANCEL);
  auto* buttons = new wxWrapSizer(wxHORIZONTAL);
  for (auto* button : {resume, remove, clear, close}) buttons->Add(button, 0, wxRIGHT | wxBOTTOM, 8);
  auto* contents = new wxBoxSizer(wxVERTICAL);
  contents->Add(state, 0, wxEXPAND | wxBOTTOM, 8);
  contents->Add(list, 1, wxEXPAND | wxBOTTOM, 12);
  contents->Add(buttons, 0, wxEXPAND);
  body->SetSizer(contents);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND | wxALL, 12);
  dialog.SetSizerAndFit(outer);
  bind_escape_close(&dialog);
  apply_dark(&dialog);
  dialog.CentreOnParent();

  std::vector<std::uint64_t> ids;
  auto selected_id = [&] {
    const auto row = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    return row >= 0 && static_cast<std::size_t>(row) < ids.size() ? ids[static_cast<std::size_t>(row)] : 0;
  };
  auto update_buttons = [&] {
    resume->Enable(runs_->queue_paused() && !busy_ && runs_->has_queue());
    remove->Enable(selected_id() != 0);
    clear->Enable(runs_->has_queue());
  };
  refresh_queue_view_ = [&] {
    const auto keep = selected_id();
    list->Freeze();
    list->DeleteAllItems();
    ids.clear();
    for (const auto& job : runs_->queued_jobs()) {
      const auto row = static_cast<long>(ids.size());
      list->InsertItem(row, wxString::Format(L"%ld", row + 1));
      const bool bundle = job.type == QueuedJob::Type::Bundle;
      auto action = wxString::FromUTF8(bundle ? "Связка: " + job.bundle_name : job.title);
      if (job.kind == "quick") action += L": " + wxString::FromUTF8(job.command).BeforeFirst('\n');
      list->SetItem(row, 1, action);
      list->SetItem(row, 2, wxString::FromUTF8(job.server.name.empty() ? job.server.host : job.server.name));
      ids.push_back(job.id);
      if (job.id == keep) list->SetItemState(row, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    }
    list->Thaw();
    state->SetLabel(ids.empty() ? L"В очереди пока нет запусков." :
                    (runs_->queue_paused() ? L"Очередь на паузе." : L"Ожидающие запуски"));
    update_buttons();
  };
  list->Bind(wxEVT_LIST_ITEM_SELECTED, [&](wxListEvent&) { update_buttons(); });
  list->Bind(wxEVT_LIST_ITEM_DESELECTED, [&](wxListEvent&) { update_buttons(); });
  resume->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { runs_->continue_queue(); });
  remove->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
    if (const auto id = selected_id()) runs_->remove_queued_job(id);
  });
  clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { runs_->clear_run_queue(); });
  refresh_queue_view_();
  dialog.ShowModal();
  refresh_queue_view_ = {};
}

void AppFrame::update_command_details() {
  if (!command_details_) return;
  const auto selected = selected_commands();
  const bool show = selected.size() == 1;
  if (show) {
    const auto& cmd = *selected.front();
    auto directory = cmd.cd_before_run ? command_run_working_dir(config_, cmd) : std::string{};
    const auto* group = config_.group_by_id(cmd.group_id);
    const auto group_name = group ? wxString::FromUTF8(group->name) : wxString(L"Общее");
    auto text = L"Группа: " + group_name + L"  ·  Каталог: " +
                (directory.empty() ? wxString(L"текущий на VPS") : wxString::FromUTF8(directory));
    if (auto it = command_stats_.find(cmd.id); it != command_stats_.end()) {
      text += wxString::Format(L"  ·  Запусков: %d", it->second.run_count);
      text += L"  ·  Среднее время: " + wxString::FromUTF8(format_duration(it->second.average_sec));
    }
    if (!cmd.comment.empty()) text += L"\n" + wxString::FromUTF8(cmd.comment);
    text += L"\n\n" + wxString::FromUTF8(cmd.command);
    if (command_details_->GetValue() != text) command_details_->ChangeValue(text);
  }
  command_details_->Show(show);
  command_details_->GetParent()->Layout();
}

void AppFrame::set_compact_workspace(bool compact) {
  if (compact_workspace_ == compact) return;
  compact_workspace_ = compact;
  if (compact) {
    normal_sidebar_sash_ = hsplit_->GetSashPosition();
    hsplit_->Unsplit(server_sidebar_);
  } else {
    hsplit_->SplitVertically(server_sidebar_, workspace_, normal_sidebar_sash_);
  }
  workspace_server_picker_->Show(compact);
  update_workspace_picker();
  bottom_nb_->SetSideBySide(!compact && vsplit_->GetClientSize().x >= FromDIP(1000));
  workspace_->Layout();
  workspace_panel_->Layout();
}

void AppFrame::toggle_second_workspace() {
  if (!desk_split_) return;
  if (desk_split_->IsSplit()) {
    desk_split_->Unsplit(desk_secondary_host_);
    set_compact_workspace(false);
    server_search_->SetFocus();
    second_workspace_btn_->SetLabel(L"Две панели");
  } else {
    if (!second_workspace_) {
      desk_secondary_host_ = new wxPanel(desk_split_);
      second_workspace_.reset(new AppFrame(profile_, this, desk_secondary_host_));
    }
    set_compact_workspace(true);
    desk_split_->SplitVertically(desk_primary_, desk_secondary_host_, desk_split_->GetClientSize().x / 2);
    desk_secondary_host_->Layout();
    second_workspace_btn_->SetLabel(L"Одна панель");
  }
  second_workspace_btn_->GetParent()->Layout();
}

void AppFrame::update_workspace_picker() {
  if (!workspace_server_picker_ || !compact_workspace_) return;
  workspace_picker_ids_.clear();
  workspace_server_picker_->Clear();
  int selection = -1;
  for (const auto& server : config_.servers) {
    if (server.archived && server.id != workspace_server_id_) continue;
    auto caption = wxString::FromUTF8(server.name.empty() ? server.host : server.name);
    if (server.archived) caption += L" (архив)";
    const int index = workspace_server_picker_->Append(caption);
    if (server.id == workspace_server_id_) selection = index;
    workspace_picker_ids_.push_back(server.id);
  }
  workspace_server_picker_->SetSelection(selection);
  workspace_server_picker_->Enable(!workspace_picker_ids_.empty());
  workspace_->Layout();
}

void AppFrame::sync_peer_after_save() {
  auto* peer = owner_ ? owner_ : second_workspace_.get();
  if (!peer || peer->peer_refresh_queued_ || !peer->alive_->load()) return;
  peer->peer_refresh_queued_ = true;
  peer->CallAfter([peer, alive = peer->alive_] {
    if (!alive->load()) return;
    peer->peer_refresh_queued_ = false;
    const auto keep = peer->workspace_server_id_;
    if (const auto* server = peer->config_.server_by_id(keep); server && server->archived != peer->show_archived_servers_) {
      peer->show_archived_servers_ = server->archived;
      peer->server_archive_cb_->SetValue(server->archived);
      peer->servers_section_->SetLabel(server->archived ? L"Архив VPS" : L"VPS-серверы");
    }
    peer->refresh_servers(keep);
  });
}

void AppFrame::set_console_collapsed(bool collapsed) {
  if (collapsed && vsplit_->IsSplit()) {
    console_sash_ = vsplit_->GetSashPosition();
    if (!owner_) config_.settings.vsash_pos = console_sash_;
    vsplit_->Unsplit(bottom_panel_);
  } else if (!collapsed && !vsplit_->IsSplit()) {
    const int height = vsplit_->GetClientSize().y;
    const int pane = vsplit_->GetMinimumPaneSize();
    const int preferred = console_sash_ > 0 ? console_sash_ : height * 2 / 3;
    vsplit_->SplitHorizontally(vsplit_->GetWindow1(), bottom_panel_, std::clamp(preferred, pane, std::max(pane, height - pane)));
    console_unread_ = false;
  }
  if (!owner_) config_.settings.console_collapsed = !vsplit_->IsSplit();
  update_console_button();
}

void AppFrame::update_console_button() {
  if (!console_btn_) return;
  console_btn_->SetLabel(vsplit_->IsSplit() ? L"Свернуть консоль" :
                         (console_unread_ ? L"Новый вывод" : L"Показать консоль"));
  console_btn_->GetParent()->Layout();
}

void AppFrame::update_busy_indicator() {
  if (!busy_) return;
  if (bundle_run_ && bundle_run_->waiting()) bundle_run_->tick_waiting();
  if (!busy_) return;
  busy_gauge_->Pulse();
  auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - run_start_).count();
  status_->SetLabel(wxString::FromUTF8(busy_label_ + "  •  " + std::to_string(secs) + " с"));
}

void AppFrame::update_cwd_label() {
  auto* s = selected_server();
  if (!s) {
    cwd_label_->SetLabel(L"");
    cwd_reset_->Enable(false);
    return;
  }
  auto it = remote_cwd_.find(s->id);
  if (it != remote_cwd_.end() && !it->second.empty()) {
    cwd_label_->SetLabel(wxString::FromUTF8("Каталог: " + it->second));
    cwd_reset_->Enable(true);
  } else {
    cwd_label_->SetLabel(L"Каталог: ~");
    cwd_reset_->Enable(false);
  }
}

void AppFrame::request_saved_runs() {
  auto* s = selected_server();
  auto cmds = selected_commands();
  if (!s || cmds.empty()) return;
  int started = 0;
  for (auto* c : cmds) {
    if (!c) continue;
    if (!confirm_saved_run(this, *c, *s)) continue;
    if (run_command(*s, c->command, c->timeout_sec, c->login_shell, c->name, c->id, "command", {},
                    command_run_working_dir(config_, *c), c->cd_before_run)) ++started;
  }
  if (started > 0 && config_.settings.advance_command_after_run && cmds.size() == 1) {
    advance_command_selection();
  }
}

void AppFrame::move_selected_command(int delta) {
  if (command_search_ && !command_search_->GetValue().Strip(wxString::both).empty()) return;
  auto* c = selected_command();
  if (!c || !config_.move_command(c->id, delta)) return;
  clear_command_sort();
  persist();
  refresh_commands();
}

void AppFrame::move_selected_server(int delta) {
  auto* s = selected_server();
  if (!s) return;
  const auto id = s->id;
  if (!config_.move_server(id, delta)) return;
  persist();
  refresh_servers(id);
}

void AppFrame::advance_command_selection() {
  if (visible_command_ids_.size() < 2 || !commands_) return;
  long cur = commands_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (cur < 0 || static_cast<std::size_t>(cur + 1) >= visible_command_ids_.size()) return;
  const long next = cur + 1;
  commands_->SetItemState(next, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                          wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  workspace_command_id_ = visible_command_ids_[static_cast<std::size_t>(next)];
  update_command_details();
}

bool AppFrame::run_command(const Server& server, const std::string& command, int timeout, bool login_shell,
                           const std::string& title, const std::string& command_id, const std::string& kind,
                           std::function<void(int code, std::string status)> on_done, std::string working_dir,
                           bool cd_before_run, std::string remote_shell) {
  if (!runs_) return false;
  std::string shell = remote_shell;
  if (shell.empty()) {
    if (auto* c = command_id.empty() ? nullptr : config_.command_by_id(command_id)) {
      shell = effective_remote_shell(server, *c);
    } else {
      shell = normalize_remote_shell(server.remote_shell);
    }
  }
  return runs_->run_command(server, command, timeout, login_shell, title, command_id, kind, std::move(on_done),
                     std::move(working_dir), cd_before_run, shell);
}

void AppFrame::open_bundle_steps() {
  auto* s = selected_server();
  auto* b = selected_bundle();
  if (!s || !b) {
    wxMessageBox(L"Выберите VPS и связку.", L"Связка");
    return;
  }
  int n = 0;
  for (const auto& cid : b->command_ids) {
    if (config_.command_by_id(cid)) ++n;
  }
  if (n == 0) {
    wxMessageBox(L"В связке нет доступных команд (их удалили?).", L"Связка");
    return;
  }
  const std::string bundle_id = b->id;
  auto it = bundle_steps_windows_.find(bundle_id);
  if (it != bundle_steps_windows_.end() && it->second) {
    it->second->show_bundle(bundle_id);
    it->second->Show();
    it->second->Raise();
    return;
  }
  auto* win = new BundleStepsWindow(
      this, config_, &command_stats_,
      [this, bundle_id](const Command& cmd) {
        const Command* c = &cmd;
        auto* srv = config_.server_by_id(c->server_id);
        auto wit = bundle_steps_windows_.find(bundle_id);
        BundleStepsWindow* steps = (wit != bundle_steps_windows_.end()) ? wit->second : nullptr;
        if (!srv) {
          wxMessageBox(L"VPS этой команды больше нет в списке.", L"Связка", wxOK | wxICON_ERROR,
                       steps ? static_cast<wxWindow*>(steps) : this);
          return;
        }
        wxWindow* parent = steps ? static_cast<wxWindow*>(steps) : this;
        if (!confirm_saved_run(parent, *c, *srv)) return;
        if (steps) steps->await_step(c->id, c->name);
        run_command(*srv, c->command, c->timeout_sec, c->login_shell, c->name, c->id, "command", {},
                    command_run_working_dir(config_, *c), c->cd_before_run);
      },
      [this](const std::string& id) { start_bundle(id); }, &config_.settings, [this] { persist(); });
  const int cascade = static_cast<int>(bundle_steps_windows_.size());
  if (cascade > 0) {
    const wxPoint base = GetPosition();
    win->SetPosition(base + wxPoint(FromDIP(28) * cascade, FromDIP(28) * cascade));
  }
  bundle_steps_windows_[bundle_id] = win;
  win->Bind(wxEVT_CLOSE_WINDOW, [this, bundle_id](wxCloseEvent& ev) {
    bundle_steps_windows_.erase(bundle_id);
    ev.Skip();
  });
  win->show_bundle(bundle_id);
  if (auto attempt = bundle_attempts_.find(bundle_id); attempt != bundle_attempts_.end()) {
    win->show_attempt(&attempt->second, [this, bundle_id] { retry_bundle_step(bundle_id); });
  }
  win->Show();
  win->Raise();
}

void AppFrame::retry_bundle_step(const std::string& id) {
  auto it = bundle_attempts_.find(id);
  if (it == bundle_attempts_.end() || it->second.failed_step < 0) return;
  if (busy_ || runs_->has_queue()) {
    wxMessageBox(L"Дождитесь завершения текущих запусков.", L"Повтор шага", wxOK | wxICON_INFORMATION, this);
    return;
  }
  auto& attempt = it->second;
  const auto* server = config_.server_by_id(attempt.server_id);
  if (!server) {
    wxMessageBox(L"VPS этого запуска больше нет в списке.", L"Повтор шага", wxOK | wxICON_WARNING, this);
    return;
  }
  const int step = attempt.failed_step;
  const auto entry = attempt.failed_run;
  const auto target = *server;
  const auto directory = entry.start_cwd && !entry.start_cwd->empty() ? *entry.start_cwd : "~";
  wxWindow* parent = this;
  if (auto win = bundle_steps_windows_.find(id); win != bundle_steps_windows_.end()) parent = win->second;
  const auto message = wxString::Format(L"Шаг %d · %s\nVPS: %s\nКаталог: %s", step + 1,
                                        wxString::FromUTF8(entry.title), server_target(target),
                                        wxString::FromUTF8(directory));
  if (!ask_confirm(parent, L"Повторить упавший шаг", message, L"Повторить шаг", false,
                   BtnIcon::Repeat, wxString::FromUTF8(entry.command))) return;
  if (busy_ || runs_->has_queue() || attempt.failed_step != step || attempt.failed_run.id != entry.id) return;
  attempt.results[static_cast<std::size_t>(step)] = "running";
  attempt.failed_step = -1;
  if (auto win = bundle_steps_windows_.find(id); win != bundle_steps_windows_.end()) {
    win->second->show_attempt(&attempt, [this, id] { retry_bundle_step(id); });
  }
  set_busy(true);
  run_command(target, entry.command, entry.timeout_sec, entry.login_shell, entry.title, entry.command_id,
              "command", [this, id, step](int, std::string status) {
    auto& current = bundle_attempts_.at(id);
    current.results[static_cast<std::size_t>(step)] = status;
    if (status != "ok") {
      current.failed_step = step;
      current.failed_run = active_output_entry_;
    }
    if (auto win = bundle_steps_windows_.find(id); win != bundle_steps_windows_.end()) {
      win->second->show_attempt(&current, [this, id] { retry_bundle_step(id); });
    }
    status_->SetLabel(wxString::FromUTF8(run_result_detail(active_output_entry_) + " · " +
                                        active_output_entry_.server_name + " · " + active_output_entry_.title));
    runs_->pump_run_queue();
  }, directory, true, entry.remote_shell);
}

void AppFrame::start_bundle(const std::string& bundle_id_override) {
  Bundle* b = bundle_id_override.empty() ? selected_bundle() : config_.bundle_by_id(bundle_id_override);
  Server* s = b ? config_.server_by_id(b->server_id) : nullptr;
  if (!s || !b) {
    wxMessageBox(L"Выберите VPS и связку.", L"Связка");
    return;
  }
  std::vector<Command> cmds;
  for (const auto& cid : b->command_ids) {
    if (auto* c = config_.command_by_id(cid); c && c->server_id == s->id) cmds.push_back(*c);
  }
  if (cmds.empty()) {
    wxMessageBox(L"В связке нет доступных команд (их удалили?).", L"Связка");
    return;
  }
  const int pause = b->interval_sec;
  const auto target = server_target(*s);
  const auto message = wxString::Format(L"Запустить связку «%s»?\nVPS: %s\nПауза между шагами: %d с.",
                                        wxString::FromUTF8(b->name), target, pause);
  wxString details;
  for (std::size_t step = 0; step < cmds.size(); ++step) {
    const auto& cmd = cmds[step];
    const auto dir = cmd.cd_before_run ? command_run_working_dir(config_, cmd) : std::string{};
    details += wxString::Format(L"%zu. %s\nКаталог: %s\n%s\n\n", step + 1, wxString::FromUTF8(cmd.name),
                                 dir.empty() ? wxString(L"текущий на VPS на момент запуска") : wxString::FromUTF8(dir),
                                 wxString::FromUTF8(cmd.command));
  }
  if (!ask_confirm(this, L"Связка", message, L"Запустить", false, BtnIcon::Play, details)) return;
  if (!runs_) return;
  runs_->run_bundle(*s, b->id, b->name, std::move(cmds), pause);
}

void AppFrame::add_group() {
  auto* s = selected_server();
  if (!s) {
    wxMessageBox(L"Сначала выберите VPS.", L"Группа");
    return;
  }
  auto name = wxGetTextFromUser(L"Имя группы", L"Новая группа", L"", this);
  auto trimmed = trim(std::string(name.utf8_string()));
  if (trimmed.empty()) return;
  for (const auto& f : config_.groups_for(s->id)) {
    if (to_lower(f.name) == to_lower(trimmed)) {
      wxMessageBox(L"Такая группа уже есть.", L"Группа", wxOK | wxICON_WARNING, this);
      return;
    }
  }
  auto folder = CommandGroup::make_new(s->id, trimmed);
  config_.settings.last_group_by_server[s->id] = folder.id;
  config_.groups.push_back(folder);
  persist();
  rebuild_group_tabs();
  refresh_commands();
}

void AppFrame::rename_group(const std::string& group_id) {
  auto* f = config_.group_by_id(group_id);
  if (!f) {
    wxMessageBox(L"Вкладку «Общее» переименовать нельзя — создайте группу.", L"Группа");
    return;
  }
  auto name = wxGetTextFromUser(L"Новое имя", L"Группа", wxString::FromUTF8(f->name), this);
  auto trimmed = trim(std::string(name.utf8_string()));
  if (trimmed.empty()) return;
  f->name = trimmed;
  persist();
  rebuild_group_tabs();
  refresh_commands();
}

void AppFrame::delete_group(const std::string& group_id) {
  if (group_id.empty()) {
    wxMessageBox(L"Вкладку «Общее» удалить нельзя.", L"Группа");
    return;
  }
  auto* f = config_.group_by_id(group_id);
  if (!f) return;
  if (!ask_confirm(this, L"Группа",
                   L"Удалить группу «" + wxString::FromUTF8(f->name) +
                       L"»? Команды останутся во вкладке «Общее».",
                   L"Удалить", false, BtnIcon::Trash))
    return;
  if (auto* s = selected_server()) config_.settings.last_group_by_server[s->id].clear();
  config_.remove_group(group_id);
  persist();
  rebuild_group_tabs();
  refresh_commands();
}

void AppFrame::edit_group_folder(const std::string& group_id) {
  auto* s = selected_server();
  if (!s) return;
  std::string* target = nullptr;
  wxString title;
  if (group_id.empty()) {
    target = &s->general_working_dir;
    title = L"Каталог группы: Общее";
  } else {
    auto* g = config_.group_by_id(group_id);
    if (!g || g->server_id != s->id) return;
    target = &g->working_dir;
    title = L"Каталог группы: " + wxString::FromUTF8(g->name);
  }
  auto path = wxGetTextFromUser(
      L"Каталог по умолчанию для команд группы.\n"
      L"Пусто — без cd (используется текущий каталог сессии).\n"
      L"У команды со своим каталогом он имеет приоритет.",
      title, wxString::FromUTF8(*target), this);
  if (!path) return;
  *target = trim(std::string(path.utf8_string()));
  persist();
  refresh_commands();
}

void AppFrame::export_config(const std::string& preselect_server_id) {
  const ExportChoice opt = ask_export_options(this, config_, vault_, preselect_server_id);
  if (!opt.accepted) return;
  const std::string stamp = format_unix_filename_stamp();
  wxString export_name = wxString::FromUTF8("fatty-backup-" + stamp + ".json");
  if (opt.server_ids.size() == 1) {
    if (auto* s = config_.server_by_id(opt.server_ids.front())) {
      std::string slug;
      for (unsigned char ch : s->name) {
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '-' ||
            ch == '_') {
          slug.push_back(static_cast<char>(ch));
        } else if (ch == ' ' || ch == '.') {
          if (!slug.empty() && slug.back() != '-') slug.push_back('-');
        }
      }
      while (!slug.empty() && slug.back() == '-') slug.pop_back();
      if (slug.empty()) slug = "vps";
      export_name = wxString::FromUTF8("fatty-" + slug + "-" + stamp + ".json");
    }
  }
  wxFileDialog dlg(this, L"Экспорт FaTTY", L"", export_name, L"JSON|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
  if (dlg.ShowModal() != wxID_OK) return;
  try {
    write_export(std::filesystem::path(dlg.GetPath().utf8_string()), config_, opt.secrets, opt.settings,
                 opt.server_ids);
    wxMessageBox(L"Сохранено.", L"Экспорт", wxOK);
  } catch (const std::exception& exc) {
    wxMessageBox(wxString::FromUTF8(exc.what()), L"Экспорт", wxOK | wxICON_ERROR);
  }
}

void AppFrame::import_config() {
  if (backup_maintenance_busy()) {
    wxMessageBox(L"Дождитесь завершения операции с cron.", L"Импорт", wxOK | wxICON_INFORMATION, this);
    return;
  }
  wxFileDialog dlg(this, L"Импорт", L"", L"", L"JSON|*.json", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
  if (dlg.ShowModal() != wxID_OK) return;
  const wxString filename = wxFileName(dlg.GetPath()).GetFullName();
  try {
    auto data = read_export(std::filesystem::path(dlg.GetPath().ToStdWstring()));
    const auto preview = list_export_servers(data);
    const bool has_settings = data.contains("settings") && data["settings"].is_object();
    const ImportChoice opt = ask_import_options(this, filename, preview, has_settings);
    if (!opt.accepted || opt.mode == ImportApply::Cancel) return;
    if (opt.mode != ImportApply::Merge &&
        std::any_of(config_.backup_jobs.begin(), config_.backup_jobs.end(), [](const BackupJob& job) {
          return job.cron_installed;
        })) {
      wxMessageBox(L"Перед заменой списка VPS снимите серверные расписания резервного копирования.",
                   L"Импорт", wxOK | wxICON_INFORMATION, this);
      return;
    }
    auto filtered = filter_export_servers(std::move(data), opt.servers);
    if (!opt.settings) filtered.erase("settings");
    const char* how = opt.mode == ImportApply::Merge ? "merge" : "replace";
    Config proposed = config_;
    const auto result = import_into_config(proposed, filtered, how, opt.settings);
    const bool merge = opt.mode == ImportApply::Merge;
    auto details = merge ? profile_inventory(proposed, &config_) :
        L"Текущий состав, который будет заменён\n" + profile_inventory(config_) +
        L"\nСостав после импорта\n" + profile_inventory(proposed);
    if (result.settings_applied) details += L"\nНастройки из файла будут применены.";
    const auto summary = wxString::Format(L"%s\nДобавится VPS: %d. Команд: %d. Связок: %d.",
        merge ? L"Добавление к текущему профилю" : L"Замена текущего профиля",
        result.servers_added, result.commands_added, result.bundles_added);
    if (!ask_confirm(this, L"Предпросмотр импорта", summary, L"Применить импорт", false,
                     BtnIcon::Import, details)) return;
    import_into_config(config_, filtered, how, opt.settings);
    persist();
    refresh_servers();
    wxMessageBox(wxString::FromUTF8(format_import_summary(result, how)), L"Импорт");
  } catch (const std::exception& exc) {
    wxMessageBox(wxString::FromUTF8(exc.what()), L"Импорт", wxOK | wxICON_ERROR);
  }
}

void AppFrame::restore_profile() {
  const auto idle = [this] {
    return !is_busy() && !runs_->has_queue() &&
           (!second_workspace_ || !second_workspace_->runs_->has_queue()) && !files_busy() &&
           (!health_ || !health_->worker_busy()) && (!backups_ || !backups_->worker_busy());
  };
  if (!idle()) {
    wxMessageBox(L"Дождитесь завершения активных и ожидающих операций.", L"Восстановление профиля",
                 wxOK | wxICON_INFORMATION, this);
    return;
  }
  try {
    const auto files = list_config_backups(backups_dir());
    if (files.empty()) {
      wxMessageBox(L"Локальных копий профиля пока нет.", L"Восстановление профиля", wxOK | wxICON_INFORMATION, this);
      return;
    }
    wxArrayString choices;
    for (const auto& file : files) {
      const auto stem = wxString(file.stem().wstring());
      auto name = stem.Mid(7, 4) + L"-" + stem.Mid(11, 2) + L"-" + stem.Mid(13, 2) +
                  L" " + stem.Mid(16, 2) + L":" + stem.Mid(18, 2) + L":" + stem.Mid(20, 2);
      if (stem.length() > 22) name += L" · копия " + stem.Mid(23);
      choices.Add(name);
    }
    wxSingleChoiceDialog choose(this, L"Выберите копию для просмотра состава.", L"Восстановление профиля", choices);
    if (choose.ShowModal() != wxID_OK || choose.GetSelection() == wxNOT_FOUND) return;
    const auto path = files[static_cast<std::size_t>(choose.GetSelection())];
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
      throw std::runtime_error("Выбранная копия больше недоступна.");
    }
    const auto snapshot = read_text_file(path);
    const auto contents = nlohmann::json::parse(snapshot, nullptr, true, true);
    if (!contents.is_object() || !contents.contains("servers") || !contents["servers"].is_array()) {
      throw std::runtime_error("Копия не содержит корректного списка VPS.");
    }
    auto restored = load_config_from(path);
    if (read_text_file(path) != snapshot) throw std::runtime_error("Копия изменилась во время чтения.");
    for (const auto& job : config_.backup_jobs) {
      if (!job.cron_installed) continue;
      const auto* saved = restored.backup_job_by_id(job.id);
      const auto* source = config_.server_by_id(job.source_server_id);
      const auto* same_source = restored.server_by_id(job.source_server_id);
      if (!saved || !saved->cron_installed || saved->source_server_id != job.source_server_id ||
          !source || !same_source || server_address(*same_source) != server_address(*source)) {
        wxMessageBox(L"Эта копия не содержит действующее серверное расписание. Снимите его перед восстановлением.",
                     L"Восстановление профиля", wxOK | wxICON_WARNING, this);
        return;
      }
    }
    const auto summary = wxString::Format(L"VPS: %zu · группы: %zu · команды: %zu · связки: %zu\n"
                                         L"Задания бэкапа: %zu\nПеред заменой будет создана копия текущего профиля.\n"
                                         L"Открытые Shell и SFTP будут закрыты.",
                                         restored.servers.size(), restored.groups.size(), restored.commands.size(),
                                         restored.bundles.size(), restored.backup_jobs.size());
    const auto changes = describe_profile_changes(config_, restored);
    const auto details = wxString(L"Изменения относительно текущего профиля\n\n") +
        (changes.empty() ? wxString(L"Настройки и состав совпадают.") : wxString::FromUTF8(changes)) +
        L"\n\nСостав сохранённого профиля\n\n" + profile_inventory(restored);
    if (!ask_confirm(this, L"Предпросмотр восстановления", summary, L"Восстановить", false,
                     BtnIcon::Repeat, details)) return;

    SessionVault restored_vault;
    if (restored.has_vault) {
      const auto* current = vault_.meta();
      if (current && current->verifier == restored.vault.verifier && current->salt == restored.vault.salt &&
          current->iterations == restored.vault.iterations && current->kdf == restored.vault.kdf) {
        restored_vault = vault_;
      } else {
        wxPasswordEntryDialog password(this, L"Введите мастер-пароль, которым защищена выбранная копия.",
                                       L"Открыть копию профиля");
        if (password.ShowModal() != wxID_OK) return;
        if (!restored_vault.unlock(std::string(password.GetValue().utf8_string()), restored.vault)) {
          throw std::runtime_error("Пароль не подходит к выбранной копии.");
        }
      }
      unlock_secrets(restored, restored_vault);
    }
    if (!idle()) {
      throw std::runtime_error("Профиль занят. Дождитесь завершения операций и повторите восстановление.");
    }
    if (!persist()) throw std::runtime_error(config_save_error_);
    AppSettings forced;
    forced.backup_enabled = true;
    const auto backup = maybe_backup_config(config_path(), backups_dir(), forced, unix_now(),
                                           {0, std::numeric_limits<int>::max()});
    if (!backup.made) throw std::runtime_error("Не удалось создать копию текущего профиля: " + backup.error);
    restored.settings.last_backup = forced.last_backup;
    save_config(restored, restored_vault);

    set_workspace_mode(WorkspaceMode::Commands, false);
    stop_all_shells();
    for (auto& [id, slot] : shells_) if (slot.terminal) slot.terminal->Destroy();
    shells_.clear();
    shell_output_entries_.clear();
    active_output_entry_ = {};
    output_entry_ = {};
    output_->Clear();
    refresh_output_context(false);
    for (auto& [id, files] : files_windows_) if (files) files->Destroy();
    files_windows_.clear();
    for (auto& [id, window] : bundle_steps_windows_) if (window) window->Destroy();
    bundle_steps_windows_.clear();
    bundle_attempts_.clear();
    remote_cwd_.clear();
    quick_drafts_.clear();
    quick_server_id_.clear();
    quick_->ChangeValue(L"");
    reset_quick_history_nav();
    server_selection_required_ = false;
    server_search_->ChangeValue(L"");
    server_filter_.clear();
    server_archive_cb_->SetValue(false);
    show_archived_servers_ = false;
    servers_section_->SetLabel(L"VPS-серверы");
    if (second_workspace_) {
      if (desk_split_->IsSplit()) toggle_second_workspace();
      second_workspace_.reset();
      desk_secondary_host_->Destroy();
      desk_secondary_host_ = nullptr;
    }
    config_ = std::move(restored);
    vault_ = std::move(restored_vault);
    workspace_server_id_ = config_.settings.last_server_id;
    workspace_command_id_ = config_.settings.last_command_id;
    journal_->max_entries = config_.settings.journal_max_entries;
    if (master_pw_menu_item_) {
      master_pw_menu_item_->SetItemLabel(config_.has_vault ? L"Сменить мастер-пароль…" : L"Задать мастер-пароль…");
    }
    apply_ui_theme();
    rebuild_extra_tools();
    if (backup_panel_) backup_panel_->reload();
    if (health_) health_->reevaluate_cached();
    status_->SetLabel(L"Профиль восстановлен");
    wxMessageBox(L"Профиль восстановлен. Копия предыдущей версии: " + wxString(backup.path.filename().wstring()),
                 L"Восстановление профиля", wxOK | wxICON_INFORMATION, this);
  } catch (const std::exception& exc) {
    wxMessageBox(wxString::FromUTF8(exc.what()), L"Восстановление профиля", wxOK | wxICON_ERROR, this);
  }
}

void AppFrame::reveal_selected_server_password() {
  auto* s = selected_server();
  if (!s) return;
  if (s->password.empty()) {
    wxMessageBox(L"У этого VPS пароль не сохранён.", L"Пароль VPS", wxOK | wxICON_INFORMATION, this);
    return;
  }
  if (config_.has_vault) {
    if (!confirm_master_password(this, vault_, config_,
                                 L"Введите мастер-пароль, чтобы показать пароль VPS.")) {
      return;
    }
  } else {
    if (!confirm_windows_password(
            this, L"Подтвердите учётную запись Windows, чтобы показать пароль VPS.")) {
      return;
    }
  }
  show_revealed_password(this, wxString::FromUTF8("Пароль: " + s->name), s->password);
}

void AppFrame::show_servers_context_menu(long row) {
  if (row < 0 || row >= servers_->GetItemCount()) return;
  servers_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                          wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  auto* selected = selected_server();
  wxMenu menu;
  menu.Append(2001, L"Изменить");
  menu.Append(2002, L"Дублировать");
  menu.Append(2029, L"Экспорт…");
  if (selected && !selected->password.empty()) {
    menu.Append(2028, L"Показать пароль…");
  }
  menu.AppendSeparator();
  menu.Append(2003, L"Файлы");
  menu.Append(2004, L"Открыть консоль");
  menu.Append(2005, L"PuTTY");
  menu.Append(2006, L"WinSCP");
  menu.AppendSeparator();
  menu.Append(2007, L"Проверить связь");
  menu.Append(2009, L"Состояние VPS…");
  menu.Append(2017, L"Резервные копии VPS…");
  menu.AppendSeparator();
  menu.Append(2026, L"Вверх");
  menu.Append(2027, L"Вниз");
  menu.AppendSeparator();
  if (show_archived_servers_) {
    menu.Append(2025, L"Восстановить из архива");
    menu.Append(2008, L"Удалить навсегда");
  } else {
    menu.Append(2025, L"В архив");
    menu.Append(2008, L"Удалить навсегда");
  }
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { move_selected_server(-1); }, 2026);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { move_selected_server(1); }, 2027);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { reveal_selected_server_password(); }, 2028);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (s) export_config(s->id);
  }, 2029);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    auto providers =
        hosting_provider_choices(config_.settings.hosting_providers, config_.servers, s->provider);
    ServerDialog dlg(this, *s, wxString::FromUTF8("VPS: " + s->name), false, std::move(providers));
    dlg.setup_layout(&config_.settings, "server", false, [this] { persist(); });
    if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
      *s = dlg.result;
      remember_hosting_provider(config_.settings, s->provider);
      persist();
      if (health_) health_->reevaluate_cached();
      refresh_servers(s->id);
      if (health_panel_) health_panel_->reload();
    }
  }, 2001);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    std::vector<std::string> names;
    for (auto& x : config_.servers) names.push_back(x.name);
    auto clone = s->duplicate(copy_name(s->name, names));
    auto cmds = config_.commands_for(s->id);
    std::map<std::string, std::string> folder_map;
    for (const auto& f : config_.groups_for(s->id)) {
      auto nf = CommandGroup::make_new(clone.id, f.name);
      nf.working_dir = f.working_dir;
      folder_map[f.id] = nf.id;
      config_.groups.push_back(nf);
    }
    config_.servers.push_back(clone);
    std::map<std::string, std::string> cmd_map;
    for (auto& c : cmds) {
      auto d = c.duplicate("", clone.id);
      if (!c.group_id.empty() && folder_map.count(c.group_id)) {
        d.group_id = folder_map[c.group_id];
      } else {
        d.group_id.clear();
      }
      config_.commands.push_back(d);
      cmd_map[c.id] = d.id;
    }
    for (const auto& b : config_.bundles_for(s->id)) {
      auto nb = b;
      nb.id = new_uuid();
      nb.server_id = clone.id;
      std::vector<std::string> ids;
      for (const auto& cid : b.command_ids) {
        auto it = cmd_map.find(cid);
        if (it != cmd_map.end()) ids.push_back(it->second);
      }
      if (ids.empty()) continue;
      nb.command_ids = std::move(ids);
      config_.bundles.push_back(std::move(nb));
    }
    persist();
    refresh_servers(clone.id);
  }, 2002);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { set_workspace_mode(WorkspaceMode::Files); }, 2003);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_system_console(*s, config_.settings.ssh_path);
      status_->SetLabel(wxString::FromUTF8("Консоль открыта → " + s->name));
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"Консоль", wxOK | wxICON_ERROR, this);
    }
  }, 2004);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_putty_console(*s, config_.settings.putty_path);
      status_->SetLabel(wxString::FromUTF8("PuTTY открыт → " + s->name));
    } catch (const PuttyNotFoundError&) {
      const auto choice = ask_missing_tool(this, L"PuTTY");
      if (choice == MissingTool::Download) open_url(kPuttyDownloadUrl);
      else if (choice == MissingTool::Locate) {
        wxFileDialog dlg(this, L"putty.exe", L"", L"putty.exe", L"PuTTY|putty.exe", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
          config_.settings.putty_path = std::string(dlg.GetPath().utf8_string());
          persist();
          open_putty_console(*s, config_.settings.putty_path);
        }
      }
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"PuTTY", wxOK | wxICON_ERROR, this);
    }
  }, 2005);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    try {
      open_winscp(*s, config_.settings.winscp_path);
      status_->SetLabel(wxString::FromUTF8("WinSCP открыт → " + s->name));
    } catch (const WinSCPNotFoundError&) {
      const auto choice = ask_missing_tool(this, L"WinSCP");
      if (choice == MissingTool::Download) open_url(kWinscpDownloadUrl);
      else if (choice == MissingTool::Locate) {
        wxFileDialog dlg(this, L"WinSCP.exe", L"", L"WinSCP.exe", L"WinSCP|WinSCP.exe", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
          config_.settings.winscp_path = std::string(dlg.GetPath().utf8_string());
          persist();
          open_winscp(*s, config_.settings.winscp_path);
        }
      }
    } catch (const std::exception& exc) {
      wxMessageBox(wxString::FromUTF8(exc.what()), L"WinSCP", wxOK | wxICON_ERROR, this);
    }
  }, 2006);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (s) run_command(*s, "echo OK && hostname && whoami && pwd", 30, true, "Проверка " + s->name, "", "test");
  }, 2007);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { set_workspace_mode(WorkspaceMode::Health); }, 2009);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { set_workspace_mode(WorkspaceMode::Backup); }, 2017);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    const bool to_archive = !s->archived;
    if (to_archive) {
      if (!ask_confirm(this, L"Архив VPS",
                       L"Переместить «" + wxString::FromUTF8(s->name) +
                           L"» в архив?\nКоманды и настройки сохранятся.",
                       L"В архив", false))
        return;
      const auto name = s->name;
      s->archived = true;
      persist();
      refresh_servers();
      status_->SetLabel(wxString::FromUTF8("В архиве → " + name));
    } else {
      const auto id = s->id;
      const auto name = s->name;
      s->archived = false;
      persist();
      if (server_archive_cb_) {
        server_archive_cb_->SetValue(false);
        show_archived_servers_ = false;
        if (servers_section_) servers_section_->SetLabel(L"VPS-серверы");
      }
      refresh_servers(id);
      status_->SetLabel(wxString::FromUTF8("Восстановлен из архива → " + name));
    }
  }, 2025);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    const auto has_cron = std::any_of(config_.backup_jobs.begin(), config_.backup_jobs.end(),
                                    [s](const BackupJob& job) {
      return (job.source_server_id == s->id || job.dest_server_id == s->id) &&
             job.cron_installed;
    });
    if (backup_maintenance_busy() || has_cron) {
      wxMessageBox(L"Сначала завершите операцию с cron и снимите расписания связанных заданий.",
                   L"Удалить VPS", wxOK | wxICON_INFORMATION, this);
      return;
    }
    if (!ask_confirm(this, L"Удалить VPS",
                     L"Удалить «" + wxString::FromUTF8(s->name) +
                         L"» навсегда?\nКоманды, группы, связки и задания резерва этого VPS тоже удалятся.",
                     L"Удалить", false, BtnIcon::Trash))
      return;
    const auto id = s->id;
    const auto name = s->name;
    config_.erase_server(id);
    persist();
    refresh_servers();
    status_->SetLabel(wxString::FromUTF8("Удалён → " + name));
  }, 2008);
  show_themed_menu(this, &menu);
}

void AppFrame::show_commands_context_menu(long row) {
  if (row < 0 || row >= commands_->GetItemCount()) return;
  wxMenu menu;
  menu.Append(2010, L"Запустить\tF5");
  menu.AppendSeparator();
  menu.Append(2011, L"Изменить\tF2");
  menu.Append(2012, L"Дублировать");
  menu.Append(2013, L"Удалить");
  menu.AppendSeparator();
  menu.Append(2014, L"Переместить в группу…");
  menu.Append(2018, L"Копировать в группу…");
  menu.Append(2019, L"Копировать на VPS…");
  menu.Append(2024, L"Перенести на VPS…");
  menu.AppendSeparator();
  menu.Append(2015, L"Вверх");
  menu.Append(2016, L"Вниз");
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { request_saved_runs(); }, 2010);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* c = selected_command();
    if (!c) return;
    CommandDialog dlg(this, *c, config_, wxString::FromUTF8("Команда: " + c->name));
    dlg.setup_layout(&config_.settings, "command", true, [this] { persist(); });
    if (dlg.ShowModal() == wxID_OK && dlg.accepted) {
      *c = dlg.result;
      config_.settings.last_group_by_server[dlg.result.server_id] = dlg.result.group_id;
      persist();
      refresh_servers(dlg.result.server_id);
    }
  }, 2011);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* c = selected_command();
    if (!c) return;
    std::vector<std::string> names;
    for (auto& x : config_.commands_for(c->server_id)) names.push_back(x.name);
    auto clone = c->duplicate(copy_name(c->name, names));
    config_.commands.push_back(clone);
    persist();
    refresh_commands();
  }, 2012);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto sel = selected_commands();
    if (sel.empty()) return;
    wxString msg;
    if (sel.size() == 1) {
      msg = L"Удалить «" + wxString::FromUTF8(sel[0]->name) + L"»?";
    } else {
      msg = wxString::Format(L"Удалить выбранные команды (%d)?", static_cast<int>(sel.size()));
    }
    if (!ask_confirm(this, L"Удалить команду", msg, L"Удалить", false, BtnIcon::Trash)) return;
    std::vector<std::string> ids;
    ids.reserve(sel.size());
    for (auto* c : sel) ids.push_back(c->id);
    for (const auto& id : ids) config_.drop_command_from_bundles(id);
    config_.commands.erase(std::remove_if(config_.commands.begin(), config_.commands.end(),
                                          [&](const Command& x) {
                                            return std::find(ids.begin(), ids.end(), x.id) != ids.end();
                                          }),
                           config_.commands.end());
    persist();
    refresh_commands();
  }, 2013);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto sel = selected_commands();
    if (sel.empty()) {
      wxMessageBox(L"Выберите одну или несколько команд.", L"Переместить в группу");
      return;
    }
    auto* s = selected_server();
    if (!s) return;
    auto dest = pick_group_id(this, config_, s->id, L"Переместить в группу", L"Куда переместить выбранные команды?");
    if (!dest) return;
    const int moved = move_commands_to_group(config_, sel, s->id, *dest);
    if (moved == 0) {
      wxMessageBox(L"Выбранные команды уже в этой группе.", L"Переместить в группу");
      return;
    }
    config_.settings.last_group_by_server[s->id] = *dest;
    persist();
    rebuild_group_tabs();
    refresh_commands();
    status_->SetLabel(wxString::Format(L"Перемещено команд: %d", moved));
  }, 2014);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto sel = selected_commands();
    if (sel.empty()) {
      wxMessageBox(L"Выберите одну или несколько команд.", L"Копировать в группу");
      return;
    }
    auto* s = selected_server();
    if (!s) return;
    auto dest = pick_group_id(this, config_, s->id, L"Копировать в группу", L"Куда скопировать выбранные команды?");
    if (!dest) return;
    const int n = copy_commands_to_group(config_, sel, *dest);
    if (n <= 0) return;
    config_.settings.last_group_by_server[s->id] = *dest;
    persist();
    rebuild_group_tabs();
    refresh_commands();
    status_->SetLabel(wxString::Format(L"Скопировано команд: %d", n));
  }, 2018);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto sel = selected_commands();
    if (sel.empty()) {
      wxMessageBox(L"Выберите одну или несколько команд.", L"Копировать на VPS");
      return;
    }
    auto* s = selected_server();
    auto dest = pick_server_and_group(this, config_, s ? s->id : std::string{}, L"Копировать на VPS");
    if (!dest) return;
    const int n = copy_commands_to_vps(config_, sel, *dest);
    if (n <= 0) return;
    config_.settings.last_group_by_server[dest->server_id] = dest->group_id;
    persist();
    refresh_servers(dest->server_id);
    status_->SetLabel(wxString::Format(L"Скопировано на другой VPS: %d", n));
  }, 2019);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto sel = selected_commands();
    if (sel.empty()) {
      wxMessageBox(L"Выберите одну или несколько команд.", L"Перенести на VPS");
      return;
    }
    auto* s = selected_server();
    auto dest = pick_server_and_group(this, config_, s ? s->id : std::string{}, L"Перенести на VPS");
    if (!dest) return;
    if (!ask_confirm(this, L"Перенести на VPS",
                     wxString::Format(L"Перенести выбранные команды (%d) на другой VPS?\n"
                                      L"Из связок текущего VPS они будут убраны.",
                                      static_cast<int>(sel.size())),
                     L"Перенести", false))
      return;
    const int n = move_commands_to_vps(config_, sel, *dest);
    if (n <= 0) {
      wxMessageBox(L"Команды уже на этом VPS и в этой группе.", L"Перенести на VPS");
      return;
    }
    config_.settings.last_group_by_server[dest->server_id] = dest->group_id;
    persist();
    refresh_servers(dest->server_id);
    status_->SetLabel(wxString::Format(L"Перенесено на другой VPS: %d", n));
  }, 2024);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { move_selected_command(-1); }, 2015);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { move_selected_command(1); }, 2016);
  show_themed_menu(this, &menu);
}

void AppFrame::show_bundles_context_menu(long row) {
  if (row < 0 || row >= bundles_->GetItemCount()) return;
  bundles_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                         wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  wxMenu menu;
  menu.Append(2020, L"Запустить связку");
  menu.Append(2021, L"По шагам");
  menu.AppendSeparator();
  menu.Append(2022, L"Изменить");
  menu.Append(2025, L"Копировать на VPS…");
  menu.Append(2023, L"Удалить");
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { start_bundle(); }, 2020);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_bundle_steps(); }, 2021);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* s = selected_server();
    if (!s) return;
    auto* b = selected_bundle();
    if (!b) return;
    if (config_.commands_for(s->id).empty()) {
      wxMessageBox(L"Сначала добавьте хотя бы одну команду.", L"Связка");
      return;
    }
    BundleDialog dlg(this, *b, config_, wxString::FromUTF8("Связка: " + b->name));
    dlg.setup_layout(&config_.settings, "bundle", true, [this] { persist(); });
    if (dlg.ShowModal() != wxID_OK || !dlg.accepted) return;
    *b = dlg.result;
    persist();
    refresh_bundles();
  }, 2022);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* b = selected_bundle();
    if (!b) return;
    auto* s = selected_server();
    wxArrayString labels;
    std::vector<std::string> ids;
    for (const auto& srv : config_.servers) {
      if (srv.archived) continue;
      if (s && srv.id == s->id) continue;
      labels.Add(wxString::FromUTF8(srv.name.empty() ? srv.host : srv.name));
      ids.push_back(srv.id);
    }
    if (ids.empty()) {
      wxMessageBox(L"Нет другого VPS для копирования связки.", L"Связка");
      return;
    }
    const int n = wxGetSingleChoiceIndex(L"На какой VPS скопировать связку?", L"Копировать связку", labels, this);
    if (n < 0 || n >= static_cast<int>(ids.size())) return;
    std::string err;
    if (!copy_bundle_to_vps(config_, *b, ids[static_cast<std::size_t>(n)], &err)) {
      wxMessageBox(wxString::FromUTF8(err.empty() ? "Не удалось скопировать связку" : err), L"Связка");
      return;
    }
    persist();
    refresh_servers(ids[static_cast<std::size_t>(n)]);
    status_->SetLabel(L"Связка скопирована на другой VPS");
  }, 2025);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* b = selected_bundle();
    if (!b) return;
    if (!ask_confirm(this, L"Связка", L"Удалить связку «" + wxString::FromUTF8(b->name) + L"»?", L"Удалить",
                     false, BtnIcon::Trash))
      return;
    auto id = b->id;
    config_.bundles.erase(std::remove_if(config_.bundles.begin(), config_.bundles.end(),
                                         [&](const Bundle& x) { return x.id == id; }),
                          config_.bundles.end());
    persist();
    refresh_bundles();
  }, 2023);
  show_themed_menu(this, &menu);
}

void AppFrame::show_group_tab_context_menu(int tab_index) {
  if (tab_index < 0 || tab_index >= static_cast<int>(group_tab_ids_.size())) return;
  const std::string gid = group_tab_ids_[static_cast<std::size_t>(tab_index)];
  wxMenu menu;
  menu.Append(2030, L"Добавить группу");
  menu.AppendSeparator();
  menu.Append(2032, L"Каталог группы…");
  if (!gid.empty()) {
    menu.Append(2031, L"Переименовать");
    menu.Append(2033, L"Удалить группу");
  }
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { add_group(); }, 2030);
  menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { edit_group_folder(gid); }, 2032);
  if (!gid.empty()) {
    menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { rename_group(gid); }, 2031);
    menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { delete_group(gid); }, 2033);
  }
  show_themed_menu(this, &menu);
}

void AppFrame::show_sections_tab_context_menu(int tab_index, wxWindow* groups_page, wxWindow* bundles_page) {
  (void)groups_page;
  (void)bundles_page;
  wxMenu menu;
  if (tab_index == 0) {
    menu.Append(2040, L"Добавить группу");
    const std::string gid = current_group_id();
    menu.AppendSeparator();
    menu.Append(2042, L"Каталог группы…");
    if (!gid.empty()) {
      menu.Append(2041, L"Переименовать группу");
      menu.Append(2043, L"Удалить группу");
    }
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { add_group(); }, 2040);
    menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { edit_group_folder(gid); }, 2042);
    if (!gid.empty()) {
      menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { rename_group(gid); }, 2041);
      menu.Bind(wxEVT_MENU, [this, gid](wxCommandEvent&) { delete_group(gid); }, 2043);
    }
  } else if (tab_index == 1) {
    menu.Append(2050, L"Добавить связку");
    menu.Append(2051, L"Запустить связку");
    menu.Append(2052, L"По шагам");
    menu.Bind(wxEVT_MENU, [this, bundles_page](wxCommandEvent&) {
      (void)bundles_page;
      auto* s = selected_server();
      if (!s) {
        wxMessageBox(L"Сначала выберите или добавьте VPS.", L"Связка");
        return;
      }
      if (config_.commands_for(s->id).empty()) {
        wxMessageBox(L"Сначала добавьте хотя бы одну команду.", L"Связка");
        return;
      }
      Bundle src = Bundle::make_new(s->id);
      BundleDialog dlg(this, src, config_, L"Новая связка");
      dlg.setup_layout(&config_.settings, "bundle", true, [this] { persist(); });
      if (dlg.ShowModal() != wxID_OK || !dlg.accepted) return;
      config_.bundles.push_back(dlg.result);
      persist();
      refresh_bundles();
    }, 2050);
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { start_bundle(); }, 2051);
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_bundle_steps(); }, 2052);
  } else {
    return;
  }
  show_themed_menu(this, &menu);
}

}  // namespace fatty
