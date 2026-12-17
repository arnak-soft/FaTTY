#include "ui/about_dialog.hpp"

#include "app/quirks.hpp"
#include "core/util.hpp"
#include "ui/chrome.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <string>

#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace fatty {

AboutDialog::AboutDialog(wxWindow* parent, const std::string& version)
    : PositionedDialog(parent, L"О программе", wxSize(420, 280)), version_(version) {
  SetName(L"card-page");
  auto* body = new wxPanel(this);
  body->SetName(L"card-page");
  const int pad = FromDIP(16);

  auto* title = new wxStaticText(body, wxID_ANY, wxString::FromUTF8(std::string(kAppName)));
  title->SetFont(Theme::ui_section());
  title->SetForegroundColour(Theme::text());

  version_line_ = new wxStaticText(body, wxID_ANY, wxString::FromUTF8(version.empty() ? "?" : version));
  version_line_->SetName(L"muted");
  version_line_->SetForegroundColour(Theme::muted());
  version_line_->SetCursor(wxCursor(wxCURSOR_HAND));
  version_line_->SetToolTip(L"");

  auto* blurb = new wxStaticText(body, wxID_ANY, L"Запуск команд на VPS по SSH.\n\nСправка: F1");
  blurb->Wrap(FromDIP(360));

  reveal_ = new wxStaticText(body, wxID_ANY, L"");
  reveal_->SetFont(wxFont(9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL));
  reveal_->SetForegroundColour(Theme::accent());
  reveal_->Hide();
  reveal_->SetCursor(wxCursor(wxCURSOR_HAND));

  auto* ok = accent_button(body, L"Закрыть", BtnIcon::Check, wxID_OK);
  ok->SetDefault();
  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  btns->Add(ok);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(title, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(version_line_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(blurb, 0, wxEXPAND | wxALL, pad);
  root->Add(reveal_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  body->SetSizer(root);

  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  SetMinSize(FromDIP(wxSize(360, 220)));

  version_line_->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { on_version_click(); });
  reveal_->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
    if (revealed_ && e.ShiftDown()) open_catalog();
  });
  ok->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_OK); });

  apply_dark(this);
  polish_native_chrome(this);
  if (parent) CentreOnParent();
}

void AboutDialog::on_version_click() {
  if (revealed_) return;
  ++clicks_;
  if (clicks_ < 7) return;
  revealed_ = true;
  reveal_->SetLabel(wxString::FromUTF8(std::string(about_ascii_tty())));
  reveal_->Show();
  Layout();
  Fit();
}

void AboutDialog::open_catalog() {
  QuirkCatalogDialog dlg(this);
  dlg.ShowModal();
}

QuirkCatalogDialog::QuirkCatalogDialog(wxWindow* parent)
    : PositionedDialog(parent, L"…", wxSize(520, 420)) {
  SetName(L"card-page");
  auto* body = new wxPanel(this);
  body->SetName(L"card-page");
  const int pad = FromDIP(16);
  const int gap = FromDIP(8);

  auto* intro = new wxStaticText(body, wxID_ANY, L"Раз уж нашёл — смотри.");
  intro->SetName(L"muted");
  intro->SetForegroundColour(Theme::muted());

  auto* list = new wxBoxSizer(wxVERTICAL);
  for (const auto& item : quirk_catalog()) {
    auto* row = new wxPanel(body);
    auto* name = new wxStaticText(row, wxID_ANY, wxString::FromUTF8(std::string(item.title)));
    name->SetForegroundColour(Theme::text());
    auto* how = new wxStaticText(row, wxID_ANY, wxString::FromUTF8(std::string(item.how)));
    how->SetName(L"muted");
    how->SetForegroundColour(Theme::muted());
    how->Wrap(FromDIP(440));
    auto* rs = new wxBoxSizer(wxVERTICAL);
    rs->Add(name, 0, wxEXPAND);
    rs->Add(how, 0, wxEXPAND | wxTOP, FromDIP(2));
    row->SetSizer(rs);
    list->Add(row, 0, wxEXPAND | wxBOTTOM, gap);
  }

  auto* close = make_button(body, L"Закрыть", BtnIcon::Cancel, wxID_CANCEL);
  auto* footer = new wxBoxSizer(wxHORIZONTAL);
  footer->AddStretchSpacer();
  footer->Add(close);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(intro, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
  root->Add(list, 1, wxEXPAND | wxALL, pad);
  root->Add(footer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
  body->SetSizer(root);

  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  SetMinSize(FromDIP(wxSize(400, 320)));

  close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CANCEL); });
  apply_dark(this);
  polish_native_chrome(this);
  if (parent) CentreOnParent();
}

void show_about_dialog(wxWindow* parent, const std::string& version) {
  AboutDialog dlg(parent, version);
  dlg.ShowModal();
}

void show_quirk_catalog(wxWindow* parent) {
  QuirkCatalogDialog dlg(parent);
  dlg.ShowModal();
}

}  // namespace fatty
