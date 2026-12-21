#pragma once

#include "core/backup_journal.hpp"
#include "core/store.hpp"
#include "ui/backup_monitor.hpp"
#include "ui/chrome.hpp"

#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>

#include <atomic>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <utility>
#include <string>
#include <vector>

namespace fatty {

class BackupJournalWindow;

/// Панель заданий резервного копирования VPS (встраивается в главное окно).
class BackupWindow : public wxPanel {
 public:
  BackupWindow(wxWindow* parent, Config* config, BackupMonitor* monitor,
               std::shared_ptr<BackupJournal> journal, AppSettings* settings = nullptr,
               std::function<void()> persist = {}, std::string preferred_server_id = {},
               std::function<bool()> confirm_export = {});
  ~BackupWindow() override;
  void reload();
  bool maintenance_busy() const { return maintenance_busy_; }
  void append_log(const std::string& line);
  void set_preferred_server(const std::string& server_id);
  void focus_job(const std::string& job_id);
  const std::string& preferred_server() const { return preferred_server_id_; }

 private:
  void rebuild_list();
  void add_job();
  void edit_selected();
  void delete_selected();
  void duplicate_selected();
  void run_selected();
  void install_cron_selected();
  void uninstall_cron_selected();
  void open_journal();
  enum class CronAction { Install, Uninstall, Delete, ReadResult };
  void change_cron(const std::string& id, CronAction action);
  void erase_job(const std::string& id);
  void update_action_buttons();
  void update_next_run();
  void apply_cron_result(const std::string& id, const CronRunRecord& run);
  BackupJob* selected_job();
  std::pair<std::int64_t, std::optional<double>> last_archive_stats(const BackupJob& job);
  std::string default_source_server_id() const;

  Config* config_ = nullptr;
  BackupMonitor* monitor_ = nullptr;
  std::shared_ptr<BackupJournal> journal_;
  AppSettings* settings_ = nullptr;
  std::function<void()> persist_;
  std::function<bool()> confirm_export_;
  std::string preferred_server_id_;
  std::vector<std::string> row_job_ids_;
  std::map<std::pair<std::string, std::string>, std::pair<std::int64_t, double>> legacy_archive_stats_;
  bool legacy_stats_loaded_ = false;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  wxListCtrl* list_{};
  wxTextCtrl* log_{};
  wxStaticText* hint_{};
  wxStaticText* next_run_{};
  wxTimer next_run_timer_;
  ThemedCheckBox* show_all_cb_{};
  RoundButton* run_btn_{};
  RoundButton* edit_btn_{};
  RoundButton* delete_btn_{};
  wxStaticText* cron_status_{};
  wxStaticText* cron_result_hint_{};
  RoundButton* cron_retry_btn_{};
  RoundButton* cron_read_btn_{};
  std::optional<std::pair<std::string, CronAction>> cron_retry_;
  bool maintenance_busy_ = false;
  RoundButton* cron_btn_{};
  RoundButton* uncron_btn_{};
  BackupJournalWindow* journal_window_ = nullptr;
};

bool edit_backup_job_dialog(wxWindow* parent, BackupJob& job, Config& config, AppSettings* settings,
                            std::function<void()> persist);

}  // namespace fatty
