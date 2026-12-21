#include "ui/dialogs.hpp"

#include "core/dpapi.hpp"
#include "core/lockout.hpp"
#include "core/util.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <sstream>
#include <string_view>
#include <wx/checkbox.h>
#include <wx/clipbrd.h>
#include <wx/datectrl.h>
#include <wx/datetime.h>
#include <wx/dcclient.h>
#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/textdlg.h>
#include <wx/weakref.h>

#ifdef __WXMSW__
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fatty {
namespace {

wxTextCtrl* labeled_entry(wxWindow* parent, wxFlexGridSizer* grid, const wxString& label, const wxString& value,
                          long style = 0) {
  grid->Add(new wxStaticText(parent, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
  auto* e = new wxTextCtrl(parent, wxID_ANY, value, wxDefaultPosition, wxDefaultSize, style);
  style_text(e);
  grid->Add(e, 1, wxEXPAND);
  return e;
}

/// `YYYY-MM-DD` / `YYYYMMDD` → дата; иначе invalid (пусто в календаре).
wxDateTime parse_created_at_date(std::string_view raw) {
  std::string d = trim(raw);
  if (d.size() == 8 && d.find('-') == std::string::npos) {
    d = d.substr(0, 4) + "-" + d.substr(4, 2) + "-" + d.substr(6, 2);
  }
  int y = 0;
  int m = 0;
  int day = 0;
  if (d.size() != 10 || d[4] != '-' || d[7] != '-' || !parse_int(d.substr(0, 4), y) ||
      !parse_int(d.substr(5, 2), m) || !parse_int(d.substr(8, 2), day) || y < 1990 || y > 2100 || m < 1 ||
      m > 12 || day < 1 || day > 31) {
    return {};
  }
  wxDateTime dt(day, static_cast<wxDateTime::Month>(m - 1), y);
  return dt.IsValid() ? dt : wxDateTime{};
}

std::string format_created_at_date(const wxDateTime& dt) {
  if (!dt.IsValid()) return {};
  return wxString::Format(L"%04d-%02d-%02d", dt.GetYear(), static_cast<int>(dt.GetMonth()) + 1, dt.GetDay())
      .utf8_string();
}

wxPanel* make_colour_swatch(wxWindow* parent, int width_dip = 28, int height_dip = 22) {
  auto* panel = new wxPanel(parent, wxID_ANY, wxDefaultPosition, parent->FromDIP(wxSize(width_dip, height_dip)));
  panel->SetBackgroundStyle(wxBG_STYLE_PAINT);
  panel->Bind(wxEVT_PAINT, [panel, parent](wxPaintEvent&) {
    wxPaintDC dc(panel);
    dc.SetPen(wxPen(Theme::border()));
    dc.SetBrush(wxBrush(panel->GetBackgroundColour()));
    const wxSize sz = panel->GetClientSize();
    dc.DrawRoundedRectangle(0, 0, sz.x, sz.y, parent->FromDIP(3));
  });
  return panel;
}

void paint_colour_swatch(wxPanel* panel, const std::string& hex) {
  if (!panel) return;
  wxColour c;
  panel->SetBackgroundColour(parse_hex_colour(hex, c) ? c : Theme::btn());
  panel->Refresh();
}

class ColourPickDialog : public wxDialog {
 public:
  ColourPickDialog(wxWindow* parent, const std::string& dark, const std::string& light)
      : wxDialog(parent, wxID_ANY, L"Цвет VPS", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE),
        dark_(dark),
        light_(light) {
    bind_escape_close(this);
    auto* body = new wxPanel(this);
    auto* intro = new wxStaticText(body, wxID_ANY, L"Выберите оттенок — для тёмной и светлой темы подставится пара.");
    intro->SetName(L"muted");
    intro->SetForegroundColour(Theme::muted());
    intro->Wrap(FromDIP(420));

    auto* grid = new wxFlexGridSizer(0, 7, FromDIP(8), FromDIP(8));
    std::size_t n = 0;
    const auto* palette = server_ui_colour_palette(n);
    selected_ = -1;
    for (std::size_t i = 0; i < n; ++i) {
      const auto& pair = palette[i];
      if (colours_match(dark_, pair.dark) && colours_match(light_, pair.light)) {
        selected_ = static_cast<int>(i);
      }
      auto* cell = new wxPanel(body, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(44, 44)));
      cell->SetBackgroundStyle(wxBG_STYLE_PAINT);
      cell->SetCursor(wxCursor(wxCURSOR_HAND));
      cell->SetToolTip(wxString::FromUTF8(pair.name));
      const int idx = static_cast<int>(i);
      cell->Bind(wxEVT_PAINT, [this, cell, idx, pair](wxPaintEvent&) {
        wxPaintDC dc(cell);
        const wxSize sz = cell->GetClientSize();
        const int radius = FromDIP(6);
        wxColour dark_c;
        wxColour light_c;
        parse_hex_colour(pair.dark, dark_c);
        parse_hex_colour(pair.light, light_c);
        if (!dark_c.IsOk()) dark_c = Theme::btn();
        if (!light_c.IsOk()) light_c = Theme::btn();
        // Левая половина — тёмная тема, правая — светлая.
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(dark_c));
        dc.DrawRectangle(0, 0, sz.x / 2 + 1, sz.y);
        dc.SetBrush(wxBrush(light_c));
        dc.DrawRectangle(sz.x / 2, 0, sz.x - sz.x / 2, sz.y);
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.SetPen(wxPen(selected_ == idx ? Theme::accent() : Theme::border(), selected_ == idx ? FromDIP(2) : 1));
        dc.DrawRoundedRectangle(0, 0, sz.x, sz.y, radius);
      });
      cell->Bind(wxEVT_LEFT_DOWN, [this, idx, pair](wxMouseEvent&) {
        selected_ = idx;
        dark_ = pair.dark;
        light_ = pair.light;
        hex_->ChangeValue(wxString::FromUTF8(theme_is_dark() ? dark_ : light_));
        for (auto* c : cells_) c->Refresh();
      });
      cell->Bind(wxEVT_LEFT_DCLICK, [this, idx, pair](wxMouseEvent&) {
        selected_ = idx;
        dark_ = pair.dark;
        light_ = pair.light;
        EndModal(wxID_OK);
      });
      cells_.push_back(cell);
      grid->Add(cell, 0);
    }

    auto* hex_row = new wxBoxSizer(wxHORIZONTAL);
    hex_row->Add(new wxStaticText(body, wxID_ANY, L"Свой (#RRGGBB)"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    hex_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(theme_is_dark() ? dark_ : light_));
    style_text(hex_);
    hex_row->Add(hex_, 1, wxEXPAND);
    auto* hex_hint = new wxStaticText(body, wxID_ANY, L"Один цвет для обеих тем, если нет пары из палитры.");
    hex_hint->SetName(L"muted");
    hex_hint->SetForegroundColour(Theme::muted());
    hex_hint->Wrap(FromDIP(420));

    auto* btns = new wxBoxSizer(wxHORIZONTAL);
    btns->AddStretchSpacer();
    auto* ok = accent_button(body, L"Выбрать", BtnIcon::Check);
    auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
    ok->SetDefault();
    btns->Add(ok, 0, wxRIGHT, 8);
    btns->Add(cancel);

    auto* root = new wxBoxSizer(wxVERTICAL);
    root->Add(intro, 0, wxEXPAND | wxALL, 16);
    root->Add(grid, 0, wxLEFT | wxRIGHT | wxBOTTOM, 16);
    root->Add(hex_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
    root->Add(hex_hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
    root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
    body->SetSizer(root);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(body, 1, wxEXPAND);
    SetSizer(outer);
    apply_dark(this);
    outer->SetSizeHints(this);
    if (parent) CentreOnParent();

    ok->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
      if (!apply_hex_if_custom()) return;
      EndModal(wxID_OK);
    });
  }

  std::string dark() const { return dark_; }
  std::string light() const { return light_; }

 private:
  static bool colours_match(std::string_view a, std::string_view b) {
    wxColour ca;
    wxColour cb;
    if (!parse_hex_colour(a, ca) || !parse_hex_colour(b, cb)) return false;
    return ca.Red() == cb.Red() && ca.Green() == cb.Green() && ca.Blue() == cb.Blue();
  }

  bool apply_hex_if_custom() {
    const auto typed = trim(std::string(hex_->GetValue().utf8_string()));
    if (typed.empty()) {
      if (dark_.empty() && light_.empty()) {
        wxMessageBox(L"Выберите цвет из палитры или введите #RRGGBB.", L"Цвет VPS", wxOK | wxICON_INFORMATION,
                     this);
        return false;
      }
      return true;
    }
    wxColour c;
    if (!parse_hex_colour(typed, c)) {
      wxMessageBox(L"Некорректный цвет. Пример: #2DD4BF", L"Цвет VPS", wxOK | wxICON_WARNING, this);
      return false;
    }
    const auto hex = colour_to_hex(c);
    std::size_t n = 0;
    const auto* palette = server_ui_colour_palette(n);
    for (std::size_t i = 0; i < n; ++i) {
      const auto& pair = palette[i];
      if (colours_match(hex, pair.dark) || colours_match(hex, pair.light)) {
        dark_ = pair.dark;
        light_ = pair.light;
        selected_ = static_cast<int>(i);
        return true;
      }
    }
    dark_ = hex;
    light_ = hex;
    selected_ = -1;
    return true;
  }

  std::string dark_;
  std::string light_;
  int selected_ = -1;
  wxTextCtrl* hex_{};
  std::vector<wxPanel*> cells_;
};

}  // namespace

bool pick_server_ui_colour(wxWindow* parent, std::string& dark, std::string& light) {
  ColourPickDialog dlg(parent, dark, light);
  if (dlg.ShowModal() != wxID_OK) return false;
  dark = dlg.dark();
  light = dlg.light();
  return true;
}

ServerDialog::ServerDialog(wxWindow* parent, const Server& server, const wxString& title, bool is_new,
                           std::vector<std::string> provider_choices)
    : PositionedDialog(parent, title, wxSize(560, 420)),
      server_(server),
      is_new_(is_new),
      provider_choices_(std::move(provider_choices)) {
  stored_password_ = is_new ? "" : server.password;
  ui_colour_dark_ = server.ui_colour_dark;
  ui_colour_light_ = server.ui_colour_light;
  auto* body = new wxPanel(this);
  auto* grid = new wxFlexGridSizer(0, 2, 8, 8);
  grid->AddGrowableCol(1);
  name_ = labeled_entry(body, grid, L"Имя", wxString::FromUTF8(server.name));
  host_ = labeled_entry(body, grid, L"Хост / IP", wxString::FromUTF8(server.host));
  port_ = labeled_entry(body, grid, L"Порт", wxString::FromUTF8(std::to_string(server.port ? server.port : 22)));
  user_ = labeled_entry(body, grid, L"Логин", wxString::FromUTF8(server.username));
  grid->Add(new wxStaticText(body, wxID_ANY, L"Пароль"), 0, wxALIGN_CENTER_VERTICAL);
  auto* pwrow = new wxBoxSizer(wxHORIZONTAL);
  password_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
  style_text(password_);
  pwrow->Add(password_, 1, wxEXPAND);
  show_pw_ = new ThemedCheckBox(body, wxID_ANY, L"показать");
  pwrow->Add(show_pw_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
  grid->Add(pwrow, 1, wxEXPAND);
  wxString note;
  if (is_new) {
    note = L"После сохранения поле очистится. Показать снова — правый клик по VPS (мастер-пароль).";
  } else if (!stored_password_.empty()) {
    note = L"Пароль сохранён. Поле пустое — не менять. Показать — правый клик по VPS.";
  } else {
    note = L"Пароль не задан. После сохранения показать можно через правый клик по VPS.";
  }
  grid->Add(new wxStaticText(body, wxID_ANY, L""), 0);
  auto* note_l = new wxStaticText(body, wxID_ANY, note);
  note_l->SetName(L"muted");
  note_l->SetForegroundColour(Theme::muted());
  grid->Add(note_l, 1, wxEXPAND);
  if (!stored_password_.empty()) {
    grid->Add(new wxStaticText(body, wxID_ANY, L""), 0);
    clear_pw_ = new ThemedCheckBox(body, wxID_ANY, L"Удалить сохранённый пароль");
    grid->Add(clear_pw_, 1);
  }
  grid->Add(new wxStaticText(body, wxID_ANY, L"SSH-ключ"), 0, wxALIGN_CENTER_VERTICAL);
  auto* keyrow = new wxBoxSizer(wxHORIZONTAL);
  key_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(server.key_path));
  style_text(key_);
  auto* browse = make_button(body, L"Обзор…", BtnIcon::Folder);
  keyrow->Add(key_, 1, wxEXPAND);
  keyrow->Add(browse, 0, wxLEFT, 8);
  grid->Add(keyrow, 1, wxEXPAND);
  grid->Add(new wxStaticText(body, wxID_ANY, L"Окружение"), 0, wxALIGN_CENTER_VERTICAL);
  environment_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
      wxArrayString{L"Не указано", L"Тест", L"Продакшен"});
  environment_->SetSelection(static_cast<int>(server.environment));
  grid->Add(environment_, 0, wxEXPAND);

  auto* extra_body = new wxScrolledWindow(body, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(-1, 260)),
                                         wxVSCROLL | wxBORDER_NONE);
  extra_body->SetScrollRate(0, FromDIP(12));
  extra_body->SetMinSize(FromDIP(wxSize(-1, 260)));
  auto* extra_grid = new wxFlexGridSizer(0, 2, 8, 8);
  extra_grid->AddGrowableCol(1);
  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Shell по умолчанию"), 0, wxALIGN_CENTER_VERTICAL);
  shell_ = new ThemedChoice(extra_body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxArrayString{L"bash", L"sh"});
  shell_->SetSelection(normalize_remote_shell(server.remote_shell) == "sh" ? 1 : 0);
  extra_grid->Add(shell_, 0, wxEXPAND);
  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L""), 0);
  health_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Учитывать в окне «Состояние VPS»");
  health_->SetValue(server.health_enabled);
  extra_grid->Add(health_, 1, wxEXPAND);

  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Провайдер"), 0, wxALIGN_CENTER_VERTICAL);
  auto* provider_row = new wxBoxSizer(wxHORIZONTAL);
  provider_ = new wxTextCtrl(extra_body, wxID_ANY, wxString::FromUTF8(server.provider));
  style_text(provider_);
  provider_->SetHint(L"Например, Hetzner");
  auto* provider_list = make_button(extra_body, L"Список…", BtnIcon::List);
  provider_row->Add(provider_, 1, wxEXPAND | wxRIGHT, 8);
  provider_row->Add(provider_list, 0);
  extra_grid->Add(provider_row, 1, wxEXPAND);
  provider_list->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { pick_provider_from_list(); });

  {
    extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Создана"), 0, wxALIGN_CENTER_VERTICAL);
    wxDateTime initial = parse_created_at_date(server.created_at);
    if (!initial.IsValid()) {
      // Новая запись — сегодня; старые без даты оставляем пустыми (можно выбрать в календаре).
      if (is_new) initial = parse_created_at_date(today_date_string());
    }
    created_at_ =
        new wxDatePickerCtrl(extra_body, wxID_ANY, initial.IsValid() ? initial : wxDefaultDateTime,
                             wxDefaultPosition, wxDefaultSize,
                             wxDP_DROPDOWN | wxDP_SHOWCENTURY | wxDP_ALLOWNONE);
    if (!initial.IsValid()) created_at_->SetValue(wxDefaultDateTime);
    created_at_->SetToolTip(L"Дата создания записи о VPS");
    extra_grid->Add(created_at_, 0, wxEXPAND);
  }

  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Заметка"), 0, wxALIGN_TOP);
  notes_ = new wxTextCtrl(extra_body, wxID_ANY, wxString::FromUTF8(server.notes), wxDefaultPosition,
                          FromDIP(wxSize(-1, 72)), wxTE_MULTILINE);
  style_text(notes_);
  notes_->SetHint(L"Для себя: зачем этот VPS, проект, доступы…");
  extra_grid->Add(notes_, 1, wxEXPAND);

  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Цвет"), 0, wxALIGN_CENTER_VERTICAL);
  auto* colour_row = new wxBoxSizer(wxHORIZONTAL);
  colour_swatch_dark_ = make_colour_swatch(extra_body, 28, 22);
  colour_swatch_light_ = make_colour_swatch(extra_body, 28, 22);
  colour_swatch_dark_->SetToolTip(L"Тёмная тема");
  colour_swatch_light_->SetToolTip(L"Светлая тема");
  auto* pick_colour = make_button(extra_body, L"Палитра…", BtnIcon::None);
  auto* clear_colour = make_button(extra_body, L"Сбросить", BtnIcon::Cancel);
  colour_row->Add(colour_swatch_dark_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
  colour_row->Add(colour_swatch_light_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  colour_row->Add(pick_colour, 0, wxRIGHT, 8);
  colour_row->Add(clear_colour, 0);
  extra_grid->Add(colour_row, 1, wxEXPAND);
  pick_colour->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { open_colour_picker(); });
  clear_colour->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    ui_colour_dark_.clear();
    ui_colour_light_.clear();
    refresh_colour_swatches();
  });
  refresh_colour_swatches();

  extra_grid->Add(new wxStaticText(extra_body, wxID_ANY, L"Шрифт списков"), 0, wxALIGN_CENTER_VERTICAL);
  auto* font_row = new wxBoxSizer(wxHORIZONTAL);
  wxArrayString faces;
  faces.Add(L"По умолчанию");
  faces.Add(L"Segoe UI");
  faces.Add(L"Calibri");
  faces.Add(L"Tahoma");
  faces.Add(L"Arial");
  faces.Add(L"Consolas");
  faces.Add(L"Cascadia Mono");
  font_face_ = new ThemedChoice(extra_body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, faces);
  {
    int sel = 0;
    if (!server.ui_font.empty()) {
      const wxString want = wxString::FromUTF8(server.ui_font);
      for (unsigned i = 1; i < faces.size(); ++i) {
        if (faces[i].CmpNoCase(want) == 0) {
          sel = static_cast<int>(i);
          break;
        }
      }
      if (sel == 0) {
        font_face_->Append(want);
        sel = font_face_->GetCount() - 1;
      }
    }
    font_face_->SetSelection(sel);
  }
  font_pt_ = new wxTextCtrl(extra_body, wxID_ANY,
                            server.ui_font_pt > 0 ? std::to_wstring(server.ui_font_pt) : L"",
                            wxDefaultPosition, FromDIP(wxSize(48, -1)));
  style_text(font_pt_);
  font_row->Add(font_face_, 1, wxEXPAND | wxRIGHT, 8);
  font_row->Add(new wxStaticText(extra_body, wxID_ANY, L"pt"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
  font_row->Add(font_pt_, 0);
  extra_grid->Add(font_row, 1, wxEXPAND);

  auto* ignore_label = new wxStaticText(extra_body, wxID_ANY, L"Не учитывать в статусе (цифры в деталях остаются):");
  ignore_label->SetName(L"muted");
  ignore_label->SetForegroundColour(Theme::muted());
  ignore_ssh_ = new ThemedCheckBox(extra_body, wxID_ANY, L"SSH (неудачные входы)");
  ignore_oom_ = new ThemedCheckBox(extra_body, wxID_ANY, L"OOM");
  ignore_failed_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Упавшие службы");
  ignore_reboot_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Нужна перезагрузка");
  ignore_docker_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Docker unhealthy");
  ignore_time_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Время");
  ignore_net_ = new ThemedCheckBox(extra_body, wxID_ANY, L"Сеть (рост ошибок)");
  ignore_ssh_->SetValue(server.health_ignore.ssh);
  ignore_oom_->SetValue(server.health_ignore.oom);
  ignore_failed_->SetValue(server.health_ignore.failed_units);
  ignore_reboot_->SetValue(server.health_ignore.reboot);
  ignore_docker_->SetValue(server.health_ignore.docker);
  ignore_time_->SetValue(server.health_ignore.time);
  ignore_net_->SetValue(server.health_ignore.net);
  auto* ignore_row1 = new wxBoxSizer(wxHORIZONTAL);
  ignore_row1->Add(ignore_ssh_, 0, wxRIGHT, 12);
  ignore_row1->Add(ignore_oom_, 0, wxRIGHT, 12);
  ignore_row1->Add(ignore_failed_, 0);
  auto* ignore_row2 = new wxBoxSizer(wxHORIZONTAL);
  ignore_row2->Add(ignore_reboot_, 0, wxRIGHT, 12);
  ignore_row2->Add(ignore_docker_, 0, wxRIGHT, 12);
  ignore_row2->Add(ignore_time_, 0, wxRIGHT, 12);
  ignore_row2->Add(ignore_net_, 0);
  auto sync_ignore = [this] {
    const bool on = health_->GetValue();
    for (auto* c : {ignore_ssh_, ignore_oom_, ignore_failed_, ignore_reboot_, ignore_docker_, ignore_time_,
                    ignore_net_}) {
      c->Enable(on);
    }
  };
  health_->Bind(wxEVT_CHECKBOX, [sync_ignore](wxCommandEvent&) { sync_ignore(); });
  sync_ignore();

  error_ = new wxStaticText(body, wxID_ANY, L"");
  error_->SetName(L"error");
  error_->SetForegroundColour(Theme::err());

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* save = accent_button(body, L"Сохранить", BtnIcon::Save);
  auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
  btns->Add(save, 0, wxRIGHT, 8);
  btns->Add(cancel);
  save->SetDefault();

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(grid, 0, wxEXPAND | wxALL, 12);
  body->SetMinSize(FromDIP(wxSize(540, -1)));
  auto* advanced_button = make_button(body, L"Дополнительные параметры…", BtnIcon::None);
  root->Add(advanced_button, 0, wxLEFT | wxRIGHT, 12);
  auto* advanced = new wxBoxSizer(wxVERTICAL);
  advanced->Add(extra_grid, 0, wxEXPAND | wxALL, 12);
  advanced->Add(ignore_label, 0, wxEXPAND | wxLEFT | wxRIGHT, 12);
  advanced->Add(ignore_row1, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
  advanced->Add(ignore_row2, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
  extra_body->SetSizer(advanced);
  extra_body->FitInside();
  root->Add(extra_body, 0, wxEXPAND);
  extra_body->Hide();
  advanced_button->Bind(wxEVT_BUTTON, [this, extra_body, advanced_button](wxCommandEvent&) {
    const bool show = !extra_body->IsShown();
    extra_body->Show(show);
    advanced_button->SetLabel(show ? L"Скрыть дополнительные параметры" : L"Дополнительные параметры…");
    Fit();
    Layout();
    CentreOnParent();
  });
  root->Add(error_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
  root->Add(btns, 0, wxEXPAND | wxALL, 12);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  Fit();
  CentreOnParent();

  show_pw_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
#ifdef __WXMSW__
    // wxTE_PASSWORD не переключается через SetWindowStyleFlag на MSW —
    // меняем символ-маску напрямую.
    auto hwnd = static_cast<HWND>(password_->GetHWND());
    SendMessageW(hwnd, EM_SETPASSWORDCHAR, show_pw_->GetValue() ? 0 : 0x25CF, 0);
    password_->Refresh();
#endif
  });
  if (clear_pw_) {
    clear_pw_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
      bool c = clear_pw_->GetValue();
      password_->Enable(!c);
      if (c) password_->Clear();
    });
  }
  browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    wxFileDialog dlg(this, L"SSH private key", wxStandardPaths::Get().GetUserConfigDir() + L"/.ssh", L"",
                     L"All files|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) key_->SetValue(dlg.GetPath());
  });
  save->Bind(wxEVT_BUTTON, &ServerDialog::on_ok, this);
  for (wxTextCtrl* f : {name_, host_, user_, port_}) {
    f->Bind(wxEVT_TEXT, [this](wxCommandEvent& e) { clear_errors(); e.Skip(); });
  }
}

