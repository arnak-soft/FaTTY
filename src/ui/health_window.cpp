#include "ui/health_window.hpp"

#include "core/util.hpp"
#include "ui/chrome.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/app.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

namespace fatty {
namespace {

wxColour health_colour(HealthLevel level) {
  switch (level) {
    case HealthLevel::Ok:
      return Theme::ok();
    case HealthLevel::Warn:
      return Theme::warn();
    case HealthLevel::Crit:
    case HealthLevel::Offline:
      return Theme::err();
    default:
      return Theme::muted();
  }
}

HealthLevel bar_level(double pct, int warn, int crit) { return level_from_pct(pct, warn, crit); }

wxString tone_name(HealthLevel level) {
  switch (level) {
    case HealthLevel::Crit:
    case HealthLevel::Offline:
      return L"error";
    case HealthLevel::Warn:
      return L"warn";
    case HealthLevel::Ok:
      return L"ok";
    default:
      return L"muted";
  }
}

HealthLevel delta_tone(long long delta_kb) {
  if (delta_kb > 0) return HealthLevel::Warn;
  if (delta_kb < 0) return HealthLevel::Ok;
  return HealthLevel::Unknown;
}

HealthLevel ssh_tone(int count, int warn, int crit, bool ignore) {
  if (ignore || count < 0) return HealthLevel::Unknown;
  if (count >= crit) return HealthLevel::Crit;
  if (count >= warn) return HealthLevel::Warn;
  return HealthLevel::Ok;
}

HealthLevel net_err_tone(int delta, bool ignore) {
  if (ignore || delta < 0) return HealthLevel::Unknown;
  if (delta >= kHealthNetErrCrit) return HealthLevel::Crit;
  if (delta >= kHealthNetErrWarn) return HealthLevel::Warn;
  return HealthLevel::Ok;
}

HealthLevel time_tone(const HealthSnapshot& snap, bool ignore) {
  if (ignore) return HealthLevel::Unknown;
  const double off = snap.time_offset_known ? std::fabs(snap.time_offset_sec) : 0;
  if (off >= kHealthTimeOffsetCritSec) return HealthLevel::Crit;
  if (snap.time_synced == 0 || off >= kHealthTimeOffsetWarnSec) return HealthLevel::Warn;
  if (snap.time_synced == 1) return HealthLevel::Ok;
  return HealthLevel::Unknown;
}

wxStaticText* make_tone_text(wxWindow* parent, const wxString& text, HealthLevel level) {
  auto* t = new wxStaticText(parent, wxID_ANY, text);
  t->SetName(tone_name(level));
  t->Wrap(parent->FromDIP(420));
  return t;
}

wxStaticText* make_section(wxWindow* parent, const wxString& text) {
  auto* t = new wxStaticText(parent, wxID_ANY, text);
  t->SetName(L"section");
  return t;
}

void add_kv_row(wxWindow* parent, wxSizer* root, const wxString& label, const wxString& value, HealthLevel level) {
  auto* row = new wxBoxSizer(wxHORIZONTAL);
  auto* lab = new wxStaticText(parent, wxID_ANY, label);
  lab->SetName(L"muted");
  auto* val = new wxStaticText(parent, wxID_ANY, value);
  val->SetName(tone_name(level));
  val->Wrap(parent->FromDIP(320));
  row->Add(lab, 0, wxALIGN_TOP);
  row->Add(val, 1, wxLEFT | wxALIGN_TOP, parent->FromDIP(10));
  root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, parent->FromDIP(8));
}

HealthThresholds thresholds_of(const AppSettings& st) {
  HealthThresholds t;
  t.disk_warn = st.health_disk_warn;
  t.disk_crit = st.health_disk_crit;
  t.ram_warn = st.health_ram_warn;
  t.ram_crit = st.health_ram_crit;
  t.swap_warn = st.health_swap_warn;
  t.swap_crit = st.health_swap_crit;
  t.cpu_warn = st.health_cpu_warn;
  t.cpu_crit = st.health_cpu_crit;
  t.iowait_warn = st.health_iowait_warn;
  t.iowait_crit = st.health_iowait_crit;
  t.steal_warn = st.health_steal_warn;
  t.steal_crit = st.health_steal_crit;
  t.load_warn = st.health_load_warn;
  t.load_crit = st.health_load_crit;
  t.ssh_warn = st.health_ssh_warn;
  t.ssh_crit = st.health_ssh_crit;
  return t;
}

HealthSnapshot view_snap(HealthSnapshot snap, const AppSettings& st, const HealthAlertIgnore& ignore = {}) {
  const auto th = thresholds_of(st);
  health_apply_virtual_disks(snap, st.health_show_docker_disks, th, ignore);
  apply_health_thresholds(snap, th, ignore);
  return snap;
}

void draw_h_bar(wxGraphicsContext* gfx, const wxRect& r, double pct, const wxColour& fill, const wxColour& track) {
  if (!gfx) return;
  gfx->SetAntialiasMode(wxANTIALIAS_DEFAULT);
  const double rad = std::min(6.0, r.height / 2.0);
  gfx->SetPen(wxNullPen);
  gfx->SetBrush(wxBrush(track));
  gfx->DrawRoundedRectangle(r.x, r.y, r.width, r.height, rad);
  if (pct < 0) return;
  const double w = std::max(rad * 2, r.width * std::clamp(pct, 0.0, 100.0) / 100.0);
  gfx->SetBrush(wxBrush(fill));
  gfx->DrawRoundedRectangle(r.x, r.y, w, r.height, rad);
}

class MetricBar : public wxPanel {
 public:
  MetricBar(wxWindow* parent, const wxString& title, int title_w_dip = 44)
      : wxPanel(parent, wxID_ANY), title_(title), title_w_dip_(title_w_dip) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &MetricBar::on_paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
      Refresh();
      e.Skip();
    });
  }

  void set(double pct, const wxString& caption, HealthLevel level) {
    pct_ = pct;
    caption_ = caption;
    level_ = level;
    Refresh();
  }

 protected:
  wxSize DoGetBestSize() const override { return FromDIP(wxSize(220, 22)); }

 private:
  void on_paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(Theme::elevated()));
    dc.Clear();
    wxGCDC gc(dc);
    auto* gfx = gc.GetGraphicsContext();
    const wxSize sz = GetClientSize();
    const int title_w = FromDIP(title_w_dip_);
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::muted());
    gc.DrawText(title_, FromDIP(2), (sz.y - gc.GetCharHeight()) / 2);
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::text());
    const wxSize cap = gc.GetTextExtent(caption_);
    const int cap_x = sz.x - cap.x - FromDIP(4);
    gc.DrawText(caption_, cap_x, (sz.y - cap.y) / 2);
    const int bar_x = title_w;
    const int bar_w = std::max(FromDIP(40), cap_x - bar_x - FromDIP(8));
    const int bar_h = FromDIP(10);
    const int bar_y = (sz.y - bar_h) / 2;
    if (gfx) {
      draw_h_bar(gfx, wxRect(bar_x, bar_y, bar_w, bar_h), pct_, health_colour(level_), Theme::btn());
    }
  }

  wxString title_;
  int title_w_dip_ = 44;
  double pct_ = -1;
  wxString caption_ = L"—";
  HealthLevel level_ = HealthLevel::Unknown;
};

