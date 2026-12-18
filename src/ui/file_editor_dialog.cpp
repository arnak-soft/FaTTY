#include "ui/file_editor_dialog.hpp"

#include "ui/chrome.hpp"
#include "ui/dialogs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/msgdlg.h>
#include <algorithm>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace fatty {

FileEditorDialog::FileEditorDialog(wxWindow* parent, const wxString& title, RemoteTextView view, Save save_file)
    : PositionedDialog(parent, title, wxSize(720, 560)), view_(std::move(view)), save_(std::move(save_file)) {
  SetName(L"card-page");
  auto* body = new wxPanel(this);
  body->SetName(L"card-page");
  text_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(view_.display_utf8), wxDefaultPosition, wxDefaultSize,
                         wxTE_MULTILINE | wxTE_RICH2 | wxTE_PROCESS_TAB | wxHSCROLL);
  style_text(text_, false);
  text_->SetFont(Theme::mono());
  text_->SetMinSize(FromDIP(wxSize(560, 360)));
  meta_ = new wxStaticText(body, wxID_ANY, L"");
  meta_->SetName(L"muted");
  meta_->SetForegroundColour(Theme::muted());

  auto* save = accent_button(body, L"Сохранить", BtnIcon::Save);
  auto* cancel = make_button(body, L"Закрыть", BtnIcon::Cancel);
  save_button_ = save;
  close_button_ = cancel;
  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->Add(meta_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
  btns->Add(save, 0, wxRIGHT, FromDIP(8));
  btns->Add(cancel, 0);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(text_, 1, wxEXPAND | wxALL, FromDIP(10));
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
  body->SetSizer(root);

  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);

  text_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
    dirty_ = true;
    update_meta();
  });
  save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { on_save(); });
  cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!confirm_discard()) return;
    EndModal(wxID_CANCEL);
  });
  Bind(wxEVT_CLOSE_WINDOW, &FileEditorDialog::on_close, this);
  Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
    if (e.ControlDown() && (e.GetKeyCode() == 'S' || e.GetKeyCode() == 's')) {
      on_save();
      return;
    }
    e.Skip();
  });

  update_meta();
  apply_theme(this);
  CentreOnParent();
}

void FileEditorDialog::update_meta() {
  wxString line = L"UTF-8 · ";
  line += wxString::FromUTF8(text_eol_label(view_.eol));
  if (saving_) line += L" · сохранение…";
  else if (dirty_) line += L" · не сохранено";
  meta_->SetLabel(line);
}

bool FileEditorDialog::confirm_discard() {
  if (!dirty_) return true;
  return ask_confirm(this, L"Редактор", L"Закрыть без сохранения?", L"Закрыть", false);
}

void FileEditorDialog::on_save() {
  if (saving_) return;
  const std::string normalized = normalize_editor_newlines(std::string(text_->GetValue().utf8_string()));
  const auto check = decode_remote_text(normalized);
  if (!check.ok) {
    wxMessageBox(wxString::FromUTF8(check.error.empty() ? "Текст нельзя сохранить как UTF-8." : check.error),
                 L"Редактор", wxOK | wxICON_WARNING, this);
    return;
  }
  auto result_bytes = encode_remote_text(normalized, view_.eol);
  const auto roundtrip = decode_remote_text(result_bytes);
  if (!roundtrip.ok || roundtrip.view.eol != view_.eol) {
    wxMessageBox(L"Не удалось подготовить файл с исходными переводами строк. Сохранение отменено.", L"Редактор",
                 wxOK | wxICON_WARNING, this);
    return;
  }
  saving_ = true;
  dirty_ = true;
  text_->SetEditable(false);
  save_button_->Disable();
  close_button_->Disable();
  update_meta();
  save_(*this, std::move(result_bytes), std::nullopt);
}

void FileEditorDialog::save_finished(const std::string& error, std::optional<RemoteTextComparison> conflict) {
  if (error.empty()) {
    dirty_ = false;
    EndModal(wxID_OK);
    return;
  }
  if (conflict) {
    wxDialog compare(this, wxID_ANY, L"Файл изменился на VPS", wxDefaultPosition,
                     FromDIP(wxSize(800, 490)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* body = new wxPanel(&compare);
    auto* versions = new wxBoxSizer(wxHORIZONTAL);
    const auto local_text = normalize_editor_newlines(std::string(text_->GetValue().utf8_string()));
    const auto add_version = [&](const wxString& title, const std::string& content) {
      auto* column = new wxBoxSizer(wxVERTICAL);
      column->Add(new wxStaticText(body, wxID_ANY, title), 0, wxBOTTOM, FromDIP(6));
      auto* text = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(content), wxDefaultPosition, wxDefaultSize,
                                  wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
      text->SetName(title);
      style_text(text, true);
      column->Add(text, 1, wxEXPAND);
      versions->Add(column, 1, wxEXPAND | wxALL, FromDIP(6));
      return text;
    };
    auto* remote_text = add_version(L"На VPS", conflict->server_text);
    auto* my_text = add_version(L"Мои правки", local_text);
    std::size_t common = 0;
    const auto limit = std::min(conflict->server_text.size(), local_text.size());
    while (common < limit && conflict->server_text[common] == local_text[common]) ++common;
    const auto line = std::count(local_text.begin(), local_text.begin() + static_cast<std::ptrdiff_t>(common), '\n');
    if (common < limit || conflict->server_text.size() != local_text.size()) {
      for (auto* control : {remote_text, my_text}) {
        if (const auto position = control->XYToPosition(0, static_cast<long>(line)); position >= 0) {
          control->ShowPosition(position);
        }
      }
    }
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->AddStretchSpacer();
    auto* replace = make_button(body, L"Записать мою версию", BtnIcon::Save);
    auto* cancel = make_button(body, L"Вернуться к правкам", BtnIcon::Cancel, wxID_CANCEL);
    cancel->SetDefault();
    buttons->Add(replace, 0, wxRIGHT, FromDIP(8));
    buttons->Add(cancel);
    auto* content = new wxBoxSizer(wxVERTICAL);
    content->Add(versions, 1, wxEXPAND | wxALL, FromDIP(6));
    content->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(12));
    body->SetSizer(content);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(body, 1, wxEXPAND);
    compare.SetSizer(outer);
    compare.SetMinSize(FromDIP(wxSize(620, 340)));
    compare.CentreOnParent();
    apply_theme(&compare);
    bind_escape_close(&compare);
    replace->Bind(wxEVT_BUTTON, [&compare](wxCommandEvent&) { compare.EndModal(wxID_OK); });
    cancel->SetFocus();
    if (compare.ShowModal() == wxID_OK) {
      save_(*this, encode_remote_text(local_text, view_.eol), std::move(conflict));
      return;
    }
  }
  saving_ = false;
  text_->SetEditable(true);
  save_button_->Enable();
  close_button_->Enable();
  update_meta();
  if (!conflict) wxMessageBox(wxString::FromUTF8(error), L"Файл не сохранён", wxOK | wxICON_ERROR, this);
  text_->SetFocus();
}

void FileEditorDialog::on_close(wxCloseEvent& e) {
  if (e.CanVeto() && (saving_ || !confirm_discard())) {
    e.Veto();
    return;
  }
  if (IsModal()) EndModal(wxID_CANCEL);
  else e.Skip();
}

}  // namespace fatty