void ServerDialog::refresh_colour_swatches() {
  paint_colour_swatch(colour_swatch_dark_, ui_colour_dark_);
  paint_colour_swatch(colour_swatch_light_, ui_colour_light_);
}

void ServerDialog::open_colour_picker() {
  if (!pick_server_ui_colour(this, ui_colour_dark_, ui_colour_light_)) return;
  refresh_colour_swatches();
}

void ServerDialog::pick_provider_from_list() {
  wxMenu menu;
  const int clear_id = 1;
  menu.Append(clear_id, L"(пусто)");
  if (!provider_choices_.empty()) menu.AppendSeparator();
  for (std::size_t i = 0; i < provider_choices_.size(); ++i) {
    menu.Append(static_cast<int>(i + 2), wxString::FromUTF8(provider_choices_[i]));
  }
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
    const int id = e.GetId();
    if (id == 1) {
      provider_->Clear();
      return;
    }
    const auto idx = static_cast<std::size_t>(id - 2);
    if (idx >= provider_choices_.size()) return;
    provider_->SetValue(wxString::FromUTF8(provider_choices_[idx]));
  });
  show_themed_menu(this, &menu);
}

void ServerDialog::mark_error(wxTextCtrl* field, const wxString& message) {
  error_->SetLabel(message);
  if (field) {
    field->SetBackgroundColour(Theme::err());
    field->SetForegroundColour(*wxWHITE);
    field->Refresh();
    field->SetFocus();
  }
  Layout();
}

void ServerDialog::clear_errors() {
  if (error_->GetLabel().empty()) return;
  error_->SetLabel(L"");
  for (wxTextCtrl* f : {name_, host_, user_, port_}) {
    style_text(f);
    f->Refresh();
  }
  Layout();
}

void ServerDialog::on_ok(wxCommandEvent&) {
  clear_errors();
  auto name = trim(std::string(name_->GetValue().utf8_string()));
  auto host = trim(std::string(host_->GetValue().utf8_string()));
  auto user = trim(std::string(user_->GetValue().utf8_string()));
  if (name.empty()) { mark_error(name_, L"Укажите имя VPS."); return; }
  if (host.empty()) { mark_error(host_, L"Укажите хост или IP."); return; }
  if (user.empty()) { mark_error(user_, L"Укажите логин."); return; }
  int port = 22;
  if (!parse_int(std::string(port_->GetValue().utf8_string()), port) || port < 1 || port > 65535) {
    mark_error(port_, L"Порт должен быть числом 1–65535.");
    return;
  }
  std::string password;
  if (clear_pw_ && clear_pw_->GetValue()) {
    password.clear();
  } else {
    auto typed = std::string(password_->GetValue().utf8_string());
    password = typed.empty() ? stored_password_ : typed;
  }
  auto key_path = trim(std::string(key_->GetValue().utf8_string()));
  if (password.empty() && key_path.empty()) {
    if (!ask_confirm(this, L"Без пароля и ключа",
                     L"Пароль и ключ пустые. Подключаться через ssh-agent или ключи по умолчанию?",
                     L"Подключаться так", true, BtnIcon::Key)) {
      return;
    }
  }
  result = server_;
  result.name = name;
  result.host = host;
  result.port = port;
  result.username = user;
  result.password = password;
  result.key_path = key_path;
  result.remote_shell = normalize_remote_shell(std::string(shell_->GetValue().utf8_string()));
  result.health_enabled = health_->GetValue();
  result.health_ignore.ssh = ignore_ssh_->GetValue();
  result.health_ignore.oom = ignore_oom_->GetValue();
  result.health_ignore.failed_units = ignore_failed_->GetValue();
  result.health_ignore.reboot = ignore_reboot_->GetValue();
  result.health_ignore.docker = ignore_docker_->GetValue();
  result.health_ignore.time = ignore_time_->GetValue();
  result.health_ignore.net = ignore_net_->GetValue();
  result.ui_colour_dark = ui_colour_dark_;
  result.ui_colour_light = ui_colour_light_;
  result.provider = trim(std::string(provider_->GetValue().utf8_string()));
  result.environment = static_cast<ServerEnvironment>(environment_->GetSelection());
  result.created_at = format_created_at_date(created_at_->GetValue());
  result.notes = std::string(notes_->GetValue().utf8_string());
  while (!result.notes.empty() && (result.notes.back() == '\n' || result.notes.back() == '\r')) {
    result.notes.pop_back();
  }
  {
    const int sel = font_face_->GetSelection();
    if (sel <= 0) {
      result.ui_font.clear();
    } else {
      result.ui_font = trim(std::string(font_face_->GetValue().utf8_string()));
    }
  }
  int pt = 0;
  const auto pt_raw = trim(std::string(font_pt_->GetValue().utf8_string()));
  if (!pt_raw.empty()) {
    if (!parse_int(pt_raw, pt) || pt < 0 || pt > 48) {
      mark_error(font_pt_, L"Кегль — число 0–48 (пусто = по умолчанию).");
      return;
    }
  }
  result.ui_font_pt = pt;
  accepted = true;
  EndModal(wxID_OK);
}