class LoadChart : public wxPanel {
 public:
  explicit LoadChart(wxWindow* parent) : wxPanel(parent, wxID_ANY) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &LoadChart::on_paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
      Refresh();
      e.Skip();
    });
  }

  void set_load(int nproc, double l1, double l5, double l15, int warn, int crit) {
    nproc_ = nproc;
    l1_ = l1;
    l5_ = l5;
    l15_ = l15;
    warn_ = warn > 0 ? warn : 100;
    crit_ = crit > warn_ ? crit : warn_ + 50;
    Refresh();
  }

 protected:
  wxSize DoGetBestSize() const override { return FromDIP(wxSize(220, 120)); }

 private:
  void bar(wxGraphicsContext* gfx, wxGCDC& gc, int x, int w, int top, int h, double value, const wxString& label) {
    const double scale = nproc_ > 0 ? static_cast<double>(nproc_) : 1.0;
    const double pct = value < 0 ? -1 : 100.0 * value / scale;
    const HealthLevel lvl = bar_level(pct, warn_, crit_);
    const double ceil_pct = std::max(150.0, static_cast<double>(crit_));
    if (gfx) {
      gfx->SetPen(wxNullPen);
      gfx->SetBrush(wxBrush(Theme::btn()));
      gfx->DrawRoundedRectangle(x, top, w, h, 4);
      if (pct >= 0) {
        const double fh = h * std::clamp(pct, 0.0, ceil_pct) / ceil_pct;
        gfx->SetBrush(wxBrush(health_colour(lvl)));
        gfx->DrawRoundedRectangle(x, top + (h - fh), w, fh, 4);
      }
    }
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::muted());
    const wxSize ls = gc.GetTextExtent(label);
    gc.DrawText(label, x + (w - ls.x) / 2, top + h + FromDIP(2));
    wxString num = L"—";
    if (value >= 0) {
      num = wxString::Format(L"%.2f", value);
    }
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::text());
    const wxSize ns = gc.GetTextExtent(num);
    gc.DrawText(num, x + (w - ns.x) / 2, top - FromDIP(16));
  }

  void on_paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(Theme::elevated()));
    dc.Clear();
    wxGCDC gc(dc);
    auto* gfx = gc.GetGraphicsContext();
    const wxSize sz = GetClientSize();
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::muted());
    wxString head = L"Нагрузка";
    if (nproc_ > 0) {
      head += wxString::Format(L"  •  %d CPU", nproc_);
      HealthSnapshot util_snap;
      util_snap.nproc = nproc_;
      util_snap.load1 = l1_;
      util_snap.load5 = l5_;
      util_snap.load15 = l15_;
      const double util = health_load_pct(util_snap);
      if (util >= 0) head += wxString::Format(L"  •  %.0f%% ядер", util);
    }
    gc.DrawText(head, FromDIP(4), FromDIP(2));
    const int top = FromDIP(28);
    const int h = std::max(FromDIP(36), sz.y - FromDIP(52));
    const int w = FromDIP(36);
    const int gap = (sz.x - FromDIP(16) - 3 * w) / 4;
    bar(gfx, gc, FromDIP(8) + gap, w, top, h, l1_, L"1 мин");
    bar(gfx, gc, FromDIP(8) + 2 * gap + w, w, top, h, l5_, L"5 мин");
    bar(gfx, gc, FromDIP(8) + 3 * gap + 2 * w, w, top, h, l15_, L"15 мин");
  }

  int nproc_ = 0;
  double l1_ = -1;
  double l5_ = -1;
  double l15_ = -1;
  int warn_ = 100;
  int crit_ = 150;
};

