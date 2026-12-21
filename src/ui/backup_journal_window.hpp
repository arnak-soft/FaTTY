#pragma once

#include "core/backup_journal.hpp"
#include "ui/layout.hpp"

#include <wx/frame.h>
#include <wx/listctrl.h>
#include <wx/textctrl.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fatty {

class RoundButton;

class BackupJournalWindow : public wxFrame {
 public:
  BackupJournalWindow(wxWindow* parent, std::shared_ptr<BackupJournal> journal,
                      AppSettings* settings = nullptr, std::function<void()> persist = {},
                      std::function<bool()> confirm_export = {});
  ~BackupJournalWindow() override;

 private:
  void reload();
  void delete_selected();
  void update_details();
  const BackupJournalEntry* selected() const;

  std::shared_ptr<BackupJournal> journal_;
  std::function<bool()> confirm_export_;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  std::vector<BackupJournalEntry> entries_;
  wxListCtrl* list_{};
  wxTextCtrl* detail_{};
  wxTextCtrl* filter_{};
  RoundButton* archive_action_{};
  RoundButton* verify_archive_{};
  void verify_local_archive();
  int listener_id_ = 0;
};

}  // namespace fatty
