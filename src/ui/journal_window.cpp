#include "ui/journal_window.hpp"

#include "core/util.hpp"
#include "ui/dialogs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/app.h>
#include <wx/clipbrd.h>
#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <algorithm>
#include <fstream>

namespace fatty {

namespace {
std::string server_key(const JournalEntry& entry) {
  return entry.server_id.empty() ? entry.target() : entry.server_id;
}
}  // namespace

JournalWindow::JournalWindow(wxWindow* parent, std::shared_ptr<Journal> journal,
                             std::function<void(const JournalEntry&)> on_rerun, AppSettings* settings,
                             std::function<void()> persist)
    : wxFrame(parent, wxID_ANY, L"Журнал команд", wxDefaultPosition, wxDefaultSize),
      journal_(std::move(journal)),
      on_rerun_(std::move(on_rerun)) {
  set_icon(this);
  const bool had_geometry = settings && settings->dialog_geometry.count("journal");
  SetSize(FromDIP(wxSize(960, 580)));
  setup_frame_geometry(this, settings, "journal", true, std::move(persist));
  if (!had_geometry) CentreOnParent();
  auto* panel = new wxPanel(this);
  filter_ = new wxTextCtrl(panel, wxID_ANY);
  filter_->SetHint(L"Команда, сервер или текст вывода");
  servers_filter_ = new wxChoice(panel, wxID_ANY);
  const wxArrayString results{L"Все результаты", L"Только ошибки", L"Успешные", L"Прерванные"};
  results_filter_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, results);
  results_filter_->SetSelection(0);
  auto* rerun = make_button(panel, L"Повтор", BtnIcon::Repeat);
  auto* copy = make_button(panel, L"Копировать", BtnIcon::Copy);
  auto* save = make_button(panel, L"Сохранить…", BtnIcon::Save);
  auto* del = make_button(panel, L"Удалить", BtnIcon::Trash);
  auto* clear = make_button(panel, L"Очистить", BtnIcon::Clear);
  auto* list_card = new RoundedCard(panel);
  list_ = new wxListCtrl(list_card, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  list_->AppendColumn(L"Время", wxLIST_FORMAT_LEFT, FromDIP(150));
  list_->AppendColumn(L"VPS", wxLIST_FORMAT_LEFT, FromDIP(140));
  list_->AppendColumn(L"Команда", wxLIST_FORMAT_LEFT, FromDIP(280));
  list_->AppendColumn(L"Результат", wxLIST_FORMAT_LEFT, FromDIP(120));
  list_->AppendColumn(L"Длит.", wxLIST_FORMAT_LEFT, FromDIP(90));
  auto* list_sz = new wxBoxSizer(wxVERTICAL);
  list_sz->Add(list_, 1, wxEXPAND);
  list_card->SetSizer(list_sz);
  auto* detail_card = new RoundedCard(panel);
  detail_ = new wxTextCtrl(detail_card, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                           wxTE_MULTILINE | wxTE_READONLY | wxBORDER_NONE);
  style_text(detail_, true);
  auto* detail_sz = new wxBoxSizer(wxVERTICAL);
  detail_sz->Add(detail_, 1, wxEXPAND);
  detail_card->SetSizer(detail_sz);
  bind_copy_on_select(detail_);
  auto* top = new wxBoxSizer(wxHORIZONTAL);
  top->Add(new wxStaticText(panel, wxID_ANY, L"Фильтр"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(filter_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  filter_->SetMinSize(wxSize(-1, rerun->GetBestSize().GetHeight()));
  top->Add(rerun, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(copy, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(save, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(del, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(clear, 0, wxALIGN_CENTER_VERTICAL);
  auto* split = new wxBoxSizer(wxVERTICAL);
  split->Add(list_card, 1, wxEXPAND);
  split->Add(detail_card, 1, wxEXPAND | wxTOP, 8);
  auto* root = new wxBoxSizer(wxVERTICAL);
  auto* facets = new wxBoxSizer(wxHORIZONTAL);
  facets->Add(servers_filter_, 1, wxRIGHT | wxALIGN_CENTER_VERTICAL, 8);
  facets->Add(results_filter_, 0, wxALIGN_CENTER_VERTICAL);
  root->Add(facets, 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, 8);
  root->Add(top, 0, wxEXPAND | wxALL, 8);
  root->Add(split, 1, wxEXPAND | wxALL, 8);
  panel->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(panel, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  reload();
  filter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { reload_preserving_selection(); });
  servers_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { reload_preserving_selection(); });
  results_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { reload_preserving_selection(); });
  list_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& e) {
    long i = e.GetIndex();
    if (i >= 0 && i < static_cast<long>(entries_.size())) {
      detail_->SetValue(wxString::FromUTF8(entries_[static_cast<std::size_t>(i)].as_text()));
    }
  });
  rerun->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (i >= 0 && on_rerun_) {
      const auto entry = entries_[static_cast<std::size_t>(i)];
      on_rerun_(entry);
    }
  });
  copy->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (i < 0) return;
    auto text = entries_[static_cast<std::size_t>(i)].as_text();
    if (wxTheClipboard->Open()) {
      wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(text)));
      wxTheClipboard->Close();
    }
  });
  save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    wxFileDialog dlg(this, L"Сохранить журнал", L"", L"journal.txt", L"Text|*.txt", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    std::ofstream out(std::filesystem::path(dlg.GetPath().utf8_string()), std::ios::binary);
    out << journal_->export_text(&entries_);
  });
  del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { delete_selected(); });
  clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!ask_confirm(this, L"Журнал", L"Очистить журнал?", L"Очистить", false, BtnIcon::Trash)) return;
    journal_->clear();
    detail_->Clear();
    reload();
  });
  list_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) {
    list_->SetItemState(e.GetIndex(), wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    wxMenu menu;
    menu.Append(1, L"Удалить запись");
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { delete_selected(); }, 1);
    show_themed_menu(this, &menu);
  });
  Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
    if (e.GetKeyCode() == WXK_DELETE) {
      auto* focus = wxWindow::FindFocus();
      if (focus == filter_) {
        e.Skip();
        return;
      }
      long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
      if (i >= 0) {
        delete_selected();
        return;
      }
    }
    e.Skip();
  });
  // Обновляемся сами, когда во время открытого окна завершилась команда.
  // Слушателя зовёт в том числе поток команды, поэтому — через wxTheApp и токен.
  listener_id_ = journal_->add_listener([this, alive = alive_] {
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive] {
      if (!alive->load()) return;
      reload_preserving_selection();
    });
  });
  Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
    alive_->store(false);
    journal_->remove_listener(listener_id_);
    e.Skip();
  });
  bind_escape_close(this);
}

