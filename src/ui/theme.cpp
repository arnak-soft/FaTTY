#include "ui/theme.hpp"

#include "ui/chrome.hpp"
#include "ui/striped_list.hpp"
#include "ui/terminal_view.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/fontenum.h>
#include <wx/gauge.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#endif

namespace fatty {
namespace {

bool g_dark = true;
int g_mono_pt = 12;
wxColour g_surface_accent;  // invalid = нет тона VPS

wxColour with_surface(const wxColour& base, float amount_dark, float amount_light) {
  if (!g_surface_accent.IsOk()) return base;
  return Theme::blend(base, g_surface_accent, g_dark ? amount_dark : amount_light);
}

struct Palette {
  wxColour bg;
  wxColour chrome;
  wxColour elevated;
  wxColour btn;
  wxColour text;
  wxColour text_bright;
  wxColour muted;
  wxColour accent;
  wxColour select;
  wxColour meta;
  wxColour ok;
  wxColour err;
  wxColour warn;
  wxColour cancel;
  wxColour terminal;
  wxColour border;
  wxColour hover;
};

// Тёмная палитра в духе GitHub Dark: холодный графит с синим акцентом.
const Palette kDark{
    {0x16, 0x1b, 0x22}, {0x1c, 0x22, 0x2b}, {0x1d, 0x23, 0x2c}, {0x2a, 0x31, 0x3c},
    {0xd9, 0xde, 0xe5}, {0xf2, 0xf5, 0xf8}, {0x8b, 0x94, 0x9e}, {0x2f, 0x81, 0xf7},
    {0x1f, 0x3a, 0x5f}, {0x79, 0xc0, 0xff}, {0x3f, 0xb9, 0x50}, {0xf8, 0x51, 0x49},
    {0xd2, 0x99, 0x22}, {0xbc, 0x8c, 0xff}, {0x0d, 0x11, 0x17},
    {0x30, 0x38, 0x45}, {0x32, 0x3c, 0x4a},
};

const Palette kLight{
    {0xf6, 0xf8, 0xfa}, {0xea, 0xee, 0xf2}, {0xff, 0xff, 0xff}, {0xe6, 0xea, 0xef},
    {0x24, 0x29, 0x2f}, {0x14, 0x18, 0x1c}, {0x65, 0x6d, 0x76}, {0x09, 0x69, 0xda},
    {0xcf, 0xe4, 0xfc}, {0x05, 0x50, 0xae}, {0x1a, 0x7f, 0x37}, {0xcf, 0x22, 0x2e},
    {0x9a, 0x67, 0x00}, {0x82, 0x50, 0xdf}, {0xff, 0xff, 0xff},
    {0xd0, 0xd7, 0xde}, {0xdd, 0xe4, 0xeb},
};

const Palette& pal() { return g_dark ? kDark : kLight; }

const wxString& mono_face() {
  static const wxString face = [] {
    return wxFontEnumerator::IsValidFacename(L"Cascadia Mono") ? wxString(L"Cascadia Mono") : wxString(L"Consolas");
  }();
  return face;
}

}  // namespace

void set_theme(const std::string& name) { g_dark = name != "light"; }
bool theme_is_dark() { return g_dark; }
std::string theme_name() { return g_dark ? "dark" : "light"; }

void set_mono_point_size(int pt) { g_mono_pt = std::clamp(pt, 8, 24); }
int mono_point_size() { return g_mono_pt; }

void set_surface_accent(const wxColour& accent) { g_surface_accent = accent; }
wxColour surface_accent() { return g_surface_accent; }

wxColour Theme::bg() { return with_surface(pal().bg, 0.18f, 0.12f); }
wxColour Theme::chrome() { return with_surface(pal().chrome, 0.16f, 0.10f); }
wxColour Theme::elevated() { return with_surface(pal().elevated, 0.22f, 0.14f); }
wxColour Theme::btn() { return with_surface(pal().btn, 0.14f, 0.10f); }
wxColour Theme::text() { return pal().text; }
wxColour Theme::text_bright() { return pal().text_bright; }
wxColour Theme::muted() { return pal().muted; }
wxColour Theme::accent() { return pal().accent; }
wxColour Theme::select() { return with_surface(pal().select, 0.35f, 0.28f); }
wxColour Theme::meta() { return pal().meta; }
wxColour Theme::ok() { return pal().ok; }
wxColour Theme::err() { return pal().err; }
wxColour Theme::warn() { return pal().warn; }
wxColour Theme::cancel() { return pal().cancel; }
wxColour Theme::terminal() { return with_surface(pal().terminal, 0.12f, 0.08f); }
wxColour Theme::border() { return with_surface(pal().border, 0.20f, 0.14f); }
wxColour Theme::hover() { return with_surface(pal().hover, 0.18f, 0.12f); }
wxColour Theme::blend(const wxColour& a, const wxColour& b, float t) {
  t = std::clamp(t, 0.f, 1.f);
  auto mix = [t](unsigned char x, unsigned char y) {
    return static_cast<unsigned char>(std::lround(x + (static_cast<int>(y) - static_cast<int>(x)) * t));
  };
  return {mix(a.Red(), b.Red()), mix(a.Green(), b.Green()), mix(a.Blue(), b.Blue()), mix(a.Alpha(), b.Alpha())};
}

wxColour Theme::stripe(int row) {
  if (row % 2 == 0) return elevated();
  return blend(elevated(), theme_is_dark() ? wxColour(255, 255, 255) : wxColour(0, 0, 0),
               theme_is_dark() ? 0.11f : 0.07f);
}

wxColour Theme::sorted_header() {
  return blend(elevated(), accent(), theme_is_dark() ? 0.30f : 0.16f);
}

wxColour Theme::sorted_column(const wxColour& row_bg) {
  return blend(row_bg, accent(), theme_is_dark() ? 0.22f : 0.12f);
}

wxColour Theme::run_status(const std::string& status) {
  if (status == "ok") return ok();
  if (status == "failed" || status == "error" || status == "connection_error") return err();
  if (status == "warn") return warn();
  return warn();
}

wxColour Theme::run_status_aged(const std::string& status, double age_sec, int fade_sec, int fade_pct) {
  const wxColour bright = run_status(status);
  fade_sec = std::max(1, fade_sec);
  fade_pct = std::clamp(fade_pct, 0, 100);
  if (fade_pct <= 0) return bright;
  float age_t = 1.f;
  if (age_sec >= 0.0) {
    age_t = static_cast<float>(std::clamp(age_sec / static_cast<double>(fade_sec), 0.0, 1.0));
  }
  const float blend_t = age_t * (static_cast<float>(fade_pct) / 100.f);
  return blend(bright, muted(), blend_t);
}
wxFont Theme::ui() { return wxFont(10, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL, false, L"Segoe UI"); }
wxFont Theme::ui_small() { return wxFont(9, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL, false, L"Segoe UI"); }
wxFont Theme::ui_section() { return wxFont(11, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_SEMIBOLD, false, L"Segoe UI"); }
wxFont Theme::ui_heading() { return wxFont(14, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_SEMIBOLD, false, L"Segoe UI"); }
wxFont Theme::ui_title() { return wxFont(18, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD, false, L"Segoe UI"); }
wxFont Theme::mono() {
  return wxFont(g_mono_pt, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL, false, mono_face());
}

void polish_native_chrome(wxWindow* window) {
#ifdef _WIN32
  if (!window) return;
  HWND hwnd = static_cast<HWND>(window->GetHWND());
  if (!hwnd) return;
  if (dynamic_cast<wxGauge*>(window)) {
    if (theme_is_dark()) {
      SetWindowTheme(hwnd, L"", L"");
      const wxColour bar = Theme::accent();
      const wxColour track = Theme::btn();
      SendMessageW(hwnd, PBM_SETBARCOLOR, 0, RGB(bar.Red(), bar.Green(), bar.Blue()));
      SendMessageW(hwnd, PBM_SETBKCOLOR, 0, RGB(track.Red(), track.Green(), track.Blue()));
    } else {
      SetWindowTheme(hwnd, nullptr, nullptr);
    }
    return;
  }
  const long style = window->GetWindowStyle();
  const bool scrolls = dynamic_cast<wxTextCtrl*>(window) || dynamic_cast<wxScrolledWindow*>(window) ||
                       dynamic_cast<wxListCtrl*>(window) || (style & (wxVSCROLL | wxHSCROLL));
  if (!scrolls) return;
  if (theme_is_dark()) {
    SetWindowTheme(hwnd, L"DarkMode_Explorer", nullptr);
  } else {
    SetWindowTheme(hwnd, nullptr, nullptr);
  }
#else
  (void)window;
#endif
}

void apply_dark_titlebar(wxWindow* window) {
#ifdef _WIN32
  HWND hwnd = static_cast<HWND>(window->GetHWND());
  if (!hwnd) return;
  BOOL value = theme_is_dark() ? TRUE : FALSE;
  DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
#endif
}

// Роли задаются через SetName: "accent", "title", "section", "muted", "meta",
// "warn", "ok", "error", "chrome" (панель-полоса), "terminal" (моно-вывод),
// "mono" (моноширинный шрифт). Без роли StaticText снова получает Theme::text().
void apply_theme(wxWindow* window) {
  if (!window) return;
  polish_native_chrome(window);
  const wxString name = window->GetName();
  if (name == L"mono") {
    window->SetFont(Theme::mono());
  } else if (name != L"title" && name != L"section" && name != L"heading") {
    window->SetFont(Theme::ui());
  }
  wxWindow* parent = window->GetParent();
  const wxColour parent_bg = parent ? parent->GetBackgroundColour() : Theme::bg();
  if (dynamic_cast<RoundedCard*>(window)) {
    // Фон карточки должен совпадать с fill в on_paint — иначе StaticText/поля
    // рисуют «чужие» прямоугольники поверх подписей (тёмная тема, акцент VPS).
    window->SetBackgroundColour(Theme::elevated());
    window->SetForegroundColour(Theme::text());
  } else if (dynamic_cast<RoundButton*>(window) || dynamic_cast<RoundedNotebook*>(window) ||
             dynamic_cast<TabStrip*>(window)) {
    window->SetForegroundColour(Theme::text());
  } else if (name == L"server-header") {
    window->SetForegroundColour(Theme::text());
  } else if (name == L"card-page") {
    window->SetBackgroundColour(Theme::elevated());
    window->SetForegroundColour(Theme::text());
  } else if (name == L"accent") {
    window->SetBackgroundColour(Theme::accent());
    window->SetForegroundColour(*wxWHITE);
  } else if (name == L"title") {
    window->SetFont(Theme::ui_title());
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::text_bright());
  } else if (name == L"section") {
    window->SetFont(Theme::ui_section());
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::text());
  } else if (name == L"mono") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::text());
  } else if (name == L"heading") {
    window->SetFont(Theme::ui_heading());
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::text_bright());
  } else if (name == L"muted") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::muted());
  } else if (name == L"error") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::err());
  } else if (name == L"warn") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::warn());
  } else if (name == L"ok") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::ok());
  } else if (name == L"meta") {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::meta());
  } else if (auto* tc = dynamic_cast<wxTextCtrl*>(window)) {
    style_text(tc, name == L"terminal");
  } else if (auto* term = dynamic_cast<TerminalView*>(window)) {
    term->SetBackgroundColour(Theme::terminal());
    term->SetForegroundColour(Theme::text());
    term->SetFont(Theme::mono());
    term->sync_font();
  } else if (auto* list = dynamic_cast<StripedListCtrl*>(window)) {
    list->restyle();
  } else if (dynamic_cast<wxListCtrl*>(window)) {
    window->SetBackgroundColour(Theme::elevated());
    // Не задаём цвет текста контролу и не трогаем системную тему здесь:
    // иначе Windows затирает цвет строк. Списки с полосами вызывают style_list().
  } else if (dynamic_cast<wxNotebook*>(window)) {
    window->SetBackgroundColour(Theme::elevated());
    window->SetForegroundColour(Theme::text());
  } else if (dynamic_cast<wxButton*>(window)) {
    window->SetBackgroundColour(Theme::btn());
    window->SetForegroundColour(Theme::text_bright());
  } else if (name == L"chrome") {
    window->SetBackgroundColour(Theme::chrome());
    window->SetForegroundColour(Theme::text());
  } else if (dynamic_cast<ThemedCheckBox*>(window) || dynamic_cast<ThemedChoice*>(window) ||
             dynamic_cast<ThemedMenuBar*>(window)) {
    window->SetForegroundColour(Theme::text());
  } else if (dynamic_cast<wxStaticText*>(window) || dynamic_cast<wxCheckBox*>(window)) {
    window->SetBackgroundColour(parent_bg);
    window->SetForegroundColour(Theme::text());
  } else {
    window->SetBackgroundColour(Theme::bg());
    window->SetForegroundColour(Theme::text());
  }
  apply_dark_titlebar(window);
  for (auto* child : window->GetChildren()) {
    apply_theme(child);
  }
  window->Refresh();
}

