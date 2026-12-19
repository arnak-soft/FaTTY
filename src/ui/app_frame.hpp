#pragma once

#include "core/backup_journal.hpp"
#include "core/journal.hpp"
#include "core/store.hpp"
#include "core/vault.hpp"
#include "net/shell_session.hpp"
#include "net/ssh_session.hpp"
#include "ui/bundle_controller.hpp"
#include "ui/chrome.hpp"
#include "ui/backup_monitor.hpp"
#include "ui/health_monitor.hpp"
#include "ui/run_controller.hpp"
#include "ui/striped_list.hpp"
#include "ui/terminal_view.hpp"
#include "ui/workspace_mode.hpp"

#include <wx/button.h>
#include <wx/frame.h>
#include <wx/menu.h>
#include <wx/gauge.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace fatty {

class FilesWindow;
class JournalWindow;
class HelpWindow;
class HealthWindow;
class BackupWindow;
class BundleStepsWindow;

class AppFrame : public wxFrame {
 public:
  AppFrame(Config config, SessionVault vault);
  ~AppFrame() override;
  bool is_busy() const;
  bool files_busy() const;
  bool request_close_for_install();

 private:
  struct Profile {
    Config config;
    SessionVault vault;
  };
  AppFrame(std::shared_ptr<Profile> profile, AppFrame* owner, wxWindow* host);
  void handle_workspace_key(wxKeyEvent& event);
  void stop_workspace();
  void toggle_second_workspace();
  void set_compact_workspace(bool compact);
  void update_workspace_picker();
  void sync_peer_after_save();
  bool server_busy(const std::string& id) const;
  AppFrame* focused_workspace();
  void build_menu();
  void build_ui();
  void init_run_controllers();
  void init_health_monitor();
  void init_backup_monitor();
  void update_health_button();
  void show_fleet_summary(bool show);
  void refresh_fleet_summary();
  void ensure_mode_panels();
  void set_workspace_mode(WorkspaceMode mode, bool user_action = true);
  void update_workspace_mode_ui();
  void sync_mode_panels_to_server();
  void open_files_for_selected();
  void show_tools_menu();
  void ensure_shell_slot(const std::string& server_id);
  void activate_shell_for_selected();
  void stop_all_shells();
  TerminalView* active_terminal();
  void focus_workspace_terminal();
  ShellSession* active_shell();
  bool persist();
  void remember_primary_layout();
  void update_queue_button();
  void open_queue();
  void update_command_details();
  void set_console_collapsed(bool collapsed);
  void update_console_button();
  bool backup_maintenance_busy() const;
  void maybe_run_backup();
  void apply_ui_theme();
  void refresh_servers(const std::string& keep_id = {}, bool filter_changed = false);
  void refresh_server_health();
  void update_server_health_cell(long row, int column, const Server& server, const HealthThresholds& thresholds);
  void refresh_commands();
  void update_server_heading();
  void refresh_bundles();
  void rebuild_group_tabs();
  void setup_command_columns();
  void setup_server_columns();
  std::vector<std::string> command_column_ids() const;
  std::vector<std::string> server_column_ids() const;
  void sort_visible_commands(const std::string& by, bool toggle);
  void apply_command_view_sort(std::vector<Command>& group);
  void apply_command_sort_visual();
  void clear_command_sort();
  void attach_commands_page(int index);
  std::string current_group_id() const;
  Server* selected_server();
  Command* selected_command();
  std::vector<Command*> selected_commands();
  Bundle* selected_bundle();
  bool run_command(const Server& server, const std::string& command, int timeout, bool login_shell,
                   const std::string& title, const std::string& command_id, const std::string& kind,
                   std::function<void(int code, std::string status)> on_done = {},
                   std::string working_dir = {}, bool cd_before_run = false, std::string remote_shell = {});
  void request_saved_runs();
  void move_selected_command(int delta);
  void move_selected_server(int delta);
  void advance_command_selection();
  void start_bundle(const std::string& bundle_id_override = {});
  void open_bundle_steps();
  void retry_bundle_step(const std::string& bundle_id);
  void apply_server_appearance();
  void append_output(const std::string& text, const wxColour* colour = nullptr);
  void set_busy(bool busy);
  void update_cwd_label();
  void update_busy_indicator();
  void shell_connect();
  void shell_disconnect();
  void update_shell_ui();
  bool shell_takes_automation(const std::string& server_id = {}) const;
  void settle_shell_after_run();
  void show_journal(const std::string& entry_id = {});
  bool reveal_journal_command(const JournalEntry& entry);
  void refresh_output_context(bool shell);
  void show_help(const std::string& tab = {});
  void check_updates_interactive();
  void check_updates_async(bool interactive);
  void maybe_show_whats_new();
  void show_whats_new();
  void open_settings();
  void restore_columns();
  void refresh_result_colours();
  void maybe_notify_run_finished(const std::string& title, const std::string& detail, const std::string& status);
  void track_window_state();
  void flash_quirk_title();
  void note_successful_run(const std::string& status, const std::string& kind);
#ifdef __WXMSW__
  WXLRESULT MSWWindowProc(WXUINT message, WXWPARAM wParam, WXLPARAM lParam) override;
#endif
  std::string quick_history_key();
  void push_quick_history(const std::string& cmd);
  void reset_quick_history_nav();
  void sync_quick_draft();
  bool navigate_quick_history(int delta);
  void rebuild_extra_tools();
  void show_servers_context_menu(long row);
  void reveal_selected_server_password();
  void export_config(const std::string& preselect_server_id = {});
  void import_config();
  void restore_profile();
  void show_commands_context_menu(long row);
  void show_bundles_context_menu(long row);
  void show_group_tab_context_menu(int tab_index);
  void show_sections_tab_context_menu(int tab_index, wxWindow* groups_page, wxWindow* bundles_page);
  void edit_group_folder(const std::string& group_id);
  void add_group();
  void rename_group(const std::string& group_id);
  void delete_group(const std::string& group_id);