class HostCard : public wxPanel {
 public:
  HostCard(wxWindow* parent, HealthWindow* owner) : wxPanel(parent), owner_(owner) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &HostCard::on_paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
      Refresh();
      e.Skip();
    });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) {
      if (owner_) owner_->select_server(id_);
    });
  }

  void set(const Server& server, const HealthSnapshot& snap, bool selected, const AppSettings& st,
           const HealthTrend& trend, std::vector<double> ram_spark, std::vector<double> disk_spark) {
    id_ = server.id;
    name_ = wxString::FromUTF8(server.name.empty() ? server.host : server.name);
    host_ = wxString::FromUTF8(server.username + "@" + server.host);
    snap_ = snap;
    selected_ = selected;
    show_cpu_ = st.health_show_cpu;
    show_ram_ = st.health_show_ram;
    show_swap_ = st.health_show_swap;
    show_disk_ = st.health_show_disk;
    thresholds_ = thresholds_of(st);
    disk_warn_ = st.health_disk_warn;
    disk_crit_ = st.health_disk_crit;
    ram_warn_ = st.health_ram_warn;
    ram_crit_ = st.health_ram_crit;
    swap_warn_ = st.health_swap_warn;
    swap_crit_ = st.health_swap_crit;
    cpu_warn_ = st.health_cpu_warn;
    cpu_crit_ = st.health_cpu_crit;
    enabled_ = server.health_enabled;
    interval_sec_ = st.health_interval_sec;
    ignore_ = server.health_ignore;
    trend_ = trend;
    ram_spark_ = std::move(ram_spark);
    disk_spark_ = std::move(disk_spark);
    const auto why = health_alert_summary(snap_, thresholds_, 4, ignore_);
    SetToolTip(why.empty() ? host_ : host_ + L"\n" + wxString::FromUTF8(why));
    Refresh();
  }

  const std::string& id() const { return id_; }

 protected:
  wxSize DoGetBestSize() const override {
    int bars = (show_cpu_ ? 1 : 0) + (show_ram_ ? 1 : 0) + (show_swap_ ? 1 : 0) + (show_disk_ ? 1 : 0);
    int extra = 0;
    if (trend_.has_prev && ((show_ram_ && trend_.mem) || (show_disk_ && trend_.disk))) extra += 16;
    if ((show_ram_ && ram_spark_.size() >= 2) || (show_disk_ && disk_spark_.size() >= 2)) extra += 18;
    return FromDIP(wxSize(260, 86 + bars * 16 + extra));
  }

 private:
  void mini_bar(wxGraphicsContext* gfx, wxGCDC& gc, int x, int y, int w, const wxString& label, double pct,
                HealthLevel level) {
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(Theme::muted());
    gc.DrawText(label, x, y - FromDIP(2));
    if (gfx) draw_h_bar(gfx, wxRect(x + FromDIP(40), y + FromDIP(2), w - FromDIP(40), FromDIP(9)), pct,
                        health_colour(level), Theme::btn());
  }

  void sparkline(wxGraphicsContext* gfx, int x, int y, int w, int h, const std::vector<double>& pts,
                 const wxColour& colour) {
    if (!gfx || pts.size() < 2 || w < 4 || h < 4) return;
    double lo = pts[0], hi = pts[0];
    for (double v : pts) {
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
    if (hi - lo < 1.0) {
      lo = std::max(0.0, lo - 1.0);
      hi = lo + 2.0;
    }
    gfx->SetPen(wxPen(colour, std::max(1, FromDIP(1))));
    const double step = static_cast<double>(w) / static_cast<double>(pts.size() - 1);
    for (std::size_t i = 1; i < pts.size(); ++i) {
      const double x0 = x + step * static_cast<double>(i - 1);
      const double x1 = x + step * static_cast<double>(i);
      const double y0 = y + h - (pts[i - 1] - lo) / (hi - lo) * h;
      const double y1 = y + h - (pts[i] - lo) / (hi - lo) * h;
      gfx->StrokeLine(x0, y0, x1, y1);
    }
  }

  void on_paint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    const wxColour bg = selected_ ? Theme::select() : Theme::elevated();
    dc.SetBackground(wxBrush(bg));
    dc.Clear();
    wxGCDC gc(dc);
    auto* gfx = gc.GetGraphicsContext();
    const wxSize sz = GetClientSize();
    const auto accent = health_colour(snap_.checking ? HealthLevel::Checking : snap_.level);
    if (gfx) {
      gfx->SetPen(wxNullPen);
      gfx->SetBrush(wxBrush(accent));
      gfx->DrawRoundedRectangle(0, FromDIP(6), FromDIP(4), sz.y - FromDIP(12), 2);
      gfx->SetPen(wxPen(selected_ ? Theme::accent() : Theme::border(), 1));
      gfx->SetBrush(wxNullBrush);
      gfx->DrawRoundedRectangle(0.5, 0.5, sz.x - 1.0, sz.y - 1.0, FromDIP(5));
    }
    gc.SetFont(Theme::ui());
    gc.SetTextForeground(Theme::text_bright());
    gc.DrawText(name_, FromDIP(14), FromDIP(8));
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(health_colour(snap_.level));
    const auto why = health_alert_summary(snap_, thresholds_, 2, ignore_);
    wxString status = wxString::FromUTF8(health_level_label(snap_.level));
    if (!why.empty()) status += L" · " + wxString::FromUTF8(why);
    {
      wxString draw = status;
      while (draw.length() > 8 && gc.GetTextExtent(draw).GetWidth() > sz.x - FromDIP(28)) {
        draw.RemoveLast();
      }
      if (draw != status && draw.length() > 1) {
        draw.RemoveLast();
        draw += L"…";
      }
      gc.DrawText(draw, FromDIP(14), FromDIP(28));
    }
    gc.SetFont(Theme::ui_small());
    gc.SetTextForeground(enabled_ && health_data_stale(snap_, interval_sec_) ? Theme::warn() : Theme::muted());
    gc.DrawText(wxString::FromUTF8(format_health_data_age(snap_, enabled_ ? interval_sec_ : 0)),
                FromDIP(14), sz.y - FromDIP(20));
    if (!enabled_) {
      gc.DrawText(L"выключен", sz.x - FromDIP(80), FromDIP(10));
    }
    int y = FromDIP(48);
    const int x = FromDIP(14);
    const int w = sz.x - FromDIP(24);
    if (show_cpu_) {
      mini_bar(gfx, gc, x, y, w, L"CPU", snap_.cpu_pct, bar_level(snap_.cpu_pct, cpu_warn_, cpu_crit_));
      y += FromDIP(16);
    }
    if (show_ram_) {
      mini_bar(gfx, gc, x, y, w, L"RAM", snap_.mem_pct, bar_level(snap_.mem_pct, ram_warn_, ram_crit_));
      y += FromDIP(16);
    }
    if (show_swap_) {
      mini_bar(gfx, gc, x, y, w, L"Swap", snap_.swap_pct, bar_level(snap_.swap_pct, swap_warn_, swap_crit_));
      y += FromDIP(16);
    }
    if (show_disk_) {
      double dp = -1;
      if (auto* d = health_root_or_worst(snap_)) dp = d->pct();
      mini_bar(gfx, gc, x, y, w, L"Диск", dp, bar_level(dp, disk_warn_, disk_crit_));
      y += FromDIP(16);
    }
    if (trend_.has_prev && ((show_ram_ && trend_.mem) || (show_disk_ && trend_.disk))) {
      std::string delta;
      if (show_ram_ && trend_.mem) delta += "RAM " + format_signed_kib(trend_.mem_used_delta_kb);
      if (show_disk_ && trend_.disk) {
        if (!delta.empty()) delta += "  ·  ";
        delta += "диск " + format_signed_kib(trend_.disk_used_delta_kb);
      }
      gc.SetFont(Theme::ui_small());
      gc.SetTextForeground(Theme::muted());
      gc.DrawText(wxString::FromUTF8(delta), x, y - FromDIP(2));
      y += FromDIP(16);
    }
    const int spark_h = FromDIP(12);
    const int spark_gap = FromDIP(6);
    int spark_x = x;
    if (show_ram_ && ram_spark_.size() >= 2) {
      const int sw = (show_disk_ && disk_spark_.size() >= 2) ? (w - spark_gap) / 2 : w;
      sparkline(gfx, spark_x, y, sw, spark_h, ram_spark_, Theme::accent());
      spark_x += sw + spark_gap;
    }
    if (show_disk_ && disk_spark_.size() >= 2) {
      const int sw = sz.x - FromDIP(24) - (spark_x - x);
      sparkline(gfx, spark_x, y, std::max(FromDIP(40), sw), spark_h, disk_spark_, Theme::ok());
    }
  }

  HealthWindow* owner_ = nullptr;
  std::string id_;
  wxString name_;
  wxString host_;
  HealthSnapshot snap_;
  HealthTrend trend_;
  std::vector<double> ram_spark_;
  std::vector<double> disk_spark_;
  bool selected_ = false;
  bool enabled_ = true;
  int interval_sec_ = 0;
  HealthAlertIgnore ignore_{};
  bool show_cpu_ = true;
  bool show_ram_ = true;
  bool show_swap_ = true;
  bool show_disk_ = true;
  HealthThresholds thresholds_{};
  int disk_warn_ = 80;
  int disk_crit_ = 90;
  int ram_warn_ = 80;
  int ram_crit_ = 90;
  int swap_warn_ = 50;
  int swap_crit_ = 80;
  int cpu_warn_ = 80;
  int cpu_crit_ = 95;
};

}  // namespace

