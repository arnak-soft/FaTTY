#include "ui/striped_list.hpp"

#include "ui/theme.hpp"

#include <wx/arrstr.h>
#include <wx/dc.h>
#include <wx/dcbuffer.h>
#include <wx/sizer.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace fatty {
namespace {

wxColour row_bg(const wxColour& base, int row, bool selected) {
  if (selected) {
    return Theme::blend(base, Theme::accent(), theme_is_dark() ? 0.20f : 0.17f);
  }
  if (row % 2 == 0) return base;
  return Theme::blend(base, theme_is_dark() ? wxColour(255, 255, 255) : wxColour(0, 0, 0),
                      theme_is_dark() ? 0.025f : 0.02f);
}

void draw_sort_arrow(wxDC& dc, wxWindow* win, int x, int y, bool ascending, const wxColour& colour) {
  const int w = win->FromDIP(8);
  const int h = win->FromDIP(5);
  wxPoint pts[3];
  if (ascending) {
    pts[0] = {x + w / 2, y};
    pts[1] = {x, y + h};
    pts[2] = {x + w, y + h};
  } else {
    pts[0] = {x, y};
    pts[1] = {x + w, y};
    pts[2] = {x + w / 2, y + h};
  }
  dc.SetPen(wxPen(colour));
  dc.SetBrush(wxBrush(colour));
  dc.DrawPolygon(3, pts);
}

void draw_empty_hint(wxDC& dc, wxWindow* win, const wxString& hint) {
  if (hint.empty()) return;
  dc.SetFont(Theme::ui());
  dc.SetTextForeground(Theme::muted());
  const int pad = win->FromDIP(16);
  const int max_w = std::max(win->FromDIP(80), win->GetClientSize().x - pad * 2);
  const int line_h = dc.GetCharHeight() + win->FromDIP(4);
  wxArrayString lines;
  wxString rest = hint;
  while (!rest.empty()) {
    const int nl = rest.Find(L'\n');
    wxString para = nl == wxNOT_FOUND ? rest : rest.Left(nl);
    rest = nl == wxNOT_FOUND ? wxString() : rest.Mid(nl + 1);
    wxString line;
    wxString word;
    auto flush_word = [&] {
      if (word.empty()) return;
      const wxString trial = line.empty() ? word : line + L" " + word;
      if (!line.empty() && dc.GetTextExtent(trial).x > max_w) {
        lines.Add(line);
        line = word;
      } else {
        line = trial;
      }
      word.clear();
    };
    for (size_t i = 0; i < para.size(); ++i) {
      if (para[i] == L' ') flush_word();
      else word += para[i];
    }
    flush_word();
    if (!line.empty()) lines.Add(line);
  }
  int y = pad;
  for (const auto& line : lines) {
    dc.DrawText(line, pad, y);
    y += line_h;
  }
}

}  // namespace

StripedListCtrl::Header::Header(StripedListCtrl* owner)
    : wxPanel(owner, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), owner_(owner) {
  SetBackgroundStyle(wxBG_STYLE_PAINT);
  SetName(L"card-page");
  Bind(wxEVT_PAINT, &Header::on_paint, this);
  Bind(wxEVT_LEFT_DOWN, &Header::on_mouse, this);
  Bind(wxEVT_LEFT_UP, &Header::on_mouse, this);
  Bind(wxEVT_MOTION, &Header::on_mouse, this);
  Bind(wxEVT_LEAVE_WINDOW, &Header::on_mouse, this);
  Bind(wxEVT_MOUSE_CAPTURE_LOST, &Header::on_capture_lost, this);
  Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
    if (e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL || e.ShiftDown()) {
      const int step = FromDIP(40);
      int delta = e.GetWheelRotation() > 0 ? -step : step;
      if (e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL) delta = -delta;
      owner_->scroll_h_by(delta);
      return;
    }
    e.Skip();
  });
}

wxSize StripedListCtrl::Header::DoGetBestSize() const { return {FromDIP(100), owner_->header_height()}; }