  std::shared_ptr<Profile> profile_;
  AppFrame* owner_{};
  wxWindow* workspace_host_{};
  Config& config_;
  SessionVault& vault_;
  std::shared_ptr<Journal> journal_;
  std::shared_ptr<BackupJournal> backup_journal_;
  std::shared_ptr<SSHSession> session_;
  std::unique_ptr<RunController> runs_;
  std::unique_ptr<BundleController> bundle_run_;
  std::shared_ptr<HealthMonitor> health_;
  std::shared_ptr<BackupMonitor> backups_;
  std::unique_ptr<AppFrame> second_workspace_;
  std::map<std::string, std::string> remote_cwd_;
  std::map<std::string, CommandRunStats> command_stats_;
  std::map<std::string, CommandRunStats> bundle_stats_;
  std::map<std::string, int> server_usage_;
  std::map<std::string, BundleAttempt> bundle_attempts_;
  bool busy_ = false;
  std::string busy_server_id_;
  bool closing_for_install_ = false;
  bool restoring_ = true;
  bool updating_groups_ = false;
  bool checking_updates_ = false;
  bool window_maximized_ = false;
  std::string normal_geometry_;
  std::string server_filter_;
  bool server_selection_required_ = false;
  std::string config_save_error_;
  bool show_archived_servers_ = false;
  std::string busy_label_;
  std::string command_sort_by_;
  bool command_sort_asc_ = true;
  // Сортировка списка — только показ. Эти id говорят, для какой группы она включена.
  std::string command_sort_server_id_;
  std::string command_sort_group_id_;
  std::vector<std::string> visible_command_ids_;
  std::vector<std::string> visible_server_ids_;
  std::chrono::steady_clock::time_point run_start_{};
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  std::shared_ptr<std::atomic<bool>> worker_running_ = std::make_shared<std::atomic<bool>>(false);