namespace {

class PresetEditDialog : public PositionedDialog {
 public:
  PresetEditDialog(wxWindow* parent, const PresetTemplate& src, const wxString& title)
      : PositionedDialog(parent, title, wxSize(560, 480)), result(src) {
    auto* body = new wxPanel(this);
    const int gap = FromDIP(8);
    auto* form = new wxFlexGridSizer(2, 2, gap, gap);
    form->AddGrowableCol(1);
    name_ = labeled_entry(body, form, L"Имя", wxString::FromUTF8(src.name));
    form->Add(new wxStaticText(body, wxID_ANY, L"Категория"), 0, wxALIGN_CENTER_VERTICAL);
    cat_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                            wxArrayString{L"Деплой", L"Сервер"});
    cat_->SetSelection(src.category == kPresetCatServer ? 1 : 0);
    form->Add(cat_, 1, wxEXPAND);
    comment_ = labeled_entry(body, form, L"Комментарий", wxString::FromUTF8(src.comment));
    form->Add(new wxStaticText(body, wxID_ANY, L"Команда"), 0, wxALIGN_TOP | wxTOP, 4);
    cmd_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(src.command), wxDefaultPosition, wxDefaultSize,
                          wxTE_MULTILINE | wxTE_RICH2 | wxHSCROLL);
    style_text(cmd_, false);
    cmd_->SetFont(Theme::mono());
    cmd_->SetMinSize(FromDIP(wxSize(360, 100)));
    form->Add(cmd_, 1, wxEXPAND);
    cwd_ = labeled_entry(body, form, L"Каталог", wxString::FromUTF8(src.working_dir));
    cwd_->SetHint(L"{app} или пусто");
    timeout_ = labeled_entry(body, form, L"Таймаут, с", wxString::FromUTF8(std::to_string(src.timeout_sec)));
    form->Add(new wxStaticText(body, wxID_ANY, L""), 0);
    login_ = new ThemedCheckBox(body, wxID_ANY, L"Login-shell");
    login_->SetValue(src.login_shell);
    form->Add(login_, 1, wxEXPAND);
    auto* hint = new wxStaticText(body, wxID_ANY, L"Плейсхолдеры: {app}  {branch}  {pm2}");
    hint->SetName(L"muted");
    hint->SetForegroundColour(Theme::muted());
    auto* btns = new wxBoxSizer(wxHORIZONTAL);
    btns->AddStretchSpacer();
    auto* save = accent_button(body, L"Сохранить", BtnIcon::Save);
    btns->Add(save, 0, wxRIGHT, gap);
    btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
    save->SetDefault();
    auto* root = new wxBoxSizer(wxVERTICAL);
    root->Add(form, 1, wxEXPAND | wxALL, 12);
    root->Add(hint, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    body->SetSizer(root);
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(body, 1, wxEXPAND);
    SetSizer(outer);
    apply_dark(this);
    save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
      auto name = trim(std::string(name_->GetValue().utf8_string()));
      if (name.empty()) {
        wxMessageBox(L"Укажите имя.", L"Пресет", wxOK | wxICON_WARNING, this);
        return;
      }
      long t = 180;
      if (!timeout_->GetValue().ToLong(&t) || t <= 0) {
        wxMessageBox(L"Таймаут должен быть положительным числом.", L"Пресет", wxOK | wxICON_WARNING, this);
        return;
      }
      result.name = name;
      result.comment = trim(std::string(comment_->GetValue().utf8_string()));
      result.command = std::string(cmd_->GetValue().utf8_string());
      result.working_dir = trim(std::string(cwd_->GetValue().utf8_string()));
      result.category = cat_->GetSelection() == 1 ? kPresetCatServer : kPresetCatDeploy;
      result.timeout_sec = static_cast<int>(t);
      result.login_shell = login_->GetValue();
      accepted = true;
      EndModal(wxID_OK);
    });
  }

  PresetTemplate result;
  bool accepted = false;

 private:
  wxTextCtrl* name_{};
  ThemedChoice* cat_{};
  wxTextCtrl* comment_{};
  wxTextCtrl* cmd_{};
  wxTextCtrl* cwd_{};
  wxTextCtrl* timeout_{};
  ThemedCheckBox* login_{};
};

}  // namespace

PresetDialog::PresetDialog(wxWindow* parent, Config& config, const std::string& server_id,
                           const std::string& initial_group_id)
    : PositionedDialog(parent, L"Пресеты", wxSize(920, 640)), config_(config), server_id_(server_id) {
  ensure_library();
  auto* server = config_.server_by_id(server_id_);
  const std::string title = server ? ("Пресеты — " + server->name) : "Пресеты";
  SetTitle(wxString::FromUTF8(title));

  auto* body = new wxPanel(this);
  const int gap = FromDIP(8);

  auto* form = new wxFlexGridSizer(3, 2, gap, gap);
  form->AddGrowableCol(1);
  const std::string app0 = server && !server->app_dir.empty() ? server->app_dir : kDefaultAppDir;
  const std::string br0 = server && !server->git_branch.empty() ? server->git_branch : kDefaultBranch;
  const std::string pm0 = server && !server->pm2_name.empty() ? server->pm2_name : kDefaultPm2;
  app_dir_ = labeled_entry(body, form, L"Каталог приложения", wxString::FromUTF8(app0));
  branch_ = labeled_entry(body, form, L"Ветка git", wxString::FromUTF8(br0));
  pm2_ = labeled_entry(body, form, L"Процесс pm2", wxString::FromUTF8(pm0));

  auto* target = new wxFlexGridSizer(2, 3, gap, gap);
  target->AddGrowableCol(0);
  target->AddGrowableCol(1);
  target->Add(new wxStaticText(body, wxID_ANY, L"Группа назначения"), 0);
  target->Add(new wxStaticText(body, wxID_ANY, L"Если имя уже есть"), 0);
  target->Add(new wxStaticText(body, wxID_ANY, L""), 0);
  group_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxArrayString());
  dup_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                          wxArrayString{L"Пропустить", L"Обновить команду", L"Добавить как «… (2)»"});
  dup_->SetSelection(0);
  use_group_cwd_ = new ThemedCheckBox(body, wxID_ANY, L"Каталог группы, если задан");
  target->Add(group_, 1, wxEXPAND);
  target->Add(dup_, 1, wxEXPAND);
  target->Add(use_group_cwd_, 0, wxALIGN_CENTER_VERTICAL);

  auto* filters = new wxBoxSizer(wxHORIZONTAL);
  filter_choice_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                                   wxArrayString{L"Все", L"Деплой", L"Сервер"});
  filter_choice_->SetSelection(0);
  filters->Add(new wxStaticText(body, wxID_ANY, L"Фильтр"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  filters->Add(filter_choice_, 0, wxRIGHT, gap * 2);
  auto* sel_all = make_button(body, L"Выбрать все");
  auto* sel_none = make_button(body, L"Снять");
  filters->Add(sel_all, 0, wxRIGHT, gap);
  filters->Add(sel_none, 0);

  list_ = new wxScrolledWindow(body, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_SIMPLE);
  list_->SetScrollRate(0, FromDIP(12));
  list_sizer_ = new wxBoxSizer(wxVERTICAL);
  list_->SetSizer(list_sizer_);

  preview_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                            wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2 | wxHSCROLL | wxBORDER_SIMPLE);
  style_text(preview_, false);
  preview_->SetFont(Theme::mono());
  preview_->SetMinSize(FromDIP(wxSize(280, 160)));

  auto* lib_tools = new wxBoxSizer(wxHORIZONTAL);
  auto* add_tpl = make_button(body, L"Новый шаблон", BtnIcon::Plus);
  auto* edit_tpl = make_button(body, L"Изменить");
  auto* dup_tpl = make_button(body, L"Дублировать");
  auto* del_tpl = make_button(body, L"Удалить");
  auto* up_tpl = make_button(body, L"↑");
  auto* down_tpl = make_button(body, L"↓");
  auto* reset_tpl = make_button(body, L"Сбросить к встроенным");
  lib_tools->Add(add_tpl, 0, wxRIGHT, 4);
  lib_tools->Add(edit_tpl, 0, wxRIGHT, 4);
  lib_tools->Add(dup_tpl, 0, wxRIGHT, 4);
  lib_tools->Add(del_tpl, 0, wxRIGHT, 4);
  lib_tools->Add(up_tpl, 0, wxRIGHT, 4);
  lib_tools->Add(down_tpl, 0, wxRIGHT, 4);
  lib_tools->AddStretchSpacer();
  lib_tools->Add(reset_tpl, 0);

  auto* left = new wxBoxSizer(wxVERTICAL);
  left->Add(new wxStaticText(body, wxID_ANY, L"Библиотека"), 0, wxBOTTOM, 4);
  left->Add(list_, 1, wxEXPAND);
  left->Add(lib_tools, 0, wxEXPAND | wxTOP, gap);

  auto* right = new wxBoxSizer(wxVERTICAL);
  right->Add(new wxStaticText(body, wxID_ANY, L"Превью"), 0, wxBOTTOM, 4);
  right->Add(preview_, 1, wxEXPAND);

  auto* split = new wxBoxSizer(wxHORIZONTAL);
  split->Add(left, 3, wxEXPAND | wxRIGHT, gap);
  split->Add(right, 2, wxEXPAND);

  status_ = new wxStaticText(body, wxID_ANY, L"Одиночное «Добавить» не закрывает окно.");
  status_->SetName(L"muted");
  status_->SetForegroundColour(Theme::muted());

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->Add(status_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  auto* apply = accent_button(body, L"Добавить выбранные", BtnIcon::Plus);
  auto* close_btn = make_button(body, L"Закрыть", BtnIcon::Cancel, wxID_CANCEL);
  btns->Add(apply, 0, wxRIGHT, gap);
  btns->Add(close_btn, 0);
  apply->SetDefault();

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(form, 0, wxEXPAND | wxALL, 12);
  root->Add(target, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  root->Add(filters, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  root->Add(split, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);

  rebuild_groups();
  {
    int sel = 0;
    for (std::size_t i = 0; i < group_ids_.size(); ++i) {
      if (group_ids_[i] == initial_group_id) {
        sel = static_cast<int>(i);
        break;
      }
    }
    if (group_->GetCount() > 0) group_->SetSelection(sel);
  }
  checked_.assign(config_.presets.size(), true);
  if (!config_.presets.empty()) selected_id_ = config_.presets.front().id;
  rebuild_list();
  refresh_preview();
  apply_dark(this);

  auto on_params = [this](wxCommandEvent&) { refresh_preview(); };
  app_dir_->Bind(wxEVT_TEXT, on_params);
  branch_->Bind(wxEVT_TEXT, on_params);
  pm2_->Bind(wxEVT_TEXT, on_params);
  group_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) {
    if (group_->GetSelection() >= 0 && group_->GetSelection() < static_cast<int>(group_ids_.size()) &&
        group_ids_[static_cast<std::size_t>(group_->GetSelection())] == "__new__") {
      auto name = wxGetTextFromUser(L"Имя новой группы", L"Новая группа", L"", this);
      auto trimmed = trim(std::string(name.utf8_string()));
      if (trimmed.empty()) {
        group_->SetSelection(0);
      } else {
        auto g = CommandGroup::make_new(server_id_, trimmed);
        config_.groups.push_back(g);
        dirty_ = true;
        rebuild_groups();
        for (std::size_t i = 0; i < group_ids_.size(); ++i) {
          if (group_ids_[i] == g.id) {
            group_->SetSelection(static_cast<int>(i));
            break;
          }
        }
        set_status(wxString::FromUTF8("Группа «" + trimmed + "» создана"), true);
      }
    }
    refresh_preview();
  });
  dup_->Bind(wxEVT_COMBOBOX, on_params);
  use_group_cwd_->Bind(wxEVT_CHECKBOX, on_params);
  filter_choice_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) {
    filter_ = static_cast<Filter>(std::max(0, filter_choice_->GetSelection()));
    rebuild_list();
    refresh_preview();
  });
  sel_all->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    for (std::size_t i = 0; i < config_.presets.size(); ++i) {
      const auto& cat = config_.presets[i].category;
      const bool vis = filter_ == Filter::All || (filter_ == Filter::Deploy && cat != kPresetCatServer) ||
                       (filter_ == Filter::Server && cat == kPresetCatServer);
      if (vis && i < checked_.size()) checked_[i] = true;
    }
    rebuild_list();
  });
  sel_none->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    for (std::size_t i = 0; i < config_.presets.size(); ++i) {
      const auto& cat = config_.presets[i].category;
      const bool vis = filter_ == Filter::All || (filter_ == Filter::Deploy && cat != kPresetCatServer) ||
                       (filter_ == Filter::Server && cat == kPresetCatServer);
      if (vis && i < checked_.size()) checked_[i] = false;
    }
    rebuild_list();
  });
  add_tpl->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { edit_template(true); });
  edit_tpl->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { edit_template(false); });
  dup_tpl->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                           [&](const PresetTemplate& p) { return p.id == selected_id_; });
    if (it == config_.presets.end()) return;
    auto copy = *it;
    copy.id = new_uuid();
    copy.name += " (копия)";
    const auto pos = static_cast<std::size_t>(std::distance(config_.presets.begin(), it));
    config_.presets.insert(it + 1, copy);
    checked_.insert(checked_.begin() + static_cast<std::ptrdiff_t>(pos) + 1, true);
    selected_id_ = copy.id;
    dirty_ = true;
    rebuild_list();
    refresh_preview();
  });
  del_tpl->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                           [&](const PresetTemplate& p) { return p.id == selected_id_; });
    if (it == config_.presets.end()) return;
    if (!ask_confirm(this, L"Пресеты", wxString::FromUTF8("Удалить шаблон «" + it->name + "»?"), L"Удалить",
                     false, BtnIcon::Trash))
      return;
    const auto pos = static_cast<std::size_t>(std::distance(config_.presets.begin(), it));
    config_.presets.erase(it);
    if (pos < checked_.size()) checked_.erase(checked_.begin() + static_cast<std::ptrdiff_t>(pos));
    selected_id_ = config_.presets.empty() ? "" : config_.presets[std::min(pos, config_.presets.size() - 1)].id;
    dirty_ = true;
    rebuild_list();
    refresh_preview();
  });
  auto move_sel = [this](int delta) {
    auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                           [&](const PresetTemplate& p) { return p.id == selected_id_; });
    if (it == config_.presets.end()) return;
    const int i = static_cast<int>(std::distance(config_.presets.begin(), it));
    const int j = i + delta;
    if (j < 0 || j >= static_cast<int>(config_.presets.size())) return;
    std::swap(config_.presets[static_cast<std::size_t>(i)], config_.presets[static_cast<std::size_t>(j)]);
    if (static_cast<std::size_t>(i) < checked_.size() && static_cast<std::size_t>(j) < checked_.size()) {
      const char tmp = checked_[static_cast<std::size_t>(i)];
      checked_[static_cast<std::size_t>(i)] = checked_[static_cast<std::size_t>(j)];
      checked_[static_cast<std::size_t>(j)] = tmp;
    }
    dirty_ = true;
    rebuild_list();
  };
  up_tpl->Bind(wxEVT_BUTTON, [move_sel](wxCommandEvent&) { move_sel(-1); });
  down_tpl->Bind(wxEVT_BUTTON, [move_sel](wxCommandEvent&) { move_sel(1); });
  reset_tpl->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!ask_confirm(this, L"Пресеты",
                     L"Заменить всю библиотеку встроенным набором?\nСвои шаблоны и правки будут удалены.",
                     L"Сбросить", false))
      return;
    config_.presets = builtin_preset_templates();
    checked_.assign(config_.presets.size(), true);
    selected_id_ = config_.presets.empty() ? "" : config_.presets.front().id;
    dirty_ = true;
    rebuild_list();
    refresh_preview();
    set_status(L"Библиотека сброшена к встроенным", true);
  });
  apply->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { apply_selected(); });
  close_btn->Bind(wxEVT_BUTTON, &PresetDialog::on_close, this);
  Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
    flush_server_params();
    e.Skip();
  });
}