void StripedListCtrl::Header::on_paint(wxPaintEvent&) {
  wxAutoBufferedPaintDC dc(this);
  const wxColour base =
      owner_->GetBackgroundColour().IsOk() ? owner_->GetBackgroundColour() : Theme::elevated();
  dc.SetBackground(wxBrush(base));
  dc.Clear();
  const int h = GetClientSize().y;
  const int pad = FromDIP(6);
  const int arrow_w = FromDIP(8);
  const int arrow_h = FromDIP(5);
  const int arrow_gap = FromDIP(6);
  int x = -owner_->h_offset();
  for (std::size_t i = 0; i < owner_->columns_.size(); ++i) {
    const auto& col = owner_->columns_[i];
    const int width = owner_->display_width(static_cast<int>(i));
    const bool sorted = static_cast<int>(i) == owner_->sort_col_;
    wxRect col_rc(x, 0, width, h);
    if (sorted) {
      dc.SetPen(*wxTRANSPARENT_PEN);
      dc.SetBrush(wxBrush(Theme::sorted_header()));
      dc.DrawRectangle(col_rc);
      dc.SetPen(wxPen(Theme::accent(), FromDIP(2)));
      dc.DrawLine(x, h - FromDIP(2), x + width, h - FromDIP(2));
    }
    wxFont font = Theme::ui_small();
    if (sorted) font.SetWeight(wxFONTWEIGHT_SEMIBOLD);
    dc.SetFont(font);
    dc.SetTextForeground(sorted ? Theme::text_bright() : Theme::muted());
    wxRect cell(x + pad, 0, std::max(0, width - pad * 2), h);
    if (sorted && cell.width > arrow_w + arrow_gap) {
      cell.width -= arrow_w + arrow_gap;
    }
    dc.SetClippingRegion(cell);
    dc.DrawLabel(col.title, cell, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL);
    dc.DestroyClippingRegion();
    if (sorted && width > pad + arrow_w) {
      const int arrow_x = x + width - pad - arrow_w;
      const int arrow_y = (h - arrow_h) / 2;
      draw_sort_arrow(dc, this, arrow_x, arrow_y, owner_->sort_asc_, Theme::accent());
    }
    x += width;
    dc.SetPen(wxPen(Theme::border()));
    dc.DrawLine(x - 1, FromDIP(4), x - 1, h - FromDIP(4));
  }
  if (moving_ && drop_before_ >= 0) {
    int mark = -owner_->h_offset();
    const int n = static_cast<int>(owner_->columns_.size());
    for (int i = 0; i < drop_before_ && i < n; ++i) {
      mark += owner_->display_width(i);
    }
    dc.SetPen(wxPen(Theme::accent(), FromDIP(2)));
    dc.DrawLine(mark, FromDIP(2), mark, h - FromDIP(2));
  }
  dc.SetPen(wxPen(Theme::border()));
  dc.DrawLine(0, h - 1, GetClientSize().x, h - 1);
}

int StripedListCtrl::Header::hit_split(int x) const {
  const int abs_x = x + owner_->h_offset();
  int pos = 0;
  const int grip = FromDIP(5);
  for (int i = 0; i < static_cast<int>(owner_->columns_.size()); ++i) {
    pos += owner_->display_width(i);
    if (std::abs(abs_x - pos) <= grip) return i;
  }
  return -1;
}

int StripedListCtrl::Header::hit_column(int x) const {
  const int abs_x = x + owner_->h_offset();
  int pos = 0;
  for (int i = 0; i < static_cast<int>(owner_->columns_.size()); ++i) {
    pos += owner_->display_width(i);
    if (abs_x < pos) return i;
  }
  return -1;
}

int StripedListCtrl::Header::drop_before_at(int x) const {
  const int abs_x = x + owner_->h_offset();
  int pos = 0;
  const int n = static_cast<int>(owner_->columns_.size());
  for (int i = 0; i < n; ++i) {
    const int w = owner_->display_width(i);
    if (abs_x < pos + w / 2) return i;
    pos += w;
  }
  return n;
}

void StripedListCtrl::Header::reset_drag() {
  if (HasCapture()) ReleaseMouse();
  drag_col_ = -1;
  press_col_ = -1;
  moving_ = false;
  drop_before_ = -1;
  SetCursor(wxCURSOR_ARROW);
  Refresh();
}

void StripedListCtrl::Header::on_capture_lost(wxMouseCaptureLostEvent&) { reset_drag(); }

