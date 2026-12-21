#pragma once

#include <wx/colour.h>
#include <wx/event.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/vscroll.h>
#include <vector>

namespace fatty {

struct ListCellBadge {
  wxColour colour;
  wxString tip;
};

// Список с полосами и цветом строк. Нативный wxListCtrl на Windows в тёмной
// теме игнорирует SetItemTextColour / фон — поэтому рисуем сами.
class StripedListCtrl : public wxPanel {
 public:
  StripedListCtrl(wxWindow* parent, wxWindowID id, long style);

  void restyle();
  void set_row_text(long row, const wxColour& text);

  long InsertItem(long index, const wxString& label);
  void SetItem(long row, int col, const wxString& text);
  void SetItemBadges(long row, int col, std::vector<ListCellBadge> badges);
  void SetItemPtrData(long row, wxUIntPtr data);
  wxUIntPtr GetItemData(long row) const;
  void DeleteAllItems();
  int GetItemCount() const { return static_cast<int>(rows_.size()); }

  void AppendColumn(const wxString& title, int format, int width, bool stretch = false);
  bool DeleteColumn(int col);
  int GetColumnCount() const { return static_cast<int>(columns_.size()); }
  void SetColumnWidth(int col, int width);
  int GetColumnWidth(int col) const;

  void set_sort_column(int col, bool ascending);
  int sort_column() const { return sort_col_; }
  bool sort_ascending() const { return sort_asc_; }
  void set_empty_hint(const wxString& hint);

  void SetItemState(long row, long state, long mask);
  void focus_row(long row);
  long GetNextItem(long start, int geometry, int state) const;

 private:
  class Body;
  friend class Body;

  struct Column {
    wxString title;
    int width = 80;
    bool stretch = false;
  };
  struct Row {
    std::vector<wxString> cells;
    std::vector<std::vector<ListCellBadge>> badges;
    wxColour text;
    wxUIntPtr data = 0;
    bool selected = false;
  };

  class Header : public wxPanel {
   public:
    explicit Header(StripedListCtrl* owner);
    wxSize DoGetBestSize() const override;

   private:
    void on_paint(wxPaintEvent&);
    void on_mouse(wxMouseEvent&);
    void on_capture_lost(wxMouseCaptureLostEvent&);
    int hit_split(int x) const;
    int hit_column(int x) const;
    int drop_before_at(int x) const;
    void reset_drag();

    StripedListCtrl* owner_;
    int drag_col_ = -1;
    int drag_start_x_ = 0;
    int drag_start_w_ = 0;
    int press_col_ = -1;
    int press_x_ = 0;
    bool moving_ = false;
    int drop_before_ = -1;
  };

  class Body : public wxVScrolledWindow {
   public:
    explicit Body(StripedListCtrl* owner);
    wxCoord OnGetRowHeight(size_t row) const override;

   private:
    void on_paint(wxPaintEvent&);
    void on_mouse(wxMouseEvent&);
    void on_motion(wxMouseEvent&);
    void on_leave(wxMouseEvent&);
    void on_dclick(wxMouseEvent&);
    void on_key(wxKeyEvent&);
    void on_size(wxSizeEvent&);
    void on_scroll(wxScrollWinEvent&);
    void on_wheel(wxMouseEvent&);
    int hit_row(int y) const;
    int hit_column(int x) const;
    int hit_badge(int row, int col, int x) const;
    void set_hover_tip(const wxString& tip);

    StripedListCtrl* owner_;
    wxString tip_;
  };

  void emit_selected(long row);
  void emit_activated(long row);
  void emit_right_click(long row);
  void emit_col_click(int col);
  void emit_col_end_drag(int from, int to_before);
  void MoveColumn(int from, int to_before);
  void select_only(long row, bool notify);
  void toggle_select(long row);
  void select_range(long from, long to);
  void ensure_cells(Row& row) const;
  int row_height() const;
  int header_height() const;
  void refresh_body();
  int badge_size() const;
  int badge_gap() const;
  int display_width(int col) const;
  int content_width() const;
  int h_offset() const { return h_offset_; }
  void set_h_offset(int offset);
  void update_h_scroll();
  void scroll_h_by(int delta);

  std::vector<Column> columns_;
  std::vector<Row> rows_;
  bool single_sel_ = true;
  long anchor_ = -1;
  int sort_col_ = -1;
  bool sort_asc_ = true;
  int h_offset_ = 0;
  wxString empty_hint_;
  Header* header_{};
  Body* body_{};
};

}  // namespace fatty