HealthWindow::HealthWindow(wxWindow* parent, HealthMonitor* monitor, Config* config,
                           std::function<void(const std::string&)> on_refresh, std::function<void()> on_refresh_all,
                           AppSettings* settings, std::function<void()> persist)
    : wxPanel(parent),
      monitor_(monitor),
      config_(config),
      settings_(settings),
      on_refresh_(std::move(on_refresh)),
      on_refresh_all_(std::move(on_refresh_all)) {
  (void)persist;
  SetName(L"card-page");
  auto* refresh_sel = make_button(this, L"Обновить выбранный", BtnIcon::Refresh);
  auto* refresh_all = make_button(this, L"Обновить все", BtnIcon::Repeat);
  problems_only_ = new ThemedCheckBox(this, wxID_ANY, L"Только проблемные");
  problems_only_->SetToolTip(L"Предупреждения, потеря связи и устаревшие замеры");
  auto_label_ = new wxStaticText(this, wxID_ANY, L"");
  auto_label_->SetName(L"muted");
  auto_label_->SetForegroundColour(Theme::muted());

  auto* split = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
  list_ = new wxScrolledWindow(split, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxBORDER_NONE);
  list_->SetScrollRate(0, 16);
  list_sz_ = new wxBoxSizer(wxVERTICAL);
  list_->SetSizer(list_sz_);
  auto* detail_card = new RoundedCard(split);
  detail_ = new wxScrolledWindow(detail_card, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                 wxTAB_TRAVERSAL | wxBORDER_NONE);
  detail_->SetName(L"card-page");
  detail_->SetScrollRate(0, 16);
  auto* dsz = new wxBoxSizer(wxVERTICAL);
  dsz->Add(detail_, 1, wxEXPAND);
  detail_card->SetSizer(dsz);
  split->SplitVertically(list_, detail_card, FromDIP(300));
  split->SetMinimumPaneSize(FromDIP(220));

  status_ = new wxStaticText(this, wxID_ANY, L"");
  status_->SetName(L"muted");
  status_->SetForegroundColour(Theme::muted());

  auto* top = new wxBoxSizer(wxHORIZONTAL);
  top->Add(refresh_sel, 0, wxRIGHT, 8);
  top->Add(refresh_all, 0, wxRIGHT, 12);
  top->Add(problems_only_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
  top->Add(auto_label_, 1, wxALIGN_CENTER_VERTICAL);

  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(top, 0, wxEXPAND | wxALL, 8);
  root->Add(split, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
  root->Add(status_, 0, wxEXPAND | wxALL, 8);
  SetSizer(root);
  apply_dark(this);

  refresh_sel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    auto id = selected_id();
    if (id.empty() || !on_refresh_) return;
    on_refresh_(id);
  });
  refresh_all->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (on_refresh_all_) on_refresh_all_();
  });
  problems_only_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { reload(); });
  reload();
  freshness_timer_.SetOwner(this);
  Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
    if (!IsShownOnScreen()) return;
    if (problems_only_->GetValue() && visible_servers() != visible_ids_) {
      reload();
      return;
    }
    for (auto* tile : list_->GetChildren()) tile->Refresh();
    const auto* server = config_ ? config_->server_by_id(selected_id_) : nullptr;
    if (!server || !freshness_) return;
    const auto st = settings_ ? *settings_ : AppSettings{};
    auto snapshot = view_snap(monitor_->snapshot(server->id), st, server->health_ignore);
    if (monitor_->checking_id() == server->id) snapshot.level = HealthLevel::Checking;
    freshness_->SetLabel(wxString::FromUTF8(server->username + "@" + server->host + ":" +
                                           std::to_string(server->port) + "  ·  " +
                                           health_level_label(snapshot.level) + "  ·  " +
                                           format_health_data_age(snapshot, server->health_enabled ? st.health_interval_sec : 0)));
  }, freshness_timer_.GetId());
  freshness_timer_.Start(30000);
}