void StripedListCtrl::Header::on_mouse(wxMouseEvent& e) {
  const int x = e.GetX();
  if (e.LeftDown()) {
    const int split = hit_split(x);
    if (split >= 0) {
      drag_col_ = split;
      drag_start_x_ = x;
      drag_start_w_ = owner_->display_width(split);
      CaptureMouse();
      SetCursor(wxCURSOR_SIZEWE);
      return;
    }
    press_col_ = hit_column(x);
    press_x_ = x;
    moving_ = false;
    drop_before_ = -1;
    if (press_col_ >= 0) CaptureMouse();
    return;
  }
  if (e.LeftUp()) {
    if (HasCapture()) ReleaseMouse();
    if (drag_col_ >= 0) {
      owner_->emit_col_end_drag(drag_col_, -1);
      drag_col_ = -1;
      SetCursor(wxCURSOR_ARROW);
      return;
    }
    if (press_col_ >= 0) {
      if (moving_) {
        const int dest = drop_before_at(x);
        const int from = press_col_;
        if (dest != from && dest != from + 1) {
          owner_->MoveColumn(from, dest);
          owner_->emit_col_end_drag(from, dest);
        }
      } else {
        owner_->emit_col_click(press_col_);
      }
      press_col_ = -1;
      moving_ = false;
      drop_before_ = -1;
      SetCursor(wxCURSOR_ARROW);
      Refresh();
      return;
    }
    SetCursor(wxCURSOR_ARROW);
    return;
  }
  if (e.Dragging() && e.LeftIsDown()) {
    if (drag_col_ >= 0) {
      const int w = std::max(FromDIP(40), drag_start_w_ + (x - drag_start_x_));
      owner_->columns_[static_cast<std::size_t>(drag_col_)].width = w;
      owner_->update_h_scroll();
      Refresh();
      owner_->refresh_body();
      return;
    }
    if (press_col_ >= 0) {
      if (!moving_ && std::abs(x - press_x_) >= FromDIP(8)) {
        moving_ = true;
        SetCursor(wxCURSOR_HAND);
      }
      if (moving_) {
        drop_before_ = drop_before_at(x);
        Refresh();
      }
    }
    return;
  }
  if (e.Leaving() && drag_col_ < 0 && press_col_ < 0) {
    SetCursor(wxCURSOR_ARROW);
    return;
  }
  if (!e.LeftIsDown() && drag_col_ < 0 && press_col_ < 0) {
    SetCursor(hit_split(x) >= 0 ? wxCURSOR_SIZEWE : wxCURSOR_ARROW);
  }
}

StripedListCtrl::Body::Body(StripedListCtrl* owner)
    : wxVScrolledWindow(owner, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTAB_TRAVERSAL),
      owner_(owner) {
  SetBackgroundStyle(wxBG_STYLE_PAINT);
  SetName(L"card-page");
  SetRowCount(0);
  Bind(wxEVT_PAINT, &Body::on_paint, this);
  Bind(wxEVT_LEFT_DOWN, &Body::on_mouse, this);
  Bind(wxEVT_RIGHT_UP, &Body::on_mouse, this);
  Bind(wxEVT_MOTION, &Body::on_motion, this);
  Bind(wxEVT_LEAVE_WINDOW, &Body::on_leave, this);
  Bind(wxEVT_LEFT_DCLICK, &Body::on_dclick, this);
  Bind(wxEVT_KEY_DOWN, &Body::on_key, this);
  Bind(wxEVT_SIZE, &Body::on_size, this);
  Bind(wxEVT_SCROLLWIN_TOP, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_BOTTOM, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_LINEUP, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_LINEDOWN, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_PAGEUP, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_PAGEDOWN, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_THUMBTRACK, &Body::on_scroll, this);
  Bind(wxEVT_SCROLLWIN_THUMBRELEASE, &Body::on_scroll, this);
  Bind(wxEVT_MOUSEWHEEL, &Body::on_wheel, this);
}

wxCoord StripedListCtrl::Body::OnGetRowHeight(size_t) const { return owner_->row_height(); }

int StripedListCtrl::Body::hit_row(int y) const {
  if (owner_->rows_.empty()) return -1;
  const int top = static_cast<int>(GetVisibleBegin());
  int acc = 0;
  for (int i = top; i < static_cast<int>(owner_->rows_.size()); ++i) {
    const int h = owner_->row_height();
    if (y >= acc && y < acc + h) return i;
    acc += h;
    if (acc > GetClientSize().y) break;
  }
  return -1;
}

int StripedListCtrl::Body::hit_column(int x) const {
  const int abs_x = x + owner_->h_offset();
  int acc = 0;
  for (int i = 0; i < static_cast<int>(owner_->columns_.size()); ++i) {
    const int w = owner_->display_width(i);
    if (abs_x >= acc && abs_x < acc + w) return i;
    acc += w;
  }
  return -1;
}

