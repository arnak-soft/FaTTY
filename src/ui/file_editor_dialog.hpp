#pragma once

#include "core/remote_text.hpp"
#include "ui/layout.hpp"

#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <functional>
#include <string>

namespace fatty {

class FileEditorDialog : public PositionedDialog {
 public:
  using Save = std::function<void(FileEditorDialog&, std::string, bool)>;

  FileEditorDialog(wxWindow* parent, const wxString& title, RemoteTextView view, Save save);
  void save_finished(const std::string& error, bool conflict);

 private:
  void update_meta();
  void on_save();
  void on_close(wxCloseEvent& e);
  bool confirm_discard();

  RemoteTextView view_;
  Save save_;
  wxTextCtrl* text_{};
  wxStaticText* meta_{};
  wxWindow* save_button_{};
  wxWindow* close_button_{};
  bool dirty_ = false;
  bool saving_ = false;
};

}  // namespace fatty
