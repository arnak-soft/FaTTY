#pragma once

#include "core/store.hpp"
#include "ui/layout.hpp"

#include <functional>
#include <wx/stattext.h>
#include <wx/textctrl.h>

class wxScrolledWindow;

namespace fatty {

class TodoDialog : public PositionedDialog {
 public:
  TodoDialog(wxWindow* parent, std::vector<TodoItem>& items, std::function<void()> persist);

 private:
  void rebuild();
  void add_item();
  void remove_item(const std::string& id);
  void set_done(const std::string& id, bool done);
  void persist_now();
  void update_count();
  void clear_error();

  std::vector<TodoItem>& items_;
  std::function<void()> persist_cb_;
  wxTextCtrl* input_{};
  wxStaticText* error_{};
  wxStaticText* empty_{};
  wxStaticText* count_{};
  wxScrolledWindow* list_{};
};

}  // namespace fatty