void PresetDialog::ensure_library() {
  if (config_.presets.empty()) {
    config_.presets = builtin_preset_templates();
    dirty_ = true;
  }
  if (checked_.size() != config_.presets.size()) checked_.assign(config_.presets.size(), true);
}

void PresetDialog::rebuild_groups() {
  group_->Clear();
  group_ids_.clear();
  group_->Append(L"Без группы");
  group_ids_.push_back("");
  for (const auto& g : config_.groups_for(server_id_)) {
    group_->Append(wxString::FromUTF8(g.name));
    group_ids_.push_back(g.id);
  }
  group_->Append(L"+ Новая группа…");
  group_ids_.push_back("__new__");
}

void PresetDialog::set_status(const wxString& text, bool ok) {
  status_->SetLabel(text);
  status_->SetForegroundColour(ok ? Theme::ok() : Theme::muted());
  status_->GetParent()->Layout();
}

void PresetDialog::flush_server_params() {
  auto* s = config_.server_by_id(server_id_);
  if (!s) return;
  const auto app = trim(std::string(app_dir_->GetValue().utf8_string()));
  const auto branch = trim(std::string(branch_->GetValue().utf8_string()));
  const auto pm2 = trim(std::string(pm2_->GetValue().utf8_string()));
  if (s->app_dir != app || s->git_branch != branch || s->pm2_name != pm2) {
    s->app_dir = app;
    s->git_branch = branch;
    s->pm2_name = pm2;
    dirty_ = true;
  }
}

std::string PresetDialog::selected_group_id() const {
  const int sel = group_->GetSelection();
  if (sel < 0 || sel >= static_cast<int>(group_ids_.size())) return {};
  auto id = group_ids_[static_cast<std::size_t>(sel)];
  if (id == "__new__") return {};
  return id;
}

PresetDialog::DupPolicy PresetDialog::dup_policy() const {
  switch (dup_->GetSelection()) {
    case 1:
      return DupPolicy::Update;
    case 2:
      return DupPolicy::Copy;
    default:
      return DupPolicy::Skip;
  }
}

bool PresetDialog::name_exists(const std::string& name) const {
  for (const auto& c : config_.commands) {
    if (c.server_id == server_id_ && c.name == name) return true;
  }
  return false;
}

std::string PresetDialog::unique_name(const std::string& base) const {
  if (!name_exists(base)) return base;
  for (int n = 2;; ++n) {
    auto cand = base + " (" + std::to_string(n) + ")";
    if (!name_exists(cand)) return cand;
  }
}

std::string PresetDialog::resolve_cwd(const ExpandedPreset& exp) const {
  if (use_group_cwd_->GetValue()) {
    const auto gid = selected_group_id();
    if (gid.empty()) {
      if (auto* s = config_.server_by_id(server_id_); s && !s->general_working_dir.empty()) {
        return s->general_working_dir;
      }
    } else if (auto* g = config_.group_by_id(gid); g && !g->working_dir.empty()) {
      return g->working_dir;
    }
  }
  return exp.working_dir;
}

void PresetDialog::rebuild_list() {
  list_->DestroyChildren();
  checks_.clear();
  list_sizer_ = new wxBoxSizer(wxVERTICAL);
  list_->SetSizer(list_sizer_);
  if (checked_.size() != config_.presets.size()) checked_.assign(config_.presets.size(), true);

  for (std::size_t i = 0; i < config_.presets.size(); ++i) {
    const auto& p = config_.presets[i];
    const bool vis = filter_ == Filter::All || (filter_ == Filter::Deploy && p.category != kPresetCatServer) ||
                     (filter_ == Filter::Server && p.category == kPresetCatServer);
    if (!vis) continue;

    auto* row = new wxPanel(list_);
    auto* row_s = new wxBoxSizer(wxHORIZONTAL);
    std::string label = p.name;
    if (!p.comment.empty()) label += "  —  " + p.comment;
    if (name_exists(p.name)) label += "  [уже есть]";
    auto* cb = new ThemedCheckBox(row, wxID_ANY, wxString::FromUTF8(label));
    cb->SetValue(i < checked_.size() && checked_[i]);
    auto* add = make_button(row, L"Добавить", BtnIcon::Plus);
    row_s->Add(cb, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    row_s->Add(add, 0, wxALIGN_CENTER_VERTICAL);
    row->SetSizer(row_s);
    list_sizer_->Add(row, 0, wxEXPAND | wxBOTTOM, 4);
    checks_.push_back(cb);

    const std::string id = p.id;
    const std::size_t idx = i;
    cb->Bind(wxEVT_CHECKBOX, [this, idx](wxCommandEvent& e) {
      if (idx < checked_.size()) checked_[idx] = e.IsChecked();
    });
    row->Bind(wxEVT_LEFT_DOWN, [this, id](wxMouseEvent&) {
      selected_id_ = id;
      refresh_preview();
    });
    cb->Bind(wxEVT_LEFT_DOWN, [this, id](wxMouseEvent& e) {
      selected_id_ = id;
      refresh_preview();
      e.Skip();
    });
    add->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) {
      selected_id_ = id;
      auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                             [&](const PresetTemplate& t) { return t.id == id; });
      if (it == config_.presets.end()) return;
      apply_one(*it, true);
      rebuild_list();
      refresh_preview();
    });
  }
  list_->FitInside();
  list_->Layout();
  apply_dark(list_);
}

void PresetDialog::refresh_preview() {
  auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                         [&](const PresetTemplate& p) { return p.id == selected_id_; });
  if (it == config_.presets.end()) {
    preview_->ChangeValue(L"Выберите шаблон слева.");
    return;
  }
  const auto app = std::string(app_dir_->GetValue().utf8_string());
  const auto branch = std::string(branch_->GetValue().utf8_string());
  const auto pm2 = std::string(pm2_->GetValue().utf8_string());
  auto exp = expand_preset(*it, app, branch, pm2);
  const auto cwd = resolve_cwd(exp);
  std::string group_name = "Без группы";
  const auto gid = selected_group_id();
  if (!gid.empty()) {
    if (auto* g = config_.group_by_id(gid)) group_name = g->name;
  }
  std::ostringstream oss;
  oss << "Имя: " << exp.name;
  if (name_exists(it->name)) oss << "  (уже на VPS)";
  oss << "\nГруппа: " << group_name;
  oss << "\nКаталог: " << (cwd.empty() ? "(не задан)" : cwd);
  oss << "\nКоманда:\n" << exp.command;
  oss << "\n\nТаймаут: " << exp.timeout_sec << " сек, login=" << (exp.login_shell ? "да" : "нет");
  oss << "\nШаблон: " << it->command;
  preview_->ChangeValue(wxString::FromUTF8(oss.str()));
}

bool PresetDialog::confirm_destination(std::size_t count) {
  const auto* server = config_.server_by_id(server_id_);
  if (!server) return false;
  const auto* group = config_.group_by_id(selected_group_id());
  const auto name = wxString::FromUTF8(server->name.empty() ? server->host : server->name);
  const auto group_name = group ? wxString::FromUTF8(group->name) : wxString(L"Общее");
  const auto message = wxString::Format(L"VPS: %s (%s)\nГруппа: %s\nВыбрано шаблонов: %zu", name,
                                        wxString::FromUTF8(server->host), group_name, count);
  return ask_confirm(this, L"Применить пресеты", message, L"Применить", false,
                     BtnIcon::Plus);
}

bool PresetDialog::apply_one(const PresetTemplate& tmpl, bool from_row) {
  if (from_row && !confirm_destination(1)) return false;
  flush_server_params();
  const auto app = std::string(app_dir_->GetValue().utf8_string());
  const auto branch = std::string(branch_->GetValue().utf8_string());
  const auto pm2 = std::string(pm2_->GetValue().utf8_string());
  auto exp = expand_preset(tmpl, app, branch, pm2);
  const auto policy = dup_policy();
  const bool exists = name_exists(tmpl.name);

  if (exists && policy == DupPolicy::Skip) {
    ++skipped_count_;
    if (from_row) set_status(wxString::FromUTF8("Пропущено «" + tmpl.name + "» — уже есть"), false);
    return false;
  }

  const auto gid = selected_group_id();
  const auto cwd = resolve_cwd(exp);

  if (exists && policy == DupPolicy::Update) {
    for (auto& c : config_.commands) {
      if (c.server_id == server_id_ && c.name == tmpl.name) {
        c.comment = exp.comment;
        c.command = exp.command;
        c.timeout_sec = exp.timeout_sec;
        c.login_shell = exp.login_shell;
        c.confirm_before_run = exp.confirm_before_run;
        c.group_id = gid;
        c.working_dir = cwd;
        c.cd_before_run = !cwd.empty();
        break;
      }
    }
    config_.settings.last_group_by_server[server_id_] = gid;
    ++updated_count_;
    dirty_ = true;
    if (from_row) set_status(wxString::FromUTF8("Обновлена «" + tmpl.name + "»"), true);
    return true;
  }

  auto cmd = Command::make_new(server_id_);
  cmd.name = (exists && policy == DupPolicy::Copy) ? unique_name(tmpl.name) : exp.name;
  cmd.comment = exp.comment;
  cmd.command = exp.command;
  cmd.timeout_sec = exp.timeout_sec;
  cmd.login_shell = exp.login_shell;
  cmd.confirm_before_run = exp.confirm_before_run;
  cmd.group_id = gid;
  cmd.working_dir = cwd;
  cmd.cd_before_run = !cwd.empty();
  config_.commands.push_back(cmd);
  config_.settings.last_group_by_server[server_id_] = gid;
  ++added_count_;
  dirty_ = true;
  if (from_row) {
    set_status(wxString::FromUTF8("Добавлена «" + cmd.name + "»"), true);
  }
  return true;
}

void PresetDialog::apply_selected() {
  int batch_added = 0, batch_updated = 0, batch_skipped = 0;
  const int a0 = added_count_, u0 = updated_count_, s0 = skipped_count_;
  std::vector<std::size_t> chosen;
  for (std::size_t i = 0; i < config_.presets.size(); ++i) {
    const auto& p = config_.presets[i];
    const bool visible = filter_ == Filter::All || (filter_ == Filter::Deploy && p.category != kPresetCatServer) ||
                         (filter_ == Filter::Server && p.category == kPresetCatServer);
    if (visible && i < checked_.size() && checked_[i]) chosen.push_back(i);
  }
  if (chosen.empty()) {
    wxMessageBox(L"Ничего не выбрано.", L"Пресеты", wxOK | wxICON_WARNING, this);
    return;
  }
  if (!confirm_destination(chosen.size())) return;
  for (auto index : chosen) apply_one(config_.presets[index], false);
  batch_added = added_count_ - a0;
  batch_updated = updated_count_ - u0;
  batch_skipped = skipped_count_ - s0;
  set_status(wxString::Format(L"Выбранные: добавлено %d, обновлено %d, пропущено %d", batch_added, batch_updated,
                              batch_skipped),
             true);
  rebuild_list();
  refresh_preview();
}

void PresetDialog::edit_template(bool is_new) {
  PresetTemplate src;
  if (is_new) {
    src = PresetTemplate::make_new();
    src.name = "Новый пресет";
    src.command = "git pull origin {branch}";
    src.working_dir = "{app}";
    src.category = filter_ == Filter::Server ? kPresetCatServer : kPresetCatDeploy;
  } else {
    auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                           [&](const PresetTemplate& p) { return p.id == selected_id_; });
    if (it == config_.presets.end()) return;
    src = *it;
  }
  PresetEditDialog dlg(this, src, is_new ? L"Новый шаблон" : L"Изменить шаблон");
  if (dlg.ShowModal() != wxID_OK || !dlg.accepted) return;
  if (is_new) {
    config_.presets.push_back(dlg.result);
    checked_.push_back(true);
    selected_id_ = dlg.result.id;
  } else {
    auto it = std::find_if(config_.presets.begin(), config_.presets.end(),
                           [&](const PresetTemplate& p) { return p.id == selected_id_; });
    if (it == config_.presets.end()) return;
    const auto id = it->id;
    *it = dlg.result;
    it->id = id;
  }
  dirty_ = true;
  rebuild_list();
  refresh_preview();
}

void PresetDialog::on_close(wxCommandEvent&) {
  flush_server_params();
  EndModal(wxID_CANCEL);
}