int StripedListCtrl::Body::hit_badge(int row, int col, int x) const {
  if (row < 0 || row >= owner_->GetItemCount() || col < 0 || col >= owner_->GetColumnCount()) return -1;
  const auto& item = owner_->rows_[static_cast<std::size_t>(row)];
  if (col >= static_cast<int>(item.badges.size()) || item.badges[static_cast<std::size_t>(col)].empty()) {
    return -1;
  }
  const int abs_x = x + owner_->h_offset();
  int col_x = 0;
  for (int i = 0; i < col; ++i) col_x += owner_->display_width(i);
  const int pad = FromDIP(6);
  const int size = owner_->badge_size();
  const int gap = owner_->badge_gap();
  int bx = col_x + pad;
  const auto& badges = item.badges[static_cast<std::size_t>(col)];
  for (int i = 0; i < static_cast<int>(badges.size()); ++i) {
    if (abs_x >= bx && abs_x < bx + size) return i;
    bx += size + gap;
  }
  return -1;
}

void StripedListCtrl::Body::set_hover_tip(const wxString& tip) {
  if (tip_ == tip) return;
  tip_ = tip;
  if (tip.empty()) {
    UnsetToolTip();
  } else {
    SetToolTip(tip);
  }
}

void StripedListCtrl::Body::on_paint(wxPaintEvent&) {
  wxAutoBufferedPaintDC dc(this);
  const wxColour base =
      owner_->GetBackgroundColour().IsOk() ? owner_->GetBackgroundColour() : Theme::elevated();
  dc.SetBackground(wxBrush(base));
  dc.Clear();
  if (owner_->rows_.empty()) {
    draw_empty_hint(dc, this, owner_->empty_hint_);
    return;
  }
  const wxFont list_font = owner_->GetFont().IsOk() ? owner_->GetFont() : Theme::ui();
  dc.SetFont(list_font);
  const int h = owner_->row_height();
  const int pad = FromDIP(6);
  const int badge = owner_->badge_size();
  const int gap = owner_->badge_gap();
  const int first = static_cast<int>(GetVisibleBegin());
  const int last = static_cast<int>(GetVisibleEnd());
  for (int row = first; row < last && row < static_cast<int>(owner_->rows_.size()); ++row) {
    const auto& item = owner_->rows_[static_cast<std::size_t>(row)];
    const int y = (row - first) * h;
    wxRect row_rc(0, y, GetClientSize().x, h);
    const wxColour bg = row_bg(base, row, item.selected);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(bg));
    dc.DrawRectangle(row_rc);
    dc.SetTextForeground(item.text.IsOk() ? item.text : Theme::text());
    int x = -owner_->h_offset();
    for (int col = 0; col < static_cast<int>(owner_->columns_.size()); ++col) {
      const int w = owner_->display_width(col);
      if (col == owner_->sort_col_) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(Theme::sorted_column(bg)));
        dc.DrawRectangle(wxRect(x, y, w, h));
      }
      wxRect cell(x + pad, y, std::max(0, w - pad * 2), h);
      const bool has_badges =
          col < static_cast<int>(item.badges.size()) && !item.badges[static_cast<std::size_t>(col)].empty();
      dc.SetClippingRegion(cell);
      if (has_badges) {
        const auto& badges = item.badges[static_cast<std::size_t>(col)];
        int bx = cell.x;
        const int by = y + (h - badge) / 2;
        for (const auto& b : badges) {
          dc.SetPen(*wxTRANSPARENT_PEN);
          dc.SetBrush(wxBrush(b.colour.IsOk() ? b.colour : Theme::muted()));
          dc.DrawEllipse(bx, by, badge, badge);
          bx += badge + gap;
        }
        const int inset = static_cast<int>(badges.size()) * (badge + gap);
        cell.x += inset;
        cell.width = std::max(0, cell.width - inset);
      }
      if (cell.width > 0 && col < static_cast<int>(item.cells.size())) {
        dc.DrawLabel(item.cells[static_cast<std::size_t>(col)], cell, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL);
      }
      dc.DestroyClippingRegion();
      x += w;
    }
    dc.SetPen(wxPen(Theme::blend(base, Theme::border(), 0.55f)));
    dc.DrawLine(0, y + h - 1, row_rc.width, y + h - 1);
  }
}

void StripedListCtrl::Body::on_motion(wxMouseEvent& e) {
  const int row = hit_row(e.GetY());
  const int col = hit_column(e.GetX());
  if (row < 0 || col < 0) {
    set_hover_tip(L"");
    return;
  }
  const int bi = hit_badge(row, col, e.GetX());
  if (bi >= 0) {
    const auto& badges = owner_->rows_[static_cast<std::size_t>(row)].badges[static_cast<std::size_t>(col)];
    set_hover_tip(badges[static_cast<std::size_t>(bi)].tip);
    return;
  }
  const auto& item = owner_->rows_[static_cast<std::size_t>(row)];
  if (col >= static_cast<int>(item.cells.size())) {
    set_hover_tip(L"");
    return;
  }
  const wxString& text = item.cells[static_cast<std::size_t>(col)];
  if (text.empty()) {
    set_hover_tip(L"");
    return;
  }
  wxClientDC dc(this);
  const wxFont list_font = owner_->GetFont().IsOk() ? owner_->GetFont() : Theme::ui();
  dc.SetFont(list_font);
  const int pad = FromDIP(6);
  const int col_w = owner_->display_width(col);
  const auto badges = col < static_cast<int>(item.badges.size()) ? item.badges[static_cast<std::size_t>(col)].size() : 0;
  const int badge_width = static_cast<int>(badges) * (owner_->badge_size() + owner_->badge_gap());
  if (dc.GetTextExtent(text).x > std::max(0, col_w - pad * 2 - badge_width)) {
    set_hover_tip(text);
  } else {
    set_hover_tip(L"");
  }
}