HealthWindow::~HealthWindow() { alive_->store(false); }

void HealthWindow::reload() {
  if (!config_ || !monitor_) return;
  rebuild_cards();
  show_detail();
  wxString auto_text;
  if (settings_ && settings_->health_auto) {
    auto_text = wxString::FromUTF8("Автопроверка: каждые " + format_interval_label(settings_->health_interval_sec));
  } else {
    auto_text = L"Автопроверка выключена — обновляйте вручную (Настройки → Состояние)";
  }
  auto_label_->SetLabel(auto_text);
  const auto checking = monitor_->checking_id();
  if (!checking.empty()) {
    auto* s = config_->server_by_id(checking);
    status_->SetLabel(L"Проверяю «" + wxString::FromUTF8(s ? s->name : checking) + L"»…");
  } else {
    status_->SetLabel(L"Последние замеры хранятся локально. Цвет шкалы — заполнение, не тревога.");
  }
}

void HealthWindow::select_server(const std::string& id) {
  selected_id_ = id;
  auto alive = alive_;
  wxTheApp->CallAfter([this, alive] {
    if (!alive->load()) return;
    rebuild_cards();
    show_detail();
  });
}

std::string HealthWindow::selected_id() const { return selected_id_; }

std::vector<std::string> HealthWindow::visible_servers() const {
  std::vector<std::string> ids;
  if (!monitor_ || !config_) return ids;
  const auto& settings = settings_ ? *settings_ : config_->settings;
  const auto now = unix_now();
  for (const auto& server : config_->servers) {
    if (server.archived) continue;
    if (problems_only_->GetValue()) {
      if (!server.health_enabled) continue;
      const auto snap = view_snap(monitor_->snapshot(server.id), settings, server.health_ignore);
      if (!health_level_is_alert(snap.level) && !health_data_stale(snap, settings.health_interval_sec, now)) continue;
    }
    ids.push_back(server.id);
  }
  return ids;
}

void HealthWindow::rebuild_cards() {
  if (!list_ || !list_sz_ || !config_ || !monitor_) return;
  visible_ids_ = visible_servers();
  if (std::find(visible_ids_.begin(), visible_ids_.end(), selected_id_) == visible_ids_.end()) {
    selected_id_ = visible_ids_.empty() ? std::string{} : visible_ids_.front();
  }
  list_sz_->Clear(true);
  const auto st = settings_ ? *settings_ : AppSettings{};
  for (const auto& id : visible_ids_) {
    const auto& server = *config_->server_by_id(id);
    auto* card = new HostCard(list_, this);
    auto snap = view_snap(monitor_->snapshot(server.id), st, server.health_ignore);
    snap.server_id = server.id;
    snap.server_name = server.name;
    if (monitor_->checking_id() == server.id) {
      snap.checking = true;
      snap.level = HealthLevel::Checking;
    }
    auto prev = view_snap(monitor_->previous(server.id), st, server.health_ignore);
    const auto trend = health_trend(snap, prev);
    auto cache = monitor_->entry(server.id);
    health_apply_virtual_disks(cache.latest, st.health_show_docker_disks, thresholds_of(st),
                               server.health_ignore);
    for (auto& h : cache.history)
      health_apply_virtual_disks(h, st.health_show_docker_disks, thresholds_of(st), server.health_ignore);
    card->set(server, snap, server.id == selected_id_, st, trend, health_spark_mem_pct(cache),
              health_spark_disk_pct(cache));
    list_sz_->Add(card, 0, wxEXPAND | wxBOTTOM, FromDIP(8));
  }
  if (visible_ids_.empty() && problems_only_->GetValue()) {
    auto* empty = new wxStaticText(list_, wxID_ANY, L"Нет VPS с проблемами");
    empty->SetForegroundColour(Theme::muted());
    list_sz_->Add(empty, 0, wxALL, FromDIP(12));
  }
  list_->FitInside();
  list_->Layout();
}