CommandDialog::CommandDialog(wxWindow* parent, const Command& command, const Config& config, const wxString& title)
    : PositionedDialog(parent, title, wxSize(680, 680)), command_(command), servers_(config.servers),
      groups_(config.groups), presets_(config.presets) {
  auto* body = new wxPanel(this);
  const int gap = FromDIP(8);

  if (presets_.empty()) presets_ = builtin_preset_templates();
  wxArrayString pname;
  for (const auto& p : presets_) pname.Add(wxString::FromUTF8(p.name));
  preset_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, pname);

  auto* script_head = new wxBoxSizer(wxHORIZONTAL);
  script_head->Add(new wxStaticText(body, wxID_ANY, L"Команда"), 0, wxALIGN_CENTER_VERTICAL);
  script_head->AddStretchSpacer();
  script_head->Add(new wxStaticText(body, wxID_ANY, L"Пресет"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
  script_head->Add(preset_, 0, wxALIGN_CENTER_VERTICAL);

  // wxTE_RICH2 обязателен на Windows: без него SetForegroundColour у multiline
  // не действует — на тёмном фоне текст не видно при наборе.
  text_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(command_.command), wxDefaultPosition, wxDefaultSize,
                         wxTE_MULTILINE | wxTE_RICH2 | wxHSCROLL);
  style_text(text_, false);
  text_->SetFont(Theme::mono());
  text_->SetMinSize(FromDIP(wxSize(480, 140)));
  auto* script_hint = new wxStaticText(body, wxID_ANY, L"Текст, который уйдёт на VPS");
  script_hint->SetName(L"muted");
  script_hint->SetForegroundColour(Theme::muted());

  auto* who = new wxFlexGridSizer(4, 2, gap, gap);
  who->AddGrowableCol(1);
  name_ = labeled_entry(body, who, L"Название", wxString::FromUTF8(command_.name));
  comment_ = labeled_entry(body, who, L"Комментарий", wxString::FromUTF8(command_.comment));
  comment_->SetHint(L"Необязательно — видно в списке");
  who->Add(new wxStaticText(body, wxID_ANY, L"VPS"), 0, wxALIGN_CENTER_VERTICAL);
  wxArrayString names;
  wxString current;
  for (const auto& s : servers_) {
    if (s.archived && s.id != command_.server_id) continue;
    names.Add(wxString::FromUTF8(s.name));
    if (s.id == command_.server_id) current = wxString::FromUTF8(s.name);
  }
  server_ = new ThemedChoice(body, wxID_ANY, current, wxDefaultPosition, wxDefaultSize, names);
  who->Add(server_, 1, wxEXPAND);
  who->Add(new wxStaticText(body, wxID_ANY, L"Группа"), 0, wxALIGN_CENTER_VERTICAL);
  group_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxArrayString());
  who->Add(group_, 1, wxEXPAND);
  fill_groups();

  auto* run = new wxFlexGridSizer(6, 2, gap, gap);
  run->AddGrowableCol(1);
  working_dir_ = labeled_entry(body, run, L"Каталог", wxString::FromUTF8(command_.working_dir));
  working_dir_->SetHint(L"/var/www/app или относительный путь");
  run->Add(new wxStaticText(body, wxID_ANY, L""), 0);
  cd_before_ = new ThemedCheckBox(body, wxID_ANY, L"Переходить в каталог перед выполнением");
  cd_before_->SetValue(command_.cd_before_run);
  run->Add(cd_before_, 1, wxEXPAND);
  run->Add(new wxStaticText(body, wxID_ANY, L"Shell"), 0, wxALIGN_CENTER_VERTICAL);
  shell_ = new ThemedChoice(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                            wxArrayString{L"как у VPS", L"bash", L"sh"});
  if (command_.remote_shell.empty()) {
    shell_->SetSelection(0);
  } else {
    shell_->SetSelection(normalize_remote_shell(command_.remote_shell) == "sh" ? 2 : 1);
  }
  run->Add(shell_, 1, wxEXPAND);
  timeout_ = labeled_entry(body, run, L"Таймаут, с", wxString::FromUTF8(std::to_string(command_.timeout_sec)));
  run->Add(new wxStaticText(body, wxID_ANY, L""), 0);
  login_ = new ThemedCheckBox(body, wxID_ANY, L"Login-shell (bash -lc) — подхватывает PATH из .bashrc");
  login_->SetValue(command_.login_shell);
  run->Add(login_, 1, wxEXPAND);
  run->Add(new wxStaticText(body, wxID_ANY, L""), 0);
  confirm_ = new ThemedCheckBox(body, wxID_ANY, L"Предупреждать перед запуском");
  confirm_->SetValue(command_.confirm_before_run);
  run->Add(confirm_, 1, wxEXPAND);

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* save = accent_button(body, L"Сохранить", BtnIcon::Save);
  btns->Add(save, 0, wxRIGHT, gap);
  btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
  save->SetDefault();

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(script_head, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
  root->Add(text_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
  root->Add(script_hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 4);
  root->Add(who, 0, wxEXPAND | wxALL, 12);
  root->Add(section_label(body, L"Запуск"), 0, wxLEFT | wxRIGHT, 12);
  root->Add(run, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, 12);
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizerAndFit(outer);
  SetMinSize(FromDIP(wxSize(560, 520)));
  // Лишняя высота уходит тексту команды: у него доля 1, остальное — по содержимому.
  const wxSize fitted = GetSize();
  SetSize(std::max(fitted.GetWidth(), FromDIP(680)), std::max(fitted.GetHeight(), FromDIP(680)));
  apply_dark(this);
  sync_cd_ui();
  server_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) { fill_groups(); });
  cd_before_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { sync_cd_ui(); });
  preset_->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent&) { apply_preset_choice(); });
  save->Bind(wxEVT_BUTTON, &CommandDialog::on_ok, this);
}

void CommandDialog::apply_preset_choice() {
  auto chosen = std::string(preset_->GetValue().utf8_string());
  const PresetTemplate* tmpl = nullptr;
  for (const auto& p : presets_) {
    if (p.name == chosen) {
      tmpl = &p;
      break;
    }
  }
  if (!tmpl) return;

  std::string app = kDefaultAppDir;
  std::string branch = kDefaultBranch;
  std::string pm2 = kDefaultPm2;
  const auto server_name = trim(std::string(server_->GetValue().utf8_string()));
  for (const auto& s : servers_) {
    if (s.name == server_name) {
      if (!s.app_dir.empty()) app = s.app_dir;
      if (!s.git_branch.empty()) branch = s.git_branch;
      if (!s.pm2_name.empty()) pm2 = s.pm2_name;
      break;
    }
  }
  auto exp = expand_preset(*tmpl, app, branch, pm2);
  name_->SetValue(wxString::FromUTF8(exp.name));
  comment_->SetValue(wxString::FromUTF8(exp.comment));
  timeout_->SetValue(std::to_wstring(exp.timeout_sec));
  login_->SetValue(exp.login_shell);
  confirm_->SetValue(exp.confirm_before_run);
  text_->SetValue(wxString::FromUTF8(exp.command));
  if (!exp.working_dir.empty()) {
    working_dir_->SetValue(wxString::FromUTF8(exp.working_dir));
    cd_before_->SetValue(true);
  }
  sync_cd_ui();
}

void CommandDialog::fill_groups() {
  auto server_name = trim(std::string(server_->GetValue().utf8_string()));
  std::string sid;
  for (const auto& s : servers_) {
    if (s.name == server_name) {
      sid = s.id;
      break;
    }
  }
  group_->Clear();
  group_ids_.clear();
  group_->Append(L"Общее");
  group_ids_.push_back("");
  int sel = 0;
  for (const auto& g : groups_) {
    if (g.server_id != sid) continue;
    group_->Append(wxString::FromUTF8(g.name));
    group_ids_.push_back(g.id);
    if (g.id == command_.group_id) sel = static_cast<int>(group_ids_.size()) - 1;
  }
  group_->SetSelection(sel);
}

void CommandDialog::sync_cd_ui() {
  working_dir_->Enable(cd_before_->GetValue());
}

void CommandDialog::on_ok(wxCommandEvent&) {
  auto name = trim(std::string(name_->GetValue().utf8_string()));
  auto server_name = trim(std::string(server_->GetValue().utf8_string()));
  auto cmd = trim(std::string(text_->GetValue().utf8_string()));
  if (name.empty() || cmd.empty() || server_name.empty()) {
    wxMessageBox(L"Заполните название, VPS и команду.", L"Проверка", wxOK | wxICON_WARNING, this);
    return;
  }
  int timeout = 180;
  if (!parse_int(std::string(timeout_->GetValue().utf8_string()), timeout) || timeout < 1) {
    wxMessageBox(L"Таймаут должен быть положительным числом.", L"Проверка", wxOK | wxICON_WARNING, this);
    return;
  }
  std::string sid;
  for (const auto& s : servers_) {
    if (s.name == server_name) {
      sid = s.id;
      break;
    }
  }
  result = command_;
  result.name = name;
  result.comment = trim(std::string(comment_->GetValue().utf8_string()));
  result.server_id = sid;
  result.command = cmd;
  result.timeout_sec = timeout;
  result.login_shell = login_->GetValue();
  result.confirm_before_run = confirm_->GetValue();
  result.cd_before_run = cd_before_->GetValue();
  result.working_dir = trim(std::string(working_dir_->GetValue().utf8_string()));
  int fsel = group_->GetSelection();
  if (fsel >= 0 && fsel < static_cast<int>(group_ids_.size())) {
    result.group_id = group_ids_[static_cast<std::size_t>(fsel)];
  } else {
    result.group_id.clear();
  }
  const int shell_sel = shell_->GetSelection();
  if (shell_sel <= 0) {
    result.remote_shell.clear();
  } else if (shell_sel == 2) {
    result.remote_shell = "sh";
  } else {
    result.remote_shell = "bash";
  }
  accepted = true;
  EndModal(wxID_OK);
}

BundleDialog::BundleDialog(wxWindow* parent, const Bundle& bundle, const Config& config, const wxString& title)
    : PositionedDialog(parent, title, wxSize(760, 560)), bundle_(bundle), config_(config),
      selected_ids_(bundle.command_ids) {
  auto* body = new wxPanel(this);
  auto* form = new wxFlexGridSizer(2, 2, 6, 8);
  form->AddGrowableCol(1);
  name_ = labeled_entry(body, form, L"Название", wxString::FromUTF8(bundle.name));
  interval_ = labeled_entry(body, form, L"Пауза между командами, с",
                            wxString::FromUTF8(std::to_string(bundle.interval_sec)));

  auto* lists = new wxBoxSizer(wxHORIZONTAL);
  auto* left = new wxBoxSizer(wxVERTICAL);
  left->Add(new wxStaticText(body, wxID_ANY, L"Доступные команды (все группы)"), 0, wxBOTTOM, 4);
  available_ = new StripedListCtrl(body, wxID_ANY, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  available_->AppendColumn(L"Группа", wxLIST_FORMAT_LEFT, FromDIP(120));
  available_->AppendColumn(L"Команда", wxLIST_FORMAT_LEFT, FromDIP(200));
  left->Add(available_, 1, wxEXPAND);

  auto* mid = new wxBoxSizer(wxVERTICAL);
  mid->AddStretchSpacer();
  auto* add = make_button(body, L"→", BtnIcon::None);
  auto* rem = make_button(body, L"←", BtnIcon::None);
  mid->Add(add, 0, wxBOTTOM, 8);
  mid->Add(rem, 0);
  mid->AddStretchSpacer();

  auto* right = new wxBoxSizer(wxVERTICAL);
  right->Add(new wxStaticText(body, wxID_ANY, L"Порядок запуска"), 0, wxBOTTOM, 4);
  selected_ = new StripedListCtrl(body, wxID_ANY, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  selected_->AppendColumn(L"#", wxLIST_FORMAT_LEFT, FromDIP(36));
  selected_->AppendColumn(L"Группа", wxLIST_FORMAT_LEFT, FromDIP(110));
  selected_->AppendColumn(L"Команда", wxLIST_FORMAT_LEFT, FromDIP(180));
  right->Add(selected_, 1, wxEXPAND);
  auto* order = new wxBoxSizer(wxHORIZONTAL);
  auto* up = make_button(body, L"Вверх", BtnIcon::ArrowUp);
  auto* down = make_button(body, L"Вниз", BtnIcon::ArrowDown);
  auto* dup = make_button(body, L"Копировать", BtnIcon::Copy);
  order->Add(up, 0, wxRIGHT, 8);
  order->Add(down, 0, wxRIGHT, 8);
  order->Add(dup);
  right->Add(order, 0, wxTOP, 8);

  lists->Add(left, 1, wxEXPAND);
  lists->Add(mid, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
  lists->Add(right, 1, wxEXPAND);

  auto* hint = new wxStaticText(
      body, wxID_ANY,
      L"Добавленная команда исчезает слева. Чтобы повторить шаг, выберите его справа и нажмите «Копировать».");
  hint->SetName(L"muted");
  hint->SetForegroundColour(Theme::muted());

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* save = accent_button(body, L"Сохранить", BtnIcon::Save);
  btns->Add(save, 0, wxRIGHT, 8);
  btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
  save->SetDefault();

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(form, 0, wxEXPAND | wxALL, 12);
  root->Add(hint, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
  root->Add(lists, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);
  root->Add(btns, 0, wxEXPAND | wxALL, 12);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizerAndFit(outer);
  SetMinSize(FromDIP(wxSize(640, 420)));
  apply_dark(this);
  style_list(available_);
  style_list(selected_);
  rebuild_lists();

  add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_selected(); });
  rem->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { remove_selected(); });
  up->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { move_selected(-1); });
  down->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { move_selected(1); });
  dup->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { duplicate_selected(); });
  available_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { add_selected(); });
  selected_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { remove_selected(); });
  save->Bind(wxEVT_BUTTON, &BundleDialog::on_ok, this);
}

std::string BundleDialog::group_label(const Command& cmd) const {
  if (cmd.group_id.empty()) return "Общее";
  if (auto* g = config_.group_by_id(cmd.group_id)) return g->name;
  return "Общее";
}