void StripedListCtrl::Body::on_leave(wxMouseEvent&) { set_hover_tip(L""); }

void StripedListCtrl::Body::on_mouse(wxMouseEvent& e) {
  SetFocus();
  const int row = hit_row(e.GetY());
  if (row < 0) {
    if (e.LeftDown()) owner_->select_only(-1, true);
    return;
  }
  if (e.RightUp()) {
    if (owner_->single_sel_ || !(e.ControlDown() || e.ShiftDown())) {
      owner_->select_only(row, true);
    } else if (!owner_->rows_[static_cast<std::size_t>(row)].selected) {
      owner_->select_only(row, true);
    }
    owner_->emit_right_click(row);
    return;
  }
  if (owner_->single_sel_ || !(e.ControlDown() || e.ShiftDown())) {
    owner_->select_only(row, true);
  } else if (e.ShiftDown()) {
    owner_->select_range(owner_->anchor_ < 0 ? row : owner_->anchor_, row);
  } else {
    owner_->toggle_select(row);
  }
}

void StripedListCtrl::Body::on_dclick(wxMouseEvent& e) {
  const int row = hit_row(e.GetY());
  if (row >= 0) owner_->emit_activated(row);
}

void StripedListCtrl::Body::on_key(wxKeyEvent& e) {
  const int key = e.GetKeyCode();
  long cur = owner_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (key == WXK_UP || key == WXK_DOWN) {
    long next = cur;
    if (key == WXK_UP) next = std::max(0L, cur < 0 ? 0L : cur - 1);
    else next = std::min(static_cast<long>(owner_->rows_.size()) - 1, cur < 0 ? 0L : cur + 1);
    if (next >= 0 && !owner_->rows_.empty()) {
      owner_->select_only(next, true);
      ScrollToRow(static_cast<size_t>(next));
    }
    return;
  }
  if (key == WXK_LEFT || key == WXK_RIGHT) {
    owner_->scroll_h_by(key == WXK_LEFT ? -FromDIP(40) : FromDIP(40));
    return;
  }
  if (key == WXK_RETURN || key == WXK_NUMPAD_ENTER) {
    if (cur >= 0) owner_->emit_activated(cur);
    return;
  }
  e.Skip();
}

void StripedListCtrl::Body::on_size(wxSizeEvent& e) {
  owner_->update_h_scroll();
  Refresh();
  e.Skip();
}

void StripedListCtrl::Body::on_scroll(wxScrollWinEvent& e) {
  if (e.GetOrientation() != wxHORIZONTAL) {
    e.Skip();
    return;
  }
  int pos = owner_->h_offset();
  const int client = std::max(1, GetClientSize().x);
  const int max_pos = std::max(0, owner_->content_width() - client);
  const int step = FromDIP(40);
  const int page = std::max(step, client - step);
  const auto type = e.GetEventType();
  if (type == wxEVT_SCROLLWIN_LINEUP) pos -= step;
  else if (type == wxEVT_SCROLLWIN_LINEDOWN) pos += step;
  else if (type == wxEVT_SCROLLWIN_PAGEUP) pos -= page;
  else if (type == wxEVT_SCROLLWIN_PAGEDOWN) pos += page;
  else if (type == wxEVT_SCROLLWIN_TOP) pos = 0;
  else if (type == wxEVT_SCROLLWIN_BOTTOM) pos = max_pos;
  else pos = e.GetPosition();
  owner_->set_h_offset(std::clamp(pos, 0, max_pos));
}

void StripedListCtrl::Body::on_wheel(wxMouseEvent& e) {
  const bool horizontal =
      e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL || e.ShiftDown();
  if (!horizontal) {
    e.Skip();
    return;
  }
  const int step = FromDIP(40);
  const int delta = e.GetWheelRotation() > 0 ? -step : step;
  // Invert for native horizontal axis so trackpad direction feels natural.
  owner_->scroll_h_by(e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL ? -delta : delta);
}

