#pragma once

#include "core/journal.hpp"
#include "ui/layout.hpp"

#include <wx/frame.h>
#include <wx/choice.h>
#include <wx/datectrl.h>
#include <wx/listctrl.h>
#include <wx/stattext.h>
#include <atomic>
#include <functional>
#include <memory>

namespace fatty {

class JournalWindow : public wxFrame {
 public:
  JournalWindow(wxWindow* parent, std::shared_ptr<Journal> journal,
                std::function<void(const JournalEntry&)> on_rerun, AppSettings* settings = nullptr,
                std::function<bool()> persist = {},
                std::function<bool(const JournalEntry&)> reveal = {},
                std::function<bool()> confirm_export = {});
  ~JournalWindow() override;
  void focus_entry(const std::string& id);

 private:
  void reload();
  bool select_entry(const std::string& id);
  void reload_preserving_selection();
  void delete_selected();
  void export_entries();
  void update_selection();
  void show_presets(wxWindow* anchor);
  void apply_preset(const JournalFilterPreset& preset);
  void save_presets(std::vector<JournalFilterPreset> presets);
  void show_command();
  std::vector<long> selected_rows() const;
  std::shared_ptr<Journal> journal_;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  std::function<void(const JournalEntry&)> on_rerun_;
  AppSettings* settings_{};
  std::function<bool()> persist_;
  std::function<bool(const JournalEntry&)> reveal_;
  std::function<bool()> confirm_export_;
  std::vector<JournalEntry> entries_;
  wxListCtrl* list_{};
  wxTextCtrl* detail_{};
  wxTextCtrl* filter_{};
  wxChoice* servers_filter_{};
  wxChoice* results_filter_{};
  wxChoice* period_{};
  wxDatePickerCtrl* from_{};
  wxDatePickerCtrl* to_{};
  wxSizer* dates_{};
  wxStaticText* period_hint_{};
  wxWindow* rerun_{};
  wxWindow* copy_{};
  wxWindow* delete_{};
  wxWindow* save_{};
  wxWindow* reveal_button_{};
  std::vector<std::string> server_keys_;
  int listener_id_ = 0;
};

}  // namespace fatty