void BundleDialog::rebuild_lists() {
  available_ids_.clear();
  for (const auto& c : config_.commands_for(bundle_.server_id)) {
    if (std::find(selected_ids_.begin(), selected_ids_.end(), c.id) == selected_ids_.end()) {
      available_ids_.push_back(c.id);
    }
  }
  available_->DeleteAllItems();
  for (std::size_t i = 0; i < available_ids_.size(); ++i) {
    auto* c = config_.command_by_id(available_ids_[i]);
    if (!c) continue;
    long row = available_->InsertItem(static_cast<long>(i), wxString::FromUTF8(group_label(*c)));
    available_->SetItem(row, 1, wxString::FromUTF8(c->name));
  }
  selected_->DeleteAllItems();
  std::vector<std::string> kept;
  for (std::size_t i = 0; i < selected_ids_.size(); ++i) {
    auto* c = config_.command_by_id(selected_ids_[i]);
    if (!c) continue;
    kept.push_back(c->id);
    long row = selected_->InsertItem(selected_->GetItemCount(),
                                     wxString::FromUTF8(std::to_string(kept.size())));
    selected_->SetItem(row, 1, wxString::FromUTF8(group_label(*c)));
    selected_->SetItem(row, 2, wxString::FromUTF8(c->name));
  }
  selected_ids_ = std::move(kept);
}

void BundleDialog::add_selected() {
  long i = available_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || i >= static_cast<long>(available_ids_.size())) return;
  selected_ids_.push_back(available_ids_[static_cast<std::size_t>(i)]);
  rebuild_lists();
  if (selected_->GetItemCount() > 0) {
    long last = selected_->GetItemCount() - 1;
    selected_->SetItemState(last, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                            wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
}

void BundleDialog::remove_selected() {
  long i = selected_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || i >= static_cast<long>(selected_ids_.size())) return;
  selected_ids_.erase(selected_ids_.begin() + i);
  rebuild_lists();
}

void BundleDialog::duplicate_selected() {
  long i = selected_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || i >= static_cast<long>(selected_ids_.size())) return;
  auto id = selected_ids_[static_cast<std::size_t>(i)];
  selected_ids_.insert(selected_ids_.begin() + static_cast<std::size_t>(i) + 1, id);
  rebuild_lists();
  long next = i + 1;
  if (next < selected_->GetItemCount()) {
    selected_->SetItemState(next, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                            wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
}

void BundleDialog::move_selected(int delta) {
  long i = selected_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0) return;
  int n = static_cast<int>(selected_ids_.size());
  int to = static_cast<int>(i) + delta;
  if (to < 0 || to >= n) return;
  std::swap(selected_ids_[static_cast<std::size_t>(i)], selected_ids_[static_cast<std::size_t>(to)]);
  rebuild_lists();
  selected_->SetItemState(to, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                          wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
}

void BundleDialog::on_ok(wxCommandEvent&) {
  auto name = trim(std::string(name_->GetValue().utf8_string()));
  if (name.empty()) {
    wxMessageBox(L"Укажите название связки.", L"Связка", wxOK | wxICON_WARNING, this);
    return;
  }
  if (selected_ids_.empty()) {
    wxMessageBox(L"Добавьте хотя бы одну команду.", L"Связка", wxOK | wxICON_WARNING, this);
    return;
  }
  int interval = bundle_.interval_sec;
  if (!parse_int(std::string(interval_->GetValue().utf8_string()), interval) || interval < 0) {
    wxMessageBox(L"Пауза — целое число секунд (0 и больше).", L"Связка", wxOK | wxICON_WARNING, this);
    return;
  }
  result = bundle_;
  result.name = name;
  result.interval_sec = clamp_int(interval, 0, 3600);
  result.command_ids = selected_ids_;
  accepted = true;
  EndModal(wxID_OK);
}

ForgotMasterAction ask_forgot_master_password(wxWindow* parent) {
  class Dlg : public PositionedDialog {
   public:
    ForgotMasterAction choice = ForgotMasterAction::Cancel;
    explicit Dlg(wxWindow* parent)
        : PositionedDialog(parent, L"Забыли мастер-пароль?", wxSize(520, 360)) {
      auto* body = new wxPanel(this);
      auto* intro = new wxStaticText(
          body, wxID_ANY,
          L"Восстановить фразу нельзя. Можно сбросить хранилище и задать новый мастер-пароль "
          L"или продолжить без него.");
      intro->Wrap(FromDIP(460));

      auto* keep = make_button(body, L"Оставить данные без паролей…", BtnIcon::Save);
      auto* keep_hint = new wxStaticText(
          body, wxID_ANY,
          L"VPS, команды, связки, задания резерва и настройки останутся. Пароли VPS и пароли БД "
          L"в резервах будут стёрты — их нужно ввести заново. Пути к SSH-ключам сохранятся. "
          L"Затем можно задать новый мастер-пароль или продолжить без него.");
      keep_hint->Wrap(FromDIP(460));
      keep_hint->SetName(L"muted");
      keep_hint->SetForegroundColour(Theme::muted());

      auto* full = make_button(body, L"Полный сброс…", BtnIcon::Trash);
      auto* full_hint = new wxStaticText(
          body, wxID_ANY,
          L"Удалятся все VPS, команды, связки, задания резерва и настройки. Чистый старт. "
          L"Журнал запусков и замеры состояния не трогаем. Затем — новый мастер-пароль или без него.");
      full_hint->Wrap(FromDIP(460));
      full_hint->SetName(L"muted");
      full_hint->SetForegroundColour(Theme::muted());

      auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      btns->Add(cancel);

      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(intro, 0, wxEXPAND | wxALL, 16);
      root->Add(keep, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
      root->Add(keep_hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->AddSpacer(FromDIP(12));
      root->Add(full, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
      root->Add(full_hint, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->AddStretchSpacer();
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);
      outer->SetSizeHints(this);

      keep->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choice = ForgotMasterAction::KeepData;
        EndModal(wxID_OK);
      });
      full->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choice = ForgotMasterAction::FullReset;
        EndModal(wxID_OK);
      });
    }
  };
  Dlg dlg(parent);
  if (dlg.ShowModal() != wxID_OK) return ForgotMasterAction::Cancel;
  return dlg.choice;
}

MasterPasswordDialog::MasterPasswordDialog(wxWindow* parent, Config& config, SessionVault& vault)
    : PositionedDialog(parent, L"Мастер-пароль", wxSize(480, config.has_vault ? 320 : 360)),
      config_(config),
      vault_(vault),
      setup_(!config.has_vault) {
  auto* body = new wxPanel(this);
  auto* intro = new wxStaticText(
      body, wxID_ANY,
      setup_ ? L"Задайте мастер-пароль — им шифруются пароли VPS. Фразу восстановить нельзя.\n"
               L"Можно продолжить без него: пароли сохранятся через защиту Windows (DPAPI); "
               L"мастер-пароль можно включить позже в Настройках."
             : L"Введите мастер-пароль, чтобы открыть сохранённые пароли VPS.");
  intro->Wrap(420);
  auto* form = new wxFlexGridSizer(3, 2, 8, 8);
  form->AddGrowableCol(1);
  form->Add(new wxStaticText(body, wxID_ANY, L"Мастер-пароль"), 0, wxALIGN_CENTER_VERTICAL);
  pw_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
  style_text(pw_);
  form->Add(pw_, 1, wxEXPAND);
  if (setup_) {
    form->Add(new wxStaticText(body, wxID_ANY, L"Ещё раз"), 0, wxALIGN_CENTER_VERTICAL);
    pw2_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
    style_text(pw2_);
    form->Add(pw2_, 1, wxEXPAND);
    auto* hint = new wxStaticText(body, wxID_ANY, wxString::Format(L"Не короче %d символов.", kMinPasswordLen));
    hint->SetName(L"muted");
    hint->SetForegroundColour(Theme::muted());
    form->Add(new wxStaticText(body, wxID_ANY, L""), 0);
    form->Add(hint, 1);
  }
  error_ = new wxStaticText(body, wxID_ANY, L"");
  error_->SetName(L"error");
  error_->SetForegroundColour(Theme::err());
  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  if (!setup_) {
    auto* forgot = make_button(body, L"Забыл мастер-пароль…", BtnIcon::Key);
    forgot->Bind(wxEVT_BUTTON, &MasterPasswordDialog::on_forgot, this);
    btns->Add(forgot, 0, wxRIGHT, 8);
  } else {
    auto* skip = make_button(body, L"Без мастер-пароля", BtnIcon::Cancel);
    skip->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
      config_.settings.no_master_password = true;
      config_.has_vault = false;
      config_.needs_migration = false;
      ok = true;
      EndModal(kIdMasterPasswordSkip);
    });
    btns->Add(skip, 0, wxRIGHT, 8);
  }
  btns->AddStretchSpacer();
  continue_btn_ = accent_button(body, L"Продолжить", BtnIcon::Check);
  btns->Add(continue_btn_, 0, wxRIGHT, 8);
  btns->Add(make_button(body, L"Выход", BtnIcon::Cancel, wxID_CANCEL));
  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(intro, 0, wxALL, 16);
  root->Add(form, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
  root->Add(error_, 0, wxLEFT | wxRIGHT | wxTOP, 16);
  root->Add(btns, 0, wxEXPAND | wxALL, 16);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  continue_btn_->SetDefault();
  continue_btn_->Bind(wxEVT_BUTTON, &MasterPasswordDialog::on_submit, this);
  if (!setup_) refresh_lockout();
}

void MasterPasswordDialog::refresh_lockout() {
  auto msg = lockout_message(config_.settings);
  if (!msg.empty()) {
    error_->SetLabel(wxString::FromUTF8(msg));
    pw_->Enable(false);
    continue_btn_->Enable(false);
    return;
  }
  error_->SetLabel(L"");
  pw_->Enable(true);
  continue_btn_->Enable(true);
}

void MasterPasswordDialog::on_forgot(wxCommandEvent&) {
  const auto action = ask_forgot_master_password(this);
  if (action == ForgotMasterAction::Cancel) return;

  if (action == ForgotMasterAction::KeepData) {
    if (!ask_confirm(
            this, L"Стереть пароли",
            L"Мастер-пароль восстановить нельзя.\n\n"
            L"Будут безвозвратно стёрты все сохранённые пароли VPS и пароли БД в заданиях резерва. "
            L"Список серверов, команды, связки, настройки и пути к SSH-ключам останутся.\n\n"
            L"После этого можно задать новый мастер-пароль или продолжить без него, "
            L"и заново ввести пароли серверов (или полагаться на ключи).",
            L"Стереть пароли", false, BtnIcon::Key)) {
      return;
    }
    if (!ask_confirm(this, L"Подтверждение",
                     L"Пароли будут удалены из конфига. Продолжить?", L"Продолжить", false)) {
      return;
    }
    try {
      clear_config_secrets(config_);
      wipe_secrets_from_config_file();
      record_success();
      vault_.lock();
    } catch (const std::exception& exc) {
      wxMessageBox(L"Не удалось сбросить пароли: " + wxString::FromUTF8(exc.what()), L"Мастер-пароль",
                   wxOK | wxICON_ERROR, this);
      return;
    }
    EndModal(kIdMasterPasswordReset);
    return;
  }

  if (!ask_confirm(
          this, L"Полный сброс",
          L"Будут удалены все VPS, команды, группы, связки, задания резерва и настройки приложения. "
          L"Это нельзя отменить.\n\n"
          L"Журнал запусков и замеры состояния останутся в папке данных.\n\n"
          L"Затем можно задать новый мастер-пароль или продолжить без него.",
          L"Сбросить всё", false, BtnIcon::Trash)) {
    return;
  }
  if (!ask_confirm(this, L"Последнее подтверждение",
                   L"Точно удалить весь конфиг FaTTY и начать с нуля?", L"Удалить всё", false,
                   BtnIcon::Trash)) {
    return;
  }
  try {
    reset_config_fresh(config_);
    delete_config_file();
    record_success();
    vault_.lock();
  } catch (const std::exception& exc) {
    wxMessageBox(L"Не удалось сбросить конфиг: " + wxString::FromUTF8(exc.what()), L"Мастер-пароль",
                 wxOK | wxICON_ERROR, this);
    return;
  }
  EndModal(kIdMasterPasswordReset);
}

void MasterPasswordDialog::on_submit(wxCommandEvent&) {
  auto password = std::string(pw_->GetValue().utf8_string());
  error_->SetLabel(L"");
  if (!setup_) {
    auto blocked = lockout_message(config_.settings);
    if (!blocked.empty()) {
      error_->SetLabel(wxString::FromUTF8(blocked));
      refresh_lockout();
      return;
    }
  }
  try {
    if (setup_) {
      if (password != std::string(pw2_->GetValue().utf8_string())) {
        error_->SetLabel(L"Пароли не совпадают.");
        return;
      }
      auto meta = vault_.create(password);
      config_.vault = meta;
      config_.has_vault = true;
      config_.settings.no_master_password = false;
      config_.needs_migration = false;
    } else {
      if (!vault_.unlock(password, config_.vault)) {
        error_->SetLabel(wxString::FromUTF8(record_failed_attempt(config_.settings)));
        pw_->Clear();
        refresh_lockout();
        return;
      }
      record_success();
      unlock_secrets(config_, vault_);
    }
  } catch (const VaultError& exc) {
    error_->SetLabel(wxString::FromUTF8(exc.what()));
    return;
  } catch (...) {
    error_->SetLabel(L"Не удалось открыть хранилище. Проверьте пароль.");
    return;
  }
  ok = true;
  pw_->Clear();
  if (pw2_) pw2_->Clear();
  EndModal(wxID_OK);
}