void HealthWindow::show_detail() {
  if (!detail_ || !config_) return;
  freshness_ = nullptr;
  detail_->DestroyChildren();
  auto* root = new wxBoxSizer(wxVERTICAL);
  auto* s = config_->server_by_id(selected_id_);
  if (!s) {
    auto* empty = new wxStaticText(detail_, wxID_ANY,
        problems_only_->GetValue() ? L"Здесь появятся данные выбранного проблемного VPS." : L"Выберите VPS слева.");
    empty->SetForegroundColour(Theme::muted());
    root->Add(empty, 0, wxALL, 12);
    detail_->SetSizer(root);
    detail_->Layout();
    detail_->FitInside();
    detail_->Scroll(0, 0);
    return;
  }
  const auto st = settings_ ? *settings_ : AppSettings{};
  auto snap = view_snap(monitor_->snapshot(s->id), st, s->health_ignore);
  if (monitor_->checking_id() == s->id) {
    snap.checking = true;
    snap.level = HealthLevel::Checking;
  }

  auto* title = new wxStaticText(detail_, wxID_ANY, wxString::FromUTF8(s->name));
  title->SetName(L"title");
  auto* sub = freshness_ = new wxStaticText(detail_, wxID_ANY, L"", wxDefaultPosition,
      wxDefaultSize, wxST_ELLIPSIZE_END);
  sub->SetLabel(wxString::FromUTF8(s->username + "@" + s->host + ":" + std::to_string(s->port) + "  ·  " +
                                  health_level_label(snap.level) + "  ·  " +
                                  format_health_data_age(snap, s->health_enabled ? st.health_interval_sec : 0)));
  sub->SetName(tone_name(snap.level));
  const auto th = thresholds_of(st);
  const auto why = health_alert_summary(snap, th, 6, s->health_ignore);
  wxStaticText* why_line = nullptr;
  if (!why.empty()) {
    why_line = make_tone_text(detail_, wxString::FromUTF8("Почему: " + why), snap.level);
  }

  if (st.health_show_cpu) {
    auto* cpu = new MetricBar(detail_, L"CPU", 52);
    wxString cap = wxString::FromUTF8(format_pct(snap.cpu_pct));
    cpu->set(snap.cpu_pct, cap, bar_level(snap.cpu_pct, st.health_cpu_warn, st.health_cpu_crit));
    root->Add(title, 0, wxLEFT | wxRIGHT | wxTOP, 12);
    root->Add(sub, 0, wxEXPAND | wxLEFT | wxRIGHT | (why_line ? wxTOP : wxBOTTOM), why_line ? 4 : 12);
    if (why_line) root->Add(why_line, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    root->Add(cpu, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    auto* iowait = new MetricBar(detail_, L"iowait", 52);
    iowait->set(snap.iowait_pct, wxString::FromUTF8(format_pct(snap.iowait_pct)),
                bar_level(snap.iowait_pct, st.health_iowait_warn, st.health_iowait_crit));
    root->Add(iowait, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    auto* steal = new MetricBar(detail_, L"steal", 52);
    steal->set(snap.steal_pct, wxString::FromUTF8(format_pct(snap.steal_pct)),
               bar_level(snap.steal_pct, st.health_steal_warn, st.health_steal_crit));
    root->Add(steal, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  } else {
    root->Add(title, 0, wxLEFT | wxRIGHT | wxTOP, 12);
    root->Add(sub, 0, wxEXPAND | wxLEFT | wxRIGHT | (why_line ? wxTOP : wxBOTTOM), why_line ? 4 : 12);
    if (why_line) root->Add(why_line, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  if (st.health_show_ram) {
    auto* ram = new MetricBar(detail_, L"RAM", 52);
    wxString cap = L"—";
    if (snap.mem_pct >= 0) {
      cap = wxString::FromUTF8(format_pct(snap.mem_pct) + "  " + format_kib(snap.mem_total_kb - snap.mem_avail_kb) +
                               " / " + format_kib(snap.mem_total_kb));
    }
    ram->set(snap.mem_pct, cap, bar_level(snap.mem_pct, st.health_ram_warn, st.health_ram_crit));
    root->Add(ram, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  if (st.health_show_swap) {
    auto* swap = new MetricBar(detail_, L"Swap", 52);
    wxString cap = L"—";
    if (snap.swap_total_kb <= 0 && snap.checked_at > 0) {
      cap = L"нет";
    } else if (snap.swap_pct >= 0) {
      const auto used = snap.swap_total_kb - std::min(snap.swap_free_kb, snap.swap_total_kb);
      cap = wxString::FromUTF8(format_pct(snap.swap_pct) + "  " + format_kib(used) + " / " +
                               format_kib(snap.swap_total_kb));
    }
    swap->set(snap.swap_pct, cap, bar_level(snap.swap_pct, st.health_swap_warn, st.health_swap_crit));
    root->Add(swap, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  if (st.health_show_disk) {
    auto add_disk_bar = [&](const wxString& title, double pct, const wxString& cap, HealthLevel lvl) {
      auto* disk = new MetricBar(detail_, title, 72);
      disk->set(pct, cap, lvl);
      root->Add(disk, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    };
    if (snap.disks.empty()) {
      add_disk_bar(L"Диск", -1, L"—", HealthLevel::Unknown);
    } else {
      for (const auto& d : snap.disks) {
        wxString title = L"Диск";
        if (!d.mount.empty() && d.mount != "/") {
          title = wxString::FromUTF8(d.mount);
          if (title.size() > 16) title = title.Left(15) + L"…";
        }
        wxString cap = L"—";
        const double pct = d.pct();
        if (d.total_kb > 0) {
          cap = wxString::FromUTF8(format_pct(pct) + "  " + format_kib(d.used_kb) + " / " +
                                   format_kib(d.total_kb));
        } else if (pct >= 0) {
          cap = wxString::FromUTF8(format_pct(pct));
        }
        add_disk_bar(title, pct, cap, bar_level(pct, st.health_disk_warn, st.health_disk_crit));
      }
    }
  }
  if (st.health_show_load) {
    auto* load = new LoadChart(detail_);
    load->set_load(snap.nproc, snap.load1, snap.load5, snap.load15, st.health_load_warn, st.health_load_crit);
    root->Add(load, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }

  auto prev = view_snap(monitor_->previous(s->id), st, s->health_ignore);
  const auto trend = health_trend(snap, prev);
  const auto& ig = s->health_ignore;
  if (trend.has_prev && (trend.mem || trend.swap || trend.disk || trend.net)) {
    std::string head = "С прошлой проверки";
    const auto span = format_health_span(trend.prev_checked_at, snap.checked_at);
    if (!span.empty()) head += " (" + span + ")";
    root->Add(make_section(detail_, wxString::FromUTF8(head)), 0, wxLEFT | wxRIGHT | wxTOP, 12);
    if (st.health_show_ram && trend.mem) {
      add_kv_row(detail_, root, L"RAM", wxString::FromUTF8(format_signed_kib(trend.mem_used_delta_kb)),
                 delta_tone(trend.mem_used_delta_kb));
    }
    if (st.health_show_swap && trend.swap) {
      add_kv_row(detail_, root, L"Swap", wxString::FromUTF8(format_signed_kib(trend.swap_used_delta_kb)),
                 delta_tone(trend.swap_used_delta_kb));
    }
    if (st.health_show_disk && trend.disk) {
      std::string disk = format_signed_kib(trend.disk_used_delta_kb);
      if (std::fabs(trend.disk_pct_delta) >= 0.05) {
        disk += " (" + format_signed_pct(trend.disk_pct_delta) + ")";
      }
      add_kv_row(detail_, root, wxString::FromUTF8("Диск " + trend.disk_mount), wxString::FromUTF8(disk),
                 delta_tone(trend.disk_used_delta_kb));
    }
    if (trend.net) {
      std::string net = "↓" + format_bps(trend.net_rx_bps) + "  ↑" + format_bps(trend.net_tx_bps);
      auto net_lvl = HealthLevel::Ok;
      if (trend.net_err_delta > 0) {
        net += "  +" + std::to_string(trend.net_err_delta) + " ошибок";
        net_lvl = net_err_tone(trend.net_err_delta, ig.net);
      }
      add_kv_row(detail_, root, L"Сеть", wxString::FromUTF8(net), net_lvl);
    }
  }

  root->Add(make_section(detail_, L"Сигналы"), 0, wxLEFT | wxRIGHT | wxTOP, 12);
  add_kv_row(detail_, root, L"Аптайм", wxString::FromUTF8(format_uptime_sec(snap.uptime_sec)),
             HealthLevel::Unknown);
  if (snap.reboot_required && !ig.reboot) {
    add_kv_row(detail_, root, L"Перезагрузка", L"нужна — обновления ядра или системы", HealthLevel::Warn);
  } else if (snap.reboot_required) {
    add_kv_row(detail_, root, L"Перезагрузка", L"нужна (не учитывается)", HealthLevel::Unknown);
  }
  if (snap.rebooted) {
    add_kv_row(detail_, root, L"Reboot", L"машина перезагружалась с прошлой проверки", HealthLevel::Warn);
  }
  if (snap.oom_count > 0) {
    std::string oom = std::to_string(snap.oom_count) + " в логах ядра";
    if (!snap.oom_last.empty()) oom += " · " + snap.oom_last;
    HealthLevel oom_lvl = HealthLevel::Unknown;
    if (!ig.oom) oom_lvl = snap.oom_count >= 3 ? HealthLevel::Crit : HealthLevel::Warn;
    add_kv_row(detail_, root, L"OOM", wxString::FromUTF8(oom), oom_lvl);
  }
  if (snap.net_rx_bytes >= 0 || snap.net_tx_bytes >= 0) {
    std::string net = "↓" + format_bytes(std::max(0LL, snap.net_rx_bytes)) + "  ↑" +
                      format_bytes(std::max(0LL, snap.net_tx_bytes));
    const auto errs = health_net_errs(snap);
    auto net_lvl = HealthLevel::Ok;
    if (errs > 0) {
      net += "  ·  ошибок " + std::to_string(errs);
      if (snap.net_err_delta > 0) net += " (+" + std::to_string(snap.net_err_delta) + ")";
      net_lvl = net_err_tone(snap.net_err_delta, ig.net);
    }
    const wxString net_lab =
        snap.net_if.empty() ? wxString(L"Сеть") : wxString::FromUTF8("Сеть (" + snap.net_if + ")");
    add_kv_row(detail_, root, net_lab, wxString::FromUTF8(net), net_lvl);
  }
  if (snap.ssh_fail_count >= 0) {
    std::string ssh = std::to_string(snap.ssh_fail_count) + " неудачных входов за сутки";
    if (ig.ssh) ssh += " (не учитывается)";
    add_kv_row(detail_, root, L"SSH", wxString::FromUTF8(ssh),
               ssh_tone(snap.ssh_fail_count, st.health_ssh_warn, st.health_ssh_crit, ig.ssh));
  }
  if (snap.time_synced >= 0 || snap.time_offset_known) {
    std::string time;
    if (snap.time_synced == 1) {
      time = "синхронизировано";
    } else if (snap.time_synced == 0) {
      time = "нет синхронизации";
    } else {
      time = "статус неизвестен";
    }
    if (snap.time_offset_known) {
      std::ostringstream oss;
      oss.setf(std::ios::fixed);
      oss.precision(std::fabs(snap.time_offset_sec) >= 1 ? 1 : 3);
      oss << snap.time_offset_sec;
      time += ", смещение " + oss.str() + " с";
    }
    if (ig.time) time += " (не учитывается)";
    add_kv_row(detail_, root, L"Время", wxString::FromUTF8(time), time_tone(snap, ig.time));
  }
  if (!snap.failed_units.empty()) {
    std::string failed;
    for (std::size_t i = 0; i < snap.failed_units.size(); ++i) {
      if (i) failed += ", ";
      failed += snap.failed_units[i];
    }
    HealthLevel units_lvl = HealthLevel::Unknown;
    if (!ig.failed_units) {
      units_lvl = snap.failed_units.size() >= 3 ? HealthLevel::Crit : HealthLevel::Warn;
    }
    add_kv_row(detail_, root,
               wxString::FromUTF8("Службы ×" + std::to_string(snap.failed_units.size())),
               wxString::FromUTF8(failed), units_lvl);
  }

  auto add_top = [&](const char* title_utf8, const std::vector<HealthProc>& procs, bool by_cpu) {
    if (procs.empty()) return;
    root->Add(make_section(detail_, wxString::FromUTF8(title_utf8)), 0, wxLEFT | wxRIGHT | wxTOP, 12);
    for (const auto& p : procs) {
      std::string line = std::to_string(p.pid) + "  " + p.name + "  " + format_kib(p.rss_kb);
      HealthLevel row_lvl = HealthLevel::Unknown;
      if (p.cpu_pct >= 0) {
        std::ostringstream oss;
        oss.setf(std::ios::fixed);
        oss.precision(p.cpu_pct >= 10 ? 0 : 1);
        oss << p.cpu_pct;
        line += "  " + oss.str() + "% CPU";
        if (by_cpu || p.cpu_pct >= 50) {
          row_lvl = level_from_pct(p.cpu_pct, st.health_cpu_warn, st.health_cpu_crit);
          if (row_lvl == HealthLevel::Unknown || row_lvl == HealthLevel::Ok) row_lvl = HealthLevel::Unknown;
        }
      }
      root->Add(make_tone_text(detail_, wxString::FromUTF8(line), row_lvl), 0,
                wxLEFT | wxRIGHT | wxBOTTOM, 4);
    }
  };
  add_top("Топ по RAM", snap.top_mem, false);
  add_top("Топ по CPU", snap.top_cpu, true);
  if (st.health_show_docker) {
    if (snap.docker_present) {
      root->Add(make_section(detail_, L"Docker"), 0, wxLEFT | wxRIGHT | wxTOP, 12);
      std::string docker = std::to_string(std::max(0, snap.docker_running)) + " running · " +
                           std::to_string(std::max(0, snap.docker_exited)) + " exited · " +
                           std::to_string(std::max(0, snap.docker_unhealthy)) + " unhealthy";
      HealthLevel docker_lvl = HealthLevel::Ok;
      if (snap.docker_unhealthy > 0 && !ig.docker) {
        docker_lvl = snap.docker_unhealthy >= 3 ? HealthLevel::Crit : HealthLevel::Warn;
      } else if (ig.docker && snap.docker_unhealthy > 0) {
        docker_lvl = HealthLevel::Unknown;
      }
      add_kv_row(detail_, root, L"Контейнеры", wxString::FromUTF8(docker), docker_lvl);
      if (!snap.docker_unhealthy_names.empty()) {
        std::string names;
        for (std::size_t i = 0; i < snap.docker_unhealthy_names.size(); ++i) {
          if (i) names += ", ";
          names += snap.docker_unhealthy_names[i];
        }
        add_kv_row(detail_, root, L"unhealthy", wxString::FromUTF8(names),
                   ig.docker ? HealthLevel::Unknown : HealthLevel::Warn);
      } else if (!snap.docker_exited_names.empty() && snap.docker_exited > 0) {
        std::string names;
        for (std::size_t i = 0; i < snap.docker_exited_names.size(); ++i) {
          if (i) names += ", ";
          names += snap.docker_exited_names[i];
        }
        add_kv_row(detail_, root, L"exited", wxString::FromUTF8(names), HealthLevel::Unknown);
      }
    } else if (snap.checked_at > 0) {
      add_kv_row(detail_, root, L"Docker", L"нет на сервере или нет прав", HealthLevel::Unknown);
    }
  }
  if (!snap.error.empty() && snap.level != HealthLevel::Ok) {
    root->Add(make_tone_text(detail_, wxString::FromUTF8(snap.error), HealthLevel::Crit), 0,
              wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  if (snap.error.empty() && snap.level == HealthLevel::Unknown && snap.checked_at > 0 && snap.cpu_pct < 0 &&
      snap.mem_pct < 0 && snap.disks.empty()) {
    root->Add(make_tone_text(detail_, L"Нет цифр в последней проверке — нажмите «Обновить выбранный».",
                             HealthLevel::Unknown),
              0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  if (!s->health_enabled) {
    root->Add(make_tone_text(detail_, L"Этот VPS исключён из проверки (карточка сервера).", HealthLevel::Unknown),
              0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
  }
  detail_->SetSizer(root);
  apply_dark(detail_);
  detail_->Layout();
  detail_->FitInside();
  detail_->Scroll(0, 0);
  if (auto* p = detail_->GetParent()) p->Layout();
}

}  // namespace fatty