  wxPanel* workspace_panel_{};
  wxSplitterWindow* desk_split_{};
  wxPanel* desk_primary_{};
  wxPanel* desk_secondary_host_{};
  wxSplitterWindow* vsplit_{};
  wxSplitterWindow* hsplit_{};
  wxWindow* server_sidebar_{};
  ThemedChoice* workspace_server_picker_{};
  RoundButton* second_workspace_btn_{};
  bool compact_workspace_ = false;
  bool peer_refresh_queued_ = false;
  int normal_sidebar_sash_ = 0;
  int console_sash_ = 0;
  std::string workspace_server_id_;
  std::string workspace_command_id_;
  std::vector<std::string> workspace_picker_ids_;
  wxTextCtrl* server_search_{};
  ThemedCheckBox* server_archive_cb_{};
  wxStaticText* servers_section_{};
  StripedListCtrl* servers_{};
  wxPanel* workspace_{};
  wxPanel* server_header_{};
  wxSizer* mode_nav_{};
  wxScrolledWindow* fleet_panel_{};
  RoundButton* fleet_btn_{};
  struct FleetIssue {
    std::string server_id;
    std::string title;
    std::string details;
    HealthLevel level;
    std::string backup_job_id;
    bool operator==(const FleetIssue&) const = default;
  };
  std::vector<FleetIssue> fleet_issues_;
  int fleet_server_count_ = -1;
  wxStaticText* server_heading_{};
  wxStaticText* server_meta_{};
  WorkspaceMode workspace_mode_ = WorkspaceMode::Commands;
  std::vector<RoundButton*> mode_btns_;
  wxPanel* mode_stack_{};
  wxPanel* commands_workspace_{};
  wxPanel* files_host_{};
  wxBoxSizer* files_host_sz_{};
  RoundedNotebook* groups_nb_{};
  RoundedNotebook* command_sections_{};
  StripedListCtrl* commands_{};
  StripedListCtrl* bundles_{};
  std::vector<std::string> group_tab_ids_;
  RoundedNotebook* bottom_nb_{};
  wxPanel* bottom_panel_{};
  RoundButton* console_btn_{};
  bool console_unread_ = false;
  std::function<void()> refresh_queue_view_;
  wxTextCtrl* output_{};
  wxPanel* shell_stack_{};
  wxBoxSizer* shell_stack_sz_{};
  TerminalView* terminal_{};  // активный терминал выбранного VPS
  RoundButton* shell_connect_btn_{};
  RoundButton* shell_disconnect_btn_{};
  ThemedCheckBox* shell_automation_cb_{};
  ThemedMenuBar* menu_bar_{};
  wxMenuItem* master_pw_menu_item_{};
  wxStaticText* shell_status_{};
  struct VpsShell {
    std::unique_ptr<ShellSession> session;
    TerminalView* terminal = nullptr;
  };
  std::map<std::string, VpsShell> shells_;
  std::string shell_active_id_;
  // Сессионный флаг: при каждом запуске FaTTY снова включается.
  bool session_automation_to_shell_ = true;
  wxTextCtrl* quick_{};
  /// −1 — черновик в поле; иначе индекс в векторе истории (0 = самая старая).
  int quick_hist_pos_ = -1;
  std::string quick_draft_;
  std::string quick_server_id_;
  std::map<std::string, std::string> quick_drafts_;
  JournalEntry active_output_entry_;
  JournalEntry output_entry_;
  std::map<std::string, JournalEntry> shell_output_entries_;
  wxStaticText* output_context_{};
  wxStaticText* shell_context_{};
  RoundButton* output_details_{};
  RoundButton* shell_details_{};
  wxStaticText* cwd_label_{};
  RoundButton* cwd_reset_{};
  RoundButton* run_btn_{};
  RoundButton* stop_btn_{};
  RoundButton* bundles_stop_btn_{};
  wxGauge* busy_gauge_{};
  wxTimer busy_timer_;
  wxTimer result_fade_timer_;
  std::vector<wxWindow*> busy_disable_;
  std::vector<wxWindow*> extra_tool_btns_;
  wxWindow* extra_tools_parent_{};
  wxSizer* extra_tools_sizer_{};
  wxStaticText* status_{};
  std::map<std::string, FilesWindow*> files_windows_;
  JournalWindow* journal_window_ = nullptr;
  HealthWindow* health_panel_ = nullptr;
  BackupWindow* backup_panel_ = nullptr;
  HelpWindow* help_window_ = nullptr;
  std::map<std::string, BundleStepsWindow*> bundle_steps_windows_;
  RoundButton* health_btn_ = nullptr;
  wxStaticText* health_alert_count_{};
  wxStaticText* config_save_notice_{};
  RoundButton* config_retry_btn_{};
  RoundButton* queue_btn_{};
  RoundButton* quick_run_btn_{};
  RoundButton* add_command_btn_{};
  RoundButton* presets_btn_{};
  wxTextCtrl* command_details_{};
  wxTextCtrl* command_search_{};
  ThemedCheckBox* search_all_groups_{};
  RoundButton* bundle_run_btn_{};
  wxTimer title_quirk_timer_;
  std::string title_before_quirk_;
};

}  // namespace fatty