ChangeMasterDialog::ChangeMasterDialog(wxWindow* parent, SessionVault& vault, bool allow_short)
    : PositionedDialog(parent, L"Сменить мастер-пароль", wxSize(460, 300)), vault_(vault), allow_short_(allow_short) {
  auto* body = new wxPanel(this);
  auto* intro = new wxStaticText(body, wxID_ANY, L"Текущие пароли VPS будут перешифрованы новым мастер-паролем.");
  intro->Wrap(400);
  auto* form = new wxFlexGridSizer(3, 2, 8, 8);
  form->AddGrowableCol(1);
  old_ = labeled_entry(body, form, L"Текущий", L"", wxTE_PASSWORD);
  neu_ = labeled_entry(body, form, L"Новый", L"", wxTE_PASSWORD);
  neu2_ = labeled_entry(body, form, L"Новый ещё раз", L"", wxTE_PASSWORD);
  error_ = new wxStaticText(body, wxID_ANY, L"");
  error_->SetName(L"error");
  error_->SetForegroundColour(Theme::err());
  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* go = accent_button(body, L"Сменить", BtnIcon::Key);
  btns->Add(go, 0, wxRIGHT, 8);
  btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
  go->SetDefault();
  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(intro, 0, wxALL, 16);
  root->Add(form, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
  root->Add(error_, 0, wxALL, 16);
  root->Add(btns, 0, wxEXPAND | wxALL, 16);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  go->Bind(wxEVT_BUTTON, &ChangeMasterDialog::on_submit, this);
}

void ChangeMasterDialog::on_submit(wxCommandEvent&) {
  auto old_pw = std::string(old_->GetValue().utf8_string());
  auto new_pw = std::string(neu_->GetValue().utf8_string());
  error_->SetLabel(L"");
  if (new_pw != std::string(neu2_->GetValue().utf8_string())) {
    error_->SetLabel(L"Новые пароли не совпадают.");
    return;
  }
  int min_len = allow_short_ ? kMinPasswordLenRelaxed : kMinPasswordLen;
  if (static_cast<int>(new_pw.size()) < min_len) {
    error_->SetLabel(wxString::Format(L"Новый пароль не короче %d символов.", min_len));
    return;
  }
  if (allow_short_ && static_cast<int>(new_pw.size()) < kMinPasswordLen) {
    if (!ask_confirm(this, L"Мастер-пароль",
                     wxString::Format(L"Пароль короче %d символов — его проще подобрать.", kMinPasswordLen),
                     L"Всё равно сохранить", false)) {
      return;
    }
  }
  if (!vault_.meta() || !vault_.unlock(old_pw, *vault_.meta())) {
    error_->SetLabel(L"Неверный текущий мастер-пароль.");
    old_->Clear();
    return;
  }
  try {
    vault_.create(new_pw, min_len);
  } catch (const VaultError& exc) {
    error_->SetLabel(wxString::FromUTF8(exc.what()));
    return;
  }
  ok = true;
  EndModal(wxID_OK);
}

CreateMasterDialog::CreateMasterDialog(wxWindow* parent, Config& config, SessionVault& vault, bool allow_short)
    : PositionedDialog(parent, L"Задать мастер-пароль", wxSize(460, 300)),
      config_(config),
      vault_(vault),
      allow_short_(allow_short) {
  auto* body = new wxPanel(this);
  auto* intro = new wxStaticText(
      body, wxID_ANY,
      L"Пароли VPS будут перешифрованы мастер-паролем вместо защиты Windows (DPAPI).\n"
      L"Фразу восстановить нельзя.");
  intro->Wrap(400);
  auto* form = new wxFlexGridSizer(2, 2, 8, 8);
  form->AddGrowableCol(1);
  neu_ = labeled_entry(body, form, L"Мастер-пароль", L"", wxTE_PASSWORD);
  neu2_ = labeled_entry(body, form, L"Ещё раз", L"", wxTE_PASSWORD);
  error_ = new wxStaticText(body, wxID_ANY, L"");
  error_->SetName(L"error");
  error_->SetForegroundColour(Theme::err());
  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* go = accent_button(body, L"Создать", BtnIcon::Key);
  btns->Add(go, 0, wxRIGHT, 8);
  btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
  go->SetDefault();
  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(intro, 0, wxALL, 16);
  root->Add(form, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
  root->Add(error_, 0, wxALL, 16);
  root->Add(btns, 0, wxEXPAND | wxALL, 16);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  go->Bind(wxEVT_BUTTON, &CreateMasterDialog::on_submit, this);
}

void CreateMasterDialog::on_submit(wxCommandEvent&) {
  auto new_pw = std::string(neu_->GetValue().utf8_string());
  error_->SetLabel(L"");
  if (new_pw != std::string(neu2_->GetValue().utf8_string())) {
    error_->SetLabel(L"Пароли не совпадают.");
    return;
  }
  int min_len = allow_short_ ? kMinPasswordLenRelaxed : kMinPasswordLen;
  if (static_cast<int>(new_pw.size()) < min_len) {
    error_->SetLabel(wxString::Format(L"Пароль не короче %d символов.", min_len));
    return;
  }
  if (allow_short_ && static_cast<int>(new_pw.size()) < kMinPasswordLen) {
    if (!ask_confirm(this, L"Мастер-пароль",
                     wxString::Format(L"Пароль короче %d символов — его проще подобрать.", kMinPasswordLen),
                     L"Всё равно сохранить", false)) {
      return;
    }
  }
  try {
    auto meta = vault_.create(new_pw, min_len);
    config_.vault = meta;
    config_.has_vault = true;
    config_.settings.no_master_password = false;
    config_.needs_migration = false;
  } catch (const VaultError& exc) {
    error_->SetLabel(wxString::FromUTF8(exc.what()));
    return;
  }
  ok = true;
  neu_->Clear();
  neu2_->Clear();
  EndModal(wxID_OK);
}

bool confirm_windows_password(wxWindow* parent, const wxString& reason, const wxString& title) {
  void* hwnd = nullptr;
#ifdef __WXMSW__
  if (parent) hwnd = parent->GetHandle();
#endif
  std::wstring msg =
      reason.empty() ? std::wstring(L"Подтвердите учётную запись Windows, чтобы показать пароль.")
                     : reason.ToStdWstring();
  if (!confirm_windows_user(hwnd, msg)) {
    wxMessageBox(L"Не удалось подтвердить учётную запись Windows.",
                 title.empty() ? wxString(L"Пароль VPS") : title, wxOK | wxICON_WARNING, parent);
    return false;
  }
  return true;
}

bool confirm_export_access(wxWindow* parent, SessionVault& vault, Config& config) {
  if (config.has_vault) {
    return confirm_master_password(parent, vault, config,
                                   L"Введите мастер-пароль, чтобы выполнить экспорт.");
  }
  return confirm_windows_password(parent, L"Подтвердите учётную запись Windows, чтобы выполнить экспорт.",
                                  L"Экспорт");
}

bool confirm_master_password(wxWindow* parent, SessionVault& vault, Config& config, const wxString& reason) {
  if (!config.has_vault || !vault.meta()) {
    wxMessageBox(L"Хранилище мастер-пароля не настроено.", L"Мастер-пароль", wxOK | wxICON_WARNING, parent);
    return false;
  }

  class ConfirmMasterDialog : public PositionedDialog {
   public:
    ConfirmMasterDialog(wxWindow* parent, SessionVault& vault, Config& config, const wxString& reason)
        : PositionedDialog(parent, L"Мастер-пароль", wxSize(420, 220)), vault_(vault), config_(config) {
      auto* body = new wxPanel(this);
      wxString intro_text =
          reason.empty() ? wxString(L"Введите мастер-пароль, чтобы продолжить.") : reason;
      auto* intro = new wxStaticText(body, wxID_ANY, intro_text);
      intro->Wrap(380);
      auto* form = new wxFlexGridSizer(1, 2, 8, 8);
      form->AddGrowableCol(1);
      form->Add(new wxStaticText(body, wxID_ANY, L"Мастер-пароль"), 0, wxALIGN_CENTER_VERTICAL);
      pw_ = new wxTextCtrl(body, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PASSWORD);
      style_text(pw_);
      form->Add(pw_, 1, wxEXPAND);
      error_ = new wxStaticText(body, wxID_ANY, L"");
      error_->SetName(L"error");
      error_->SetForegroundColour(Theme::err());
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      auto* go = accent_button(body, L"Продолжить", BtnIcon::Check);
      btns->Add(go, 0, wxRIGHT, 8);
      btns->Add(make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL));
      go->SetDefault();
      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(intro, 0, wxALL, 16);
      root->Add(form, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
      root->Add(error_, 0, wxLEFT | wxRIGHT | wxTOP, 12);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);
      go->Bind(wxEVT_BUTTON, &ConfirmMasterDialog::on_submit, this);
      refresh_lockout();
    }

    bool ok = false;

   private:
    void refresh_lockout() {
      auto msg = lockout_message(config_.settings);
      if (!msg.empty()) {
        error_->SetLabel(wxString::FromUTF8(msg));
        pw_->Enable(false);
        return;
      }
      error_->SetLabel(L"");
      pw_->Enable(true);
    }

    void on_submit(wxCommandEvent&) {
      auto blocked = lockout_message(config_.settings);
      if (!blocked.empty()) {
        error_->SetLabel(wxString::FromUTF8(blocked));
        refresh_lockout();
        return;
      }
      auto password = std::string(pw_->GetValue().utf8_string());
      pw_->Clear();
      if (!vault_.meta() || !vault_.unlock(password, *vault_.meta())) {
        error_->SetLabel(wxString::FromUTF8(record_failed_attempt(config_.settings)));
        refresh_lockout();
        return;
      }
      record_success();
      ok = true;
      EndModal(wxID_OK);
    }

    SessionVault& vault_;
    Config& config_;
    wxTextCtrl* pw_{};
    wxStaticText* error_{};
  };

  ConfirmMasterDialog dlg(parent, vault, config, reason);
  return dlg.ShowModal() == wxID_OK && dlg.ok;
}

void show_revealed_password(wxWindow* parent, const wxString& title, const std::string& password) {
  class RevealPasswordDialog : public PositionedDialog {
   public:
    RevealPasswordDialog(wxWindow* parent, const wxString& title, const std::string& password)
        : PositionedDialog(parent, title, wxSize(440, 200)), password_(password) {
      auto* body = new wxPanel(this);
      auto* intro =
          new wxStaticText(body, wxID_ANY, L"Пароль виден только в этом окне. Скопируйте при необходимости.");
      intro->Wrap(400);
      intro->SetName(L"muted");
      intro->SetForegroundColour(Theme::muted());
      pw_ = new wxTextCtrl(body, wxID_ANY, wxString::FromUTF8(password), wxDefaultPosition, wxDefaultSize,
                           wxTE_READONLY | wxTE_PASSWORD);
      style_text(pw_);
      auto* show = new ThemedCheckBox(body, wxID_ANY, L"показать");
      auto* pwrow = new wxBoxSizer(wxHORIZONTAL);
      pwrow->Add(pw_, 1, wxEXPAND);
      pwrow->Add(show, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
      copied_ = new wxStaticText(body, wxID_ANY, L"");
      copied_->SetName(L"muted");
      copied_->SetForegroundColour(Theme::muted());
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      auto* copy = accent_button(body, L"Копировать", BtnIcon::Copy);
      btns->Add(copy, 0, wxRIGHT, 8);
      btns->Add(make_button(body, L"Закрыть", BtnIcon::Cancel, wxID_CANCEL));
      copy->SetDefault();
      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(intro, 0, wxEXPAND | wxALL, 16);
      root->Add(pwrow, 0, wxEXPAND | wxLEFT | wxRIGHT, 16);
      root->Add(copied_, 0, wxLEFT | wxRIGHT | wxTOP, 12);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);

      show->Bind(wxEVT_CHECKBOX, [this, show](wxCommandEvent&) {
#ifdef __WXMSW__
        auto hwnd = static_cast<HWND>(pw_->GetHWND());
        SendMessageW(hwnd, EM_SETPASSWORDCHAR, show->GetValue() ? 0 : 0x25CF, 0);
        pw_->Refresh();
#else
        (void)show;
#endif
      });
      copy->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (wxTheClipboard->Open()) {
          wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(password_)));
          wxTheClipboard->Close();
          copied_->SetLabel(L"Скопировано в буфер обмена.");
        }
      });
    }

    ~RevealPasswordDialog() override { wipe(); }

    void EndModal(int retCode) override {
      wipe();
      PositionedDialog::EndModal(retCode);
    }

   private:
    void wipe() {
      if (pw_) pw_->Clear();
      if (!password_.empty()) {
        std::fill(password_.begin(), password_.end(), '\0');
        password_.clear();
      }
    }

    std::string password_;
    wxTextCtrl* pw_{};
    wxStaticText* copied_{};
  };

  RevealPasswordDialog dlg(parent, title, password);
  dlg.ShowModal();
}

