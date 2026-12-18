#pragma once

#include "core/remote_text.hpp"
#include "ui/layout.hpp"

#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <functional>
#include <optional>
#include <string>

namespace fatty {

struct RemoteTextComparison {
  std::string server_text;
  long long mtime = 0;
  long long size = 0;
};

class FileEditorDialog : public PositionedDialog {
 public:
  using Save = std::function<void(FileEditorDialog&, std::string, std::optional<RemoteTextComparison>)>;

  FileEditorDialog(wxWindow* parent, const wxString& title, RemoteTextView view, Save save);
  void save_finished(const std::string& error, std::optional<RemoteTextComparison> conflict);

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