StripedListCtrl::StripedListCtrl(wxWindow* parent, wxWindowID id, long style)
    : wxPanel(parent, id, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTAB_TRAVERSAL),
      single_sel_((style & wxLC_SINGLE_SEL) != 0) {
  SetName(L"card-page");
  SetBackgroundColour(Theme::elevated());
  header_ = new Header(this);
  body_ = new Body(this);
  auto* sz = new wxBoxSizer(wxVERTICAL);
  sz->Add(header_, 0, wxEXPAND);
  sz->Add(body_, 1, wxEXPAND);
  SetSizer(sz);
}

void StripedListCtrl::restyle() {
  SetBackgroundColour(Theme::elevated());
  if (header_) {
    header_->SetBackgroundColour(Theme::elevated());
    header_->InvalidateBestSize();
  }
  if (body_) {
    body_->SetBackgroundColour(Theme::elevated());
    body_->SetRowCount(static_cast<size_t>(GetItemCount()));
  }
  Layout();
  update_h_scroll();
  Refresh();
}

void StripedListCtrl::set_row_text(long row, const wxColour& text) {
  if (row < 0 || row >= GetItemCount()) return;
  rows_[static_cast<std::size_t>(row)].text = text.IsOk() ? text : Theme::text();
  refresh_body();
}

void StripedListCtrl::ensure_cells(Row& row) const {
  if (row.cells.size() < columns_.size()) row.cells.resize(columns_.size());
  if (row.badges.size() < columns_.size()) row.badges.resize(columns_.size());
}

long StripedListCtrl::InsertItem(long index, const wxString& label) {
  if (index < 0) index = 0;
  if (index > GetItemCount()) index = GetItemCount();
  Row row;
  row.text = Theme::text();
  ensure_cells(row);
  if (!row.cells.empty()) row.cells[0] = label;
  rows_.insert(rows_.begin() + index, std::move(row));
  body_->SetRowCount(rows_.size());
  refresh_body();
  return index;
}

void StripedListCtrl::SetItem(long row, int col, const wxString& text) {
  if (row < 0 || row >= GetItemCount() || col < 0) return;
  ensure_cells(rows_[static_cast<std::size_t>(row)]);
  if (col >= static_cast<int>(rows_[static_cast<std::size_t>(row)].cells.size())) {
    rows_[static_cast<std::size_t>(row)].cells.resize(static_cast<std::size_t>(col) + 1);
  }
  rows_[static_cast<std::size_t>(row)].cells[static_cast<std::size_t>(col)] = text;
  refresh_body();
}

void StripedListCtrl::SetItemBadges(long row, int col, std::vector<ListCellBadge> badges) {
  if (row < 0 || row >= GetItemCount() || col < 0) return;
  ensure_cells(rows_[static_cast<std::size_t>(row)]);
  if (col >= static_cast<int>(rows_[static_cast<std::size_t>(row)].badges.size())) {
    rows_[static_cast<std::size_t>(row)].badges.resize(static_cast<std::size_t>(col) + 1);
  }
  rows_[static_cast<std::size_t>(row)].badges[static_cast<std::size_t>(col)] = std::move(badges);
  refresh_body();
}

void StripedListCtrl::SetItemPtrData(long row, wxUIntPtr data) {
  if (row < 0 || row >= GetItemCount()) return;
  rows_[static_cast<std::size_t>(row)].data = data;
}

wxUIntPtr StripedListCtrl::GetItemData(long row) const {
  if (row < 0 || row >= GetItemCount()) return 0;
  return rows_[static_cast<std::size_t>(row)].data;
}

void StripedListCtrl::DeleteAllItems() {
  rows_.clear();
  anchor_ = -1;
  if (body_) body_->SetRowCount(0);
  refresh_body();
}

void StripedListCtrl::AppendColumn(const wxString& title, int, int width, bool stretch) {
  columns_.push_back({title, width > 0 ? width : FromDIP(80), stretch});
  for (auto& row : rows_) ensure_cells(row);
  update_h_scroll();
  if (header_) header_->Refresh();
  refresh_body();
}

bool StripedListCtrl::DeleteColumn(int col) {
  if (col < 0 || col >= GetColumnCount()) return false;
  columns_.erase(columns_.begin() + col);
  for (auto& row : rows_) {
    if (col < static_cast<int>(row.cells.size())) {
      row.cells.erase(row.cells.begin() + col);
    }
    if (col < static_cast<int>(row.badges.size())) {
      row.badges.erase(row.badges.begin() + col);
    }
  }
  if (sort_col_ == col) sort_col_ = -1;
  else if (sort_col_ > col) --sort_col_;
  update_h_scroll();
  if (header_) header_->Refresh();
  refresh_body();
  return true;
}