ImportChoice ask_import_options(wxWindow* parent, const wxString& filename,
                                const std::vector<ExportServerInfo>& servers, bool has_settings) {
  class Dlg : public PositionedDialog {
   public:
    ImportApply mode = ImportApply::Cancel;
    bool settings = true;
    std::vector<std::pair<std::string, std::string>> selected;
    Dlg(wxWindow* parent, const wxString& filename, const std::vector<ExportServerInfo>& servers,
        bool has_settings)
        : PositionedDialog(parent, L"Импорт", wxSize(560, 520)), servers_(servers) {
      auto* body = new wxPanel(this);
      auto* msg = new wxStaticText(
          body, wxID_ANY,
          L"Отметьте, что импортировать. «Добавить» — только новые; «Заменить всё» — текущие VPS, "
          L"команды, группы и связки удаляются и берутся из выбранного.");
      msg->Wrap(FromDIP(500));
      auto* file = new wxStaticText(body, wxID_ANY, filename);
      file->SetName(L"muted");
      file->SetForegroundColour(Theme::muted());

      auto* list_label = new wxStaticText(body, wxID_ANY, L"VPS в файле");
      scroll_ = new wxScrolledWindow(body, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_SIMPLE);
      scroll_->SetScrollRate(0, FromDIP(12));
      scroll_->SetMinSize(FromDIP(wxSize(-1, 220)));
      auto* list_sizer = new wxBoxSizer(wxVERTICAL);
      for (const auto& s : servers_) {
        wxString line = wxString::FromUTF8(s.name + "  —  " + s.host);
        line += wxString::Format(L"   (команд: %d, групп: %d, связок: %d", s.command_count, s.group_count,
                                 s.bundle_count);
        if (s.has_password) line += L", пароль";
        line += L")";
        auto* cb = new ThemedCheckBox(scroll_, wxID_ANY, line);
        cb->SetValue(true);
        list_sizer->Add(cb, 0, wxEXPAND | wxBOTTOM, 4);
        checks_.push_back(cb);
      }
      if (servers_.empty()) {
        auto* empty = new wxStaticText(scroll_, wxID_ANY, L"В файле нет VPS.");
        empty->SetName(L"muted");
        empty->SetForegroundColour(Theme::muted());
        list_sizer->Add(empty, 0, wxALL, 8);
      }
      scroll_->SetSizer(list_sizer);

      auto* sel_row = new wxBoxSizer(wxHORIZONTAL);
      auto* all = make_button(body, L"Выбрать все", BtnIcon::None);
      auto* none = make_button(body, L"Снять все", BtnIcon::None);
      sel_row->Add(all, 0, wxRIGHT, 8);
      sel_row->Add(none);

      settings_ = new ThemedCheckBox(body, wxID_ANY, L"Импортировать настройки приложения");
      settings_->SetValue(has_settings);
      settings_->Enable(has_settings);
      if (!has_settings) {
        settings_->SetLabel(L"Настройки приложения в файле отсутствуют");
      }

      auto* replace = make_button(body, L"Заменить всё", BtnIcon::Trash);
      auto* merge = accent_button(body, L"Добавить к текущим", BtnIcon::Import);
      auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
      merge->SetDefault();
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->Add(replace, 0, wxALIGN_CENTER_VERTICAL);
      btns->AddStretchSpacer();
      btns->Add(merge, 0, wxRIGHT, 8);
      btns->Add(cancel);

      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(msg, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->Add(file, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(list_label, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 14);
      root->Add(scroll_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(sel_row, 0, wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(settings_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);

      auto set_all = [this](bool on) {
        for (auto* cb : checks_) cb->SetValue(on);
      };
      all->Bind(wxEVT_BUTTON, [set_all](wxCommandEvent&) { set_all(true); });
      none->Bind(wxEVT_BUTTON, [set_all](wxCommandEvent&) { set_all(false); });
      replace->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(ImportApply::Replace); });
      merge->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(ImportApply::Merge); });
    }

   private:
    void finish(ImportApply apply_mode) {
      selected.clear();
      for (std::size_t i = 0; i < checks_.size(); ++i) {
        if (checks_[i]->GetValue()) {
          selected.emplace_back(servers_[i].name, servers_[i].host);
        }
      }
      settings = settings_->IsEnabled() && settings_->GetValue();
      if (selected.empty() && !settings) {
        wxMessageBox(L"Ничего не выбрано.", L"Импорт", wxOK | wxICON_WARNING, this);
        return;
      }
      if (selected.empty() && apply_mode == ImportApply::Replace) {
        if (!ask_confirm(this, L"Импорт",
                         L"Не выбран ни один VPS. «Заменить всё» удалит текущие VPS, команды, группы и "
                         L"связки без замены из файла.",
                         L"Заменить всё", false, BtnIcon::Trash)) {
          return;
        }
      }
      mode = apply_mode;
      EndModal(wxID_OK);
    }

    std::vector<ExportServerInfo> servers_;
    std::vector<ThemedCheckBox*> checks_;
    wxScrolledWindow* scroll_{};
    ThemedCheckBox* settings_{};
  };

  ImportChoice out;
  Dlg dlg(parent, filename, servers, has_settings);
  dlg.setup_layout(nullptr, "import_preview", true, {});
  if (dlg.ShowModal() != wxID_OK) return out;
  out.accepted = true;
  out.mode = dlg.mode;
  out.settings = dlg.settings;
  out.servers = std::move(dlg.selected);
  return out;
}

ExportChoice ask_export_options(wxWindow* parent, Config& config, SessionVault& vault,
                                const std::string& preselect_server_id) {
  class Dlg : public PositionedDialog {
   public:
    bool secrets = false;
    bool settings = true;
    std::vector<std::string> server_ids;
    Dlg(wxWindow* parent, const Config& config, const std::string& preselect)
        : PositionedDialog(parent, L"Экспорт", wxSize(540, 520)), config_(config) {
      auto* body = new wxPanel(this);
      auto* msg = new wxStaticText(
          body, wxID_ANY, L"Отметьте VPS для экспорта. Пароли в файл не попадают, пока это не отмечено.");
      msg->Wrap(FromDIP(480));

      auto* list_label = new wxStaticText(body, wxID_ANY, L"VPS");
      scroll_ = new wxScrolledWindow(body, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_SIMPLE);
      scroll_->SetScrollRate(0, FromDIP(12));
      scroll_->SetMinSize(FromDIP(wxSize(-1, 220)));
      auto* list_sizer = new wxBoxSizer(wxVERTICAL);
      const bool narrow = !preselect.empty();
      for (const auto& s : config_.servers) {
        wxString line = wxString::FromUTF8(s.name + "  —  " + s.host);
        if (s.archived) line += L"  (архив)";
        auto* cb = new ThemedCheckBox(scroll_, wxID_ANY, line);
        cb->SetValue(narrow ? s.id == preselect : true);
        list_sizer->Add(cb, 0, wxEXPAND | wxBOTTOM, 4);
        checks_.push_back(cb);
        ids_.push_back(s.id);
      }
      if (config_.servers.empty()) {
        auto* empty = new wxStaticText(scroll_, wxID_ANY, L"Нет VPS для экспорта.");
        empty->SetName(L"muted");
        empty->SetForegroundColour(Theme::muted());
        list_sizer->Add(empty, 0, wxALL, 8);
      }
      scroll_->SetSizer(list_sizer);

      auto* sel_row = new wxBoxSizer(wxHORIZONTAL);
      auto* all = make_button(body, L"Выбрать все", BtnIcon::None);
      auto* none = make_button(body, L"Снять все", BtnIcon::None);
      sel_row->Add(all, 0, wxRIGHT, 8);
      sel_row->Add(none);

      secrets_ = new ThemedCheckBox(body, wxID_ANY, L"Включить пароли VPS — в файле они будут открытым текстом");
      settings_ = new ThemedCheckBox(body, wxID_ANY, L"Включить настройки приложения");
      settings_->SetValue(!narrow);
      auto* warn = new wxStaticText(body, wxID_ANY, L"");
      warn->SetName(L"error");
      warn->SetForegroundColour(Theme::err());
      warn->Wrap(FromDIP(480));

      auto* save = accent_button(body, L"Экспорт", BtnIcon::Export);
      auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
      save->SetDefault();
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      btns->Add(save, 0, wxRIGHT, 8);
      btns->Add(cancel);

      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(msg, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->Add(list_label, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
      root->Add(scroll_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(sel_row, 0, wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(secrets_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 12);
      root->Add(settings_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(warn, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);

      auto set_all = [this](bool on) {
        for (auto* cb : checks_) cb->SetValue(on);
      };
      all->Bind(wxEVT_BUTTON, [set_all](wxCommandEvent&) { set_all(true); });
      none->Bind(wxEVT_BUTTON, [set_all](wxCommandEvent&) { set_all(false); });
      secrets_->Bind(wxEVT_CHECKBOX, [this, warn](wxCommandEvent& e) {
        warn->SetLabel(e.IsChecked() ? L"Любой, кто откроет файл, увидит пароли." : L"");
        Layout();
      });
      save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        server_ids.clear();
        for (std::size_t i = 0; i < checks_.size(); ++i) {
          if (checks_[i]->GetValue()) server_ids.push_back(ids_[i]);
        }
        if (server_ids.empty()) {
          wxMessageBox(L"Выберите хотя бы один VPS.", L"Экспорт", wxOK | wxICON_WARNING, this);
          return;
        }
        secrets = secrets_->GetValue();
        settings = settings_->GetValue();
        EndModal(wxID_OK);
      });
    }

   private:
    const Config& config_;
    std::vector<ThemedCheckBox*> checks_;
    std::vector<std::string> ids_;
    wxScrolledWindow* scroll_{};
    ThemedCheckBox* secrets_{};
    ThemedCheckBox* settings_{};
  };

  ExportChoice out;
  if (config.servers.empty()) {
    wxMessageBox(L"Нет VPS для экспорта.", L"Экспорт", wxOK | wxICON_INFORMATION, parent);
    return out;
  }
  if (!confirm_export_access(parent, vault, config)) return out;
  Dlg dlg(parent, config, preselect_server_id);
  dlg.setup_layout(nullptr, "export_options", true, {});
  if (dlg.ShowModal() != wxID_OK) return out;
  out.accepted = true;
  out.secrets = dlg.secrets;
  out.settings = dlg.settings;
  out.server_ids = std::move(dlg.server_ids);
  return out;
}

bool ask_confirm(wxWindow* parent, const wxString& title, const wxString& message, const wxString& accept_label,
                 bool accept_default, BtnIcon accept_icon, const wxString& details) {
  class Dlg : public wxDialog {
   public:
    Dlg(wxWindow* parent, const wxString& title, const wxString& message, const wxString& accept_label,
        bool accept_default, BtnIcon accept_icon, const wxString& details)
        : wxDialog(parent, wxID_ANY, title) {
      bind_escape_close(this);
      auto* body = new wxPanel(this);
      auto* msg = new wxStaticText(body, wxID_ANY, message);
      msg->Wrap(FromDIP(420));
      wxTextCtrl* preview = nullptr;
      if (!details.empty()) {
        preview = new wxTextCtrl(body, wxID_ANY, details, wxDefaultPosition, FromDIP(wxSize(460, 180)),
                                 wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
        preview->SetName(L"Подробности");
        style_text(preview, true);
      }
      auto* accept = accept_default ? accent_button(body, accept_label, accept_icon)
                                    : make_button(body, accept_label, accept_icon);
      auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
      if (accept_default) accept->SetDefault();
      else cancel->SetDefault();
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      btns->Add(accept, 0, wxRIGHT, 8);
      btns->Add(cancel);
      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(msg, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      if (preview) root->Add(preview, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);
      outer->SetSizeHints(this);
      if (parent) CentreOnParent();
      if (!accept_default) cancel->SetFocus();
      else accept->SetFocus();
      accept->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_OK); });
    }
  };
  wxWeakRef<wxWindow> focus(wxWindow::FindFocus());
  Dlg dlg(parent, title, message, accept_label, accept_default, accept_icon, details);
  const bool accepted = dlg.ShowModal() == wxID_OK;
  if (parent && focus && focus->IsEnabled() && focus->IsShownOnScreen() &&
      wxGetTopLevelParent(focus.get()) == wxGetTopLevelParent(parent)) focus->SetFocus();
  return accepted;
}

MissingTool ask_missing_tool(wxWindow* parent, const wxString& app_name) {
  class Dlg : public wxDialog {
   public:
    MissingTool choice = MissingTool::Cancel;
    explicit Dlg(wxWindow* parent, const wxString& app_name) : wxDialog(parent, wxID_ANY, app_name) {
      bind_escape_close(this);
      auto* body = new wxPanel(this);
      auto* msg = new wxStaticText(body, wxID_ANY, app_name + L" не найден.");
      msg->Wrap(FromDIP(420));
      auto* download = accent_button(body, L"Скачать", BtnIcon::Download);
      auto* locate = make_button(body, L"Указать файл", BtnIcon::Folder);
      auto* cancel = make_button(body, L"Отмена", BtnIcon::Cancel, wxID_CANCEL);
      download->SetDefault();
      auto* btns = new wxBoxSizer(wxHORIZONTAL);
      btns->AddStretchSpacer();
      btns->Add(download, 0, wxRIGHT, 8);
      btns->Add(locate, 0, wxRIGHT, 8);
      btns->Add(cancel);
      auto* root = new wxBoxSizer(wxVERTICAL);
      root->Add(msg, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
      root->Add(btns, 0, wxEXPAND | wxALL, 16);
      body->SetSizer(root);
      auto* outer = new wxBoxSizer(wxVERTICAL);
      outer->Add(body, 1, wxEXPAND);
      SetSizer(outer);
      apply_dark(this);
      outer->SetSizeHints(this);
      if (parent) CentreOnParent();
      download->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choice = MissingTool::Download;
        EndModal(wxID_OK);
      });
      locate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        choice = MissingTool::Locate;
        EndModal(wxID_OK);
      });
    }
  };
  Dlg dlg(parent, app_name);
  if (dlg.ShowModal() != wxID_OK) return MissingTool::Cancel;
  return dlg.choice;
}

UpdateAvailableDialog::UpdateAvailableDialog(wxWindow* parent, const std::string& current, const std::string& latest)
    : wxDialog(parent, wxID_ANY, L"Обновления", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE) {
  bind_escape_close(this);

  auto* body = new wxPanel(this);
  auto latest_s = wxString::FromUTF8(latest.empty() ? "?" : latest);
  auto current_s = wxString::FromUTF8(current.empty() ? "?" : current);
  auto* msg = new wxStaticText(
      body, wxID_ANY,
      wxString::Format(L"Доступна версия %s (у вас %s).\nСкачать установщик?", latest_s, current_s));
  msg->Wrap(FromDIP(400));
  skip_ = new ThemedCheckBox(body, wxID_ANY, L"Больше не напоминать об этой версии");
  skip_->SetValue(false);

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* yes = accent_button(body, L"Да", BtnIcon::Check);
  auto* no = make_button(body, L"Нет", BtnIcon::Cancel);
  yes->SetDefault();
  btns->Add(yes, 0, wxRIGHT, 8);
  btns->Add(no);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(msg, 0, wxEXPAND | wxALL, 16);
  root->Add(skip_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 16);
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  outer->SetSizeHints(this);
  if (parent) CentreOnParent();

  yes->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_YES); });
  no->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_NO); });
}

bool UpdateAvailableDialog::dont_remind() const { return skip_ && skip_->GetValue(); }

WhatsNewDialog::WhatsNewDialog(wxWindow* parent, const std::string& version, const std::string& notes)
    : wxDialog(parent, wxID_ANY, L"Что нового", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE) {
  bind_escape_close(this);

  auto* body = new wxPanel(this);
  auto ver = wxString::FromUTF8(version.empty() ? "?" : version);
  auto* intro = new wxStaticText(body, wxID_ANY, wxString::Format(L"Версия %s", ver));
  intro->SetForegroundColour(Theme::muted());
  auto* msg = new wxStaticText(body, wxID_ANY, wxString::FromUTF8(notes));
  msg->Wrap(FromDIP(420));

  auto* btns = new wxBoxSizer(wxHORIZONTAL);
  btns->AddStretchSpacer();
  auto* ok = accent_button(body, L"Понятно", BtnIcon::Check, wxID_OK);
  ok->SetDefault();
  ok->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_OK); });
  btns->Add(ok);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(intro, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 16);
  root->Add(msg, 0, wxEXPAND | wxALL, 16);
  root->Add(btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 16);
  body->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(body, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  outer->SetSizeHints(this);
  if (parent) CentreOnParent();
}

}  // namespace fatty