void apply_dark(wxWindow* window) { apply_theme(window); }

void style_list(StripedListCtrl* list) {
  if (list) list->restyle();
}

void style_list_row(StripedListCtrl* list, long row, const wxColour& text) {
  if (list) list->set_row_text(row, text);
}

void style_text(wxTextCtrl* ctrl, bool terminal) {
  if (terminal) ctrl->SetName(L"terminal");
  ctrl->SetBackgroundColour(terminal ? Theme::terminal() : Theme::elevated());
  ctrl->SetForegroundColour(Theme::text());
  ctrl->SetFont(terminal ? Theme::mono() : Theme::ui());
}

bool server_ui_colour(const std::string& colour_dark, const std::string& colour_light, wxColour& out) {
  const auto& hex = theme_is_dark() ? colour_dark : colour_light;
  if (parse_hex_colour(hex, out)) return true;
  // Запас: если задан только один из двух — взять другой.
  return parse_hex_colour(theme_is_dark() ? colour_light : colour_dark, out);
}

bool parse_hex_colour(std::string_view hex, wxColour& out) {
  std::string s(hex);
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
  if (s.empty()) return false;
  if (s.front() == '#') s.erase(s.begin());
  auto hex_digit = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  auto byte_at = [&](std::size_t i) -> int {
    const int hi = hex_digit(s[i]);
    const int lo = hex_digit(s[i + 1]);
    if (hi < 0 || lo < 0) return -1;
    return (hi << 4) | lo;
  };
  if (s.size() == 3) {
    const int r = hex_digit(s[0]), g = hex_digit(s[1]), b = hex_digit(s[2]);
    if (r < 0 || g < 0 || b < 0) return false;
    out.Set(r * 17, g * 17, b * 17);
    return true;
  }
  if (s.size() == 6) {
    const int r = byte_at(0), g = byte_at(2), b = byte_at(4);
    if (r < 0 || g < 0 || b < 0) return false;
    out.Set(r, g, b);
    return true;
  }
  return false;
}

std::string colour_to_hex(const wxColour& colour) {
  if (!colour.IsOk()) return {};
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", colour.Red(), colour.Green(), colour.Blue());
  return buf;
}

wxFont server_list_font(const std::string& face, int pt) {
  wxFont font = Theme::ui();
  if (!face.empty()) font.SetFaceName(wxString::FromUTF8(face));
  if (pt > 0) font.SetPointSize(std::clamp(pt, 8, 48));
  return font;
}

}  // namespace fatty