void StripedListCtrl::SetColumnWidth(int col, int width) {
  if (col < 0 || col >= GetColumnCount() || width <= 0) return;
  columns_[static_cast<std::size_t>(col)].width = width;
  update_h_scroll();
  if (header_) header_->Refresh();
  refresh_body();
}

int StripedListCtrl::GetColumnWidth(int col) const {
  if (col < 0 || col >= GetColumnCount()) return 0;
  return columns_[static_cast<std::size_t>(col)].width;
}

void StripedListCtrl::set_empty_hint(const wxString& hint) {
  if (empty_hint_ == hint) return;
  empty_hint_ = hint;
  refresh_body();
}

void StripedListCtrl::set_sort_column(int col, bool ascending) {
  if (col < 0 || col >= GetColumnCount()) {
    sort_col_ = -1;
  } else {
    sort_col_ = col;
    sort_asc_ = ascending;
  }
  if (header_) header_->Refresh();
  refresh_body();
}

void StripedListCtrl::SetItemState(long row, long state, long mask) {
  if (row < 0 || row >= GetItemCount()) return;
  if (mask & wxLIST_STATE_SELECTED) {
    if (state & wxLIST_STATE_SELECTED) {
      if (single_sel_) select_only(row, false);
      else rows_[static_cast<std::size_t>(row)].selected = true;
    } else {
      rows_[static_cast<std::size_t>(row)].selected = false;
    }
    anchor_ = row;
    refresh_body();
  }
}

void StripedListCtrl::focus_row(long row) {
  if (row < 0 || row >= GetItemCount()) return;
  if (!body_->IsRowVisible(static_cast<std::size_t>(row))) body_->ScrollToRow(static_cast<std::size_t>(row));
  body_->SetFocus();
}

long StripedListCtrl::GetNextItem(long start, int, int state) const {
  const long from = start < 0 ? 0 : start + 1;
  for (long i = from; i < GetItemCount(); ++i) {
    if ((state & wxLIST_STATE_SELECTED) && rows_[static_cast<std::size_t>(i)].selected) return i;
    if (!(state & wxLIST_STATE_SELECTED)) return i;
  }
  return wxNOT_FOUND;
}

void StripedListCtrl::emit_selected(long row) {
  wxListEvent e(wxEVT_LIST_ITEM_SELECTED, GetId());
  e.SetEventObject(this);
  e.SetIndex(row);
  ProcessWindowEvent(e);
}

void StripedListCtrl::emit_activated(long row) {
  wxListEvent e(wxEVT_LIST_ITEM_ACTIVATED, GetId());
  e.SetEventObject(this);
  e.SetIndex(row);
  ProcessWindowEvent(e);
}

void StripedListCtrl::emit_right_click(long row) {
  wxListEvent e(wxEVT_LIST_ITEM_RIGHT_CLICK, GetId());
  e.SetEventObject(this);
  e.SetIndex(row);
  ProcessWindowEvent(e);
}

void StripedListCtrl::emit_col_click(int col) {
  wxListEvent e(wxEVT_LIST_COL_CLICK, GetId());
  e.SetEventObject(this);
  e.SetColumn(col);
  ProcessWindowEvent(e);
}

void StripedListCtrl::emit_col_end_drag(int from, int to_before) {
  wxListEvent e(wxEVT_LIST_COL_END_DRAG, GetId());
  e.SetEventObject(this);
  e.SetColumn(from);
  e.SetInt(to_before);
  ProcessWindowEvent(e);
}

void StripedListCtrl::MoveColumn(int from, int to_before) {
  const int n = GetColumnCount();
  if (from < 0 || from >= n) return;
  to_before = std::clamp(to_before, 0, n);
  if (to_before == from || to_before == from + 1) return;
  Column col = std::move(columns_[static_cast<std::size_t>(from)]);
  columns_.erase(columns_.begin() + from);
  int insert = to_before > from ? to_before - 1 : to_before;
  columns_.insert(columns_.begin() + insert, std::move(col));
  if (sort_col_ == from) {
    sort_col_ = insert;
  } else if (sort_col_ >= 0) {
    int idx = sort_col_;
    if (from < idx) --idx;
    if (insert <= idx) ++idx;
    sort_col_ = idx;
  }
  for (auto& row : rows_) {
    ensure_cells(row);
    if (from < static_cast<int>(row.cells.size())) {
      wxString cell = std::move(row.cells[static_cast<std::size_t>(from)]);
      row.cells.erase(row.cells.begin() + from);
      if (insert > static_cast<int>(row.cells.size())) {
        row.cells.resize(static_cast<std::size_t>(insert));
      }
      row.cells.insert(row.cells.begin() + insert, std::move(cell));
    }
    if (from < static_cast<int>(row.badges.size())) {
      auto badges = std::move(row.badges[static_cast<std::size_t>(from)]);
      row.badges.erase(row.badges.begin() + from);
      if (insert > static_cast<int>(row.badges.size())) {
        row.badges.resize(static_cast<std::size_t>(insert));
      }
      row.badges.insert(row.badges.begin() + insert, std::move(badges));
    }
    ensure_cells(row);
  }
  update_h_scroll();
  refresh_body();
}

