#include "ui/todo_dialog.hpp"

#include "app/quirks.hpp"
#include "core/util.hpp"
#include "ui/chrome.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>

namespace fatty {

TodoDialog::TodoDialog(wxWindow* parent, std::vector<TodoItem>& items, std::function<void()> persist)
    : PositionedDialog(parent, L"Задачи", wxSize(460, 480)), items_(items), persist_cb_(std::move(persist)) {
  SetName(L"card-page");
  auto* body = new wxPanel(this);
  body->SetName(L"card-page");
  const int pad = FromDIP(12);
  const int gap = FromDIP(8);

  auto* label = new wxStaticText(body, wxID_ANY, L"Новая запись");
  label->SetName(L"muted");
  label->SetForegroundColour(Theme::muted());

  input_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
  style_text(input_);
  input_->SetMaxLength(200);
  input_->SetHint(L"Проверить бэкап на prod-01");

  auto* add = accent_button(body, L"Добавить", BtnIcon::Plus);
  add->SetDefault();

  auto* compose = new wxBoxSizer(wxHORIZONTAL);
  compose->Add(input_, 1, wxEXPAND | wxRIGHT, gap);
  compose->Add(add, 0, wxALIGN_CENTER_VERTICAL);

  error_ = new wxStaticText(body, wxID_ANY, L"");
  error_->SetForegroundColour(Theme::err());
  error_->Hide();

  empty_ = new wxStaticText(body, wxID_ANY, L"Список пуст — добавьте первую задачу выше.");
  empty_->SetName(L"muted");
  empty_->SetForegroundColour(Theme::muted());

  list_ = new wxScrolledWindow(body, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxBORDER_NONE);
  list_->SetScrollRate(0, FromDIP(12));
  list_->SetMinSize(FromDIP(wxSize(320, 180)));

  count_ = new wxStaticText(body, wxID_ANY, L"");
  count_->SetName(L"muted");
  count_->SetForegroundColour(Theme::muted());

  auto* close = make_button(body, L"Закрыть", BtnIcon::Cancel, wxID_CANCEL);
  auto* footer = new wxBoxSizer(wxHORIZONTAL);
  footer->Add(count_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  footer->Add(close, 0);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(label, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(compose, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(error_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(empty_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(list_, 1, wxEXPAND | wxALL, pad);
  root->Add(footer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  body->SetSizer(root);

  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  SetMinSize(FromDIP(wxSize(360, 320)));

  add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_item(); });
  input_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { add_item(); });
  input_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { clear_error(); });
  close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CANCEL); });

  rebuild();
  apply_dark(this);
  polish_native_chrome(this);
  input_->SetFocus();
}

void TodoDialog::persist_now() {
  if (persist_cb_) persist_cb_();
}

void TodoDialog::clear_error() {
  if (!error_->IsShown()) return;
  error_->Hide();
  error_->SetLabel(L"");
  Layout();
}

void TodoDialog::update_count() {
  int open = 0;
  for (const auto& t : items_) {
    if (!t.done) ++open;
  }
  if (items_.empty()) {
    count_->SetLabel(L"");
  } else if (open == 0) {
    count_->SetLabel(L"Все выполнены");
  } else {
    count_->SetLabel(wxString::Format(L"Открыто: %d", open));
  }
}

void TodoDialog::rebuild() {
  list_->DestroyChildren();
  auto* sizer = new wxBoxSizer(wxVERTICAL);
  if (items_.empty()) {
    empty_->SetLabel(quirk_chance(3) ? wxString::FromUTF8(std::string(todo_empty_quirk_hint()))
                                     : wxString(L"Список пуст — добавьте первую задачу выше."));
    empty_->Show();
  } else {
    empty_->Hide();
  }

  const int gap = FromDIP(4);
  for (const auto& item : items_) {
    auto* row = new wxPanel(list_);

    auto* check = new ThemedCheckBox(row, wxID_ANY, wxString::FromUTF8(item.text));
    check->SetValue(item.done);

    auto* del = make_button(row, L"Удалить", BtnIcon::Trash);
    auto* row_sizer = new wxBoxSizer(wxHORIZONTAL);
    row_sizer->Add(check, 1, wxALIGN_CENTER_VERTICAL | wxALL, gap);
    row_sizer->Add(del, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    row->SetSizer(row_sizer);

    const std::string id = item.id;
    check->Bind(wxEVT_CHECKBOX, [this, id](wxCommandEvent& e) {
      set_done(id, e.IsChecked());
    });
    del->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) { remove_item(id); });

    sizer->Add(row, 0, wxEXPAND | wxBOTTOM, gap);
  }

  list_->SetSizer(sizer);
  list_->FitInside();
  list_->Layout();
  apply_dark(list_);
  polish_native_chrome(list_);
  update_count();
  Layout();
}

void TodoDialog::add_item() {
  auto text = clip(trim(input_->GetValue().utf8_string()), 200);
  if (text.empty()) {
    error_->SetLabel(L"Введите текст задачи.");
    error_->Show();
    Layout();
    input_->SetFocus();
    return;
  }
  clear_error();
  TodoItem item;
  item.id = new_uuid();
  item.text = std::move(text);
  item.done = false;
  items_.insert(items_.begin(), std::move(item));
  input_->Clear();
  persist_now();
  rebuild();
  input_->SetFocus();
}

void TodoDialog::remove_item(const std::string& id) {
  const auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const TodoItem& t) { return t.id == id; });
  if (it == items_.end()) return;
  items_.erase(it);
  persist_now();
  rebuild();
}

void TodoDialog::set_done(const std::string& id, bool done) {
  for (auto& t : items_) {
    if (t.id != id) continue;
    if (t.done == done) return;
    t.done = done;
    persist_now();
    rebuild();
    return;
  }
}

}  // namespace fatty