JournalWindow::~JournalWindow() {
  // Родитель может уничтожить окно без wxEVT_CLOSE_WINDOW — снимаем подписку и здесь.
  alive_->store(false);
  journal_->remove_listener(listener_id_);
}

void JournalWindow::reload_preserving_selection() {
  long sel = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  std::string keep_id;
  if (sel >= 0 && sel < static_cast<long>(entries_.size())) keep_id = entries_[static_cast<std::size_t>(sel)].id;
  reload();
  if (!keep_id.empty()) select_entry(keep_id);
}

bool JournalWindow::select_entry(const std::string& id) {
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].id != id) continue;
    const auto row = static_cast<long>(i);
    list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    list_->EnsureVisible(row);
    detail_->ChangeValue(wxString::FromUTF8(entries_[i].as_text()));
    return true;
  }
  return false;
}

void JournalWindow::focus_entry(const std::string& id) {
  if (id.empty() || select_entry(id)) return;
  servers_filter_->SetSelection(0);
  results_filter_->SetSelection(0);
  filter_->ChangeValue(L"");
  reload();
  if (!select_entry(id)) detail_->ChangeValue(L"Запись больше недоступна в журнале.");
}

void JournalWindow::delete_selected() {
  long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || i >= static_cast<long>(entries_.size())) return;
  const auto e = entries_[static_cast<std::size_t>(i)];
  auto preview = e.command_preview(48);
  auto msg = preview.empty() ? wxString(L"Удалить эту запись из журнала?")
                             : wxString::FromUTF8("Удалить запись «" + preview + "»?");
  if (!ask_confirm(this, L"Журнал", msg, L"Удалить", false, BtnIcon::Trash)) return;
  journal_->remove(e.id);
  detail_->Clear();
  reload();
  if (list_->GetItemCount() == 0) return;
  long next = std::min(i, static_cast<long>(list_->GetItemCount()) - 1);
  list_->SetItemState(next, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                      wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  if (next >= 0 && next < static_cast<long>(entries_.size())) {
    detail_->SetValue(wxString::FromUTF8(entries_[static_cast<std::size_t>(next)].as_text()));
  }
}

void JournalWindow::reload() {
  auto all = journal_->load();
  const auto query = filter_->GetValue().Strip(wxString::both).Lower();
  const auto previous = servers_filter_->GetSelection();
  const auto server = previous > 0 && static_cast<std::size_t>(previous) <= server_keys_.size()
      ? server_keys_[static_cast<std::size_t>(previous - 1)] : std::string{};
  servers_filter_->Clear();
  servers_filter_->Append(L"Все VPS");
  server_keys_.clear();
  int index = 0;
  for (const auto& entry : all) {
    const auto key = server_key(entry);
    if (key.empty() || std::find(server_keys_.begin(), server_keys_.end(), key) != server_keys_.end()) continue;
    const auto label = entry.server_name.empty() ? entry.target() : entry.server_name;
    auto caption = wxString::FromUTF8(label);
    if (!entry.host.empty() && entry.host != label) caption += L" · " + wxString::FromUTF8(entry.host);
    servers_filter_->Append(caption);
    server_keys_.push_back(key);
    if (key == server) index = static_cast<int>(server_keys_.size());
  }
  servers_filter_->SetSelection(index);
  const int result = results_filter_->GetSelection();
  entries_.clear();
  for (auto& entry : all) {
    if (index > 0 && server_key(entry) != server) continue;
    if (result == 1 && entry.status != "error" && entry.status != "failed" &&
        entry.status != "connection_error" && entry.status != "timeout") continue;
    if (result == 2 && entry.status != "ok") continue;
    if (result == 3 && entry.status != "cancelled") continue;
    if (!query.empty()) {
      const auto hay = wxString::FromUTF8(entry.server_name + " " + entry.target() + " " + entry.command +
                                          " " + entry.title + " " + entry.error + " " + entry.output).Lower();
      if (!hay.Contains(query)) continue;
    }
    entries_.push_back(std::move(entry));
  }
  detail_->Clear();
  list_->DeleteAllItems();
  for (const auto& e : entries_) {
    long row = list_->InsertItem(list_->GetItemCount(), wxString::FromUTF8(e.started_display()));
    list_->SetItem(row, 1, wxString::FromUTF8(e.server_name));
    list_->SetItem(row, 2, wxString::FromUTF8(e.command_preview(80)));
    list_->SetItem(row, 3, wxString::FromUTF8(e.status_display()));
    list_->SetItem(row, 4, wxString::FromUTF8(e.duration_display()));
    wxColour c = Theme::run_status(e.status);
    list_->SetItemTextColour(row, c);
  }
}

}  // namespace fatty