void StripedListCtrl::select_only(long row, bool notify) {
  const auto previous = notify && row < 0 ? GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED) : wxNOT_FOUND;
  for (auto& item : rows_) item.selected = false;
  if (row >= 0 && row < GetItemCount()) {
    rows_[static_cast<std::size_t>(row)].selected = true;
    anchor_ = row;
  } else {
    anchor_ = -1;
  }
  refresh_body();
  if (notify && row >= 0) emit_selected(row);
  if (previous != wxNOT_FOUND) {
    wxListEvent event(wxEVT_LIST_ITEM_DESELECTED, GetId());
    event.SetEventObject(this);
    event.SetIndex(previous);
    ProcessWindowEvent(event);
  }
}

void StripedListCtrl::toggle_select(long row) {
  if (row < 0 || row >= GetItemCount()) return;
  auto& item = rows_[static_cast<std::size_t>(row)];
  item.selected = !item.selected;
  anchor_ = row;
  refresh_body();
  if (item.selected) {
    emit_selected(row);
  } else {
    wxListEvent event(wxEVT_LIST_ITEM_DESELECTED, GetId());
    event.SetEventObject(this);
    event.SetIndex(row);
    ProcessWindowEvent(event);
  }
}

void StripedListCtrl::select_range(long from, long to) {
  if (from > to) std::swap(from, to);
  from = std::max(0L, from);
  to = std::min(static_cast<long>(rows_.size()) - 1, to);
  for (auto& item : rows_) item.selected = false;
  for (long i = from; i <= to; ++i) rows_[static_cast<std::size_t>(i)].selected = true;
  refresh_body();
  if (to >= from) emit_selected(to);
}

int StripedListCtrl::row_height() const {
  const wxFont font = GetFont().IsOk() ? GetFont() : Theme::ui();
  wxClientDC dc(const_cast<StripedListCtrl*>(this));
  dc.SetFont(font);
  return std::max(FromDIP(28), dc.GetCharHeight() + FromDIP(10));
}
int StripedListCtrl::header_height() const { return FromDIP(28); }
int StripedListCtrl::badge_size() const { return FromDIP(10); }
int StripedListCtrl::badge_gap() const { return FromDIP(4); }

int StripedListCtrl::display_width(int col) const {
  const auto& column = columns_[static_cast<std::size_t>(col)];
  if (!column.stretch || !body_) return column.width;
  return column.width + std::max(0, body_->GetClientSize().x - content_width());
}

int StripedListCtrl::content_width() const {
  int w = 0;
  for (const auto& col : columns_) w += col.width;
  return w;
}

void StripedListCtrl::set_h_offset(int offset) {
  const int client = body_ ? std::max(1, body_->GetClientSize().x) : 1;
  const int max_pos = std::max(0, content_width() - client);
  offset = std::clamp(offset, 0, max_pos);
  if (offset == h_offset_) {
    if (body_) body_->SetScrollPos(wxHORIZONTAL, h_offset_);
    return;
  }
  h_offset_ = offset;
  if (body_) body_->SetScrollPos(wxHORIZONTAL, h_offset_);
  refresh_body();
}

void StripedListCtrl::update_h_scroll() {
  if (!body_) return;
  const int client = std::max(1, body_->GetClientSize().x);
  const int content = std::max(client, content_width());
  const int max_pos = std::max(0, content_width() - client);
  if (h_offset_ > max_pos) h_offset_ = max_pos;
  body_->SetScrollbar(wxHORIZONTAL, h_offset_, client, content, true);
}

void StripedListCtrl::scroll_h_by(int delta) {
  set_h_offset(h_offset_ + delta);
}

void StripedListCtrl::refresh_body() {
  if (header_) header_->Refresh();
  if (body_) body_->Refresh();
}

}  // namespace fatty
