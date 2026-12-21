#include "ui/backup_journal_window.hpp"

#include "core/journal.hpp"
#include "core/paths.hpp"
#include "core/util.hpp"
#include "net/sftp_session.hpp"
#include "ui/chrome.hpp"
#include "ui/dialogs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/app.h>
#include <wx/clipbrd.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <fstream>
#include <thread>

namespace fatty {

BackupJournalWindow::BackupJournalWindow(wxWindow* parent, std::shared_ptr<BackupJournal> journal,
                                         AppSettings* settings, std::function<void()> persist,
                                         std::function<bool()> confirm_export)
    : wxFrame(parent, wxID_ANY, L"Журнал резервных копий", wxDefaultPosition, wxDefaultSize),
      journal_(std::move(journal)),
      confirm_export_(std::move(confirm_export)) {
  set_icon(this);
  const bool had_geometry = settings && settings->dialog_geometry.count("backup_journal");
  SetSize(FromDIP(wxSize(960, 580)));
  setup_frame_geometry(this, settings, "backup_journal", true, std::move(persist));
  if (!had_geometry) CentreOnParent();

  auto* panel = new wxPanel(this);
  filter_ = new wxTextCtrl(panel, wxID_ANY);
  auto* copy = make_button(panel, L"Копировать", BtnIcon::Copy);
  auto* save = make_button(panel, L"Сохранить…", BtnIcon::Save);
  auto* del = make_button(panel, L"Удалить", BtnIcon::Trash);
  auto* clear = make_button(panel, L"Очистить", BtnIcon::Clear);

  auto* list_card = new RoundedCard(panel);
  list_ = new wxListCtrl(list_card, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                         wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  list_->AppendColumn(L"Время", wxLIST_FORMAT_LEFT, FromDIP(150));
  list_->AppendColumn(L"Задание", wxLIST_FORMAT_LEFT, FromDIP(200));
  list_->AppendColumn(L"VPS", wxLIST_FORMAT_LEFT, FromDIP(120));
  list_->AppendColumn(L"Результат", wxLIST_FORMAT_LEFT, FromDIP(120));
  list_->AppendColumn(L"Длит.", wxLIST_FORMAT_LEFT, FromDIP(65));
  list_->AppendColumn(L"Архив", wxLIST_FORMAT_LEFT, FromDIP(165));
  list_->AppendColumn(L"Размер", wxLIST_FORMAT_RIGHT, FromDIP(80));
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
  filter_->SetMinSize(wxSize(-1, copy->GetBestSize().GetHeight()));
  top->Add(copy, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(save, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(del, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(clear, 0, wxALIGN_CENTER_VERTICAL);

  archive_action_ = make_button(panel, L"Путь к архиву", BtnIcon::Folder);
  archive_action_->Disable();
  archive_action_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    const auto* entry = selected();
    if (!entry || entry->archive_path.empty()) return;
    if (entry->archive_local) {
      const auto folder = std::filesystem::path(wxString::FromUTF8(entry->archive_path).ToStdWstring()).parent_path();
      std::error_code ec;
      if (!folder.is_absolute() || !std::filesystem::is_directory(folder, ec)) {
        wxMessageBox(L"Папка архива недоступна.", L"Резервные копии", wxOK | wxICON_INFORMATION, this);
      } else {
        open_path(folder);
      }
    } else if (wxTheClipboard->Open()) {
      wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(entry->archive_path)));
      wxTheClipboard->Close();
    }
  });
  auto* split = new wxBoxSizer(wxVERTICAL);
  split->Add(list_card, 1, wxEXPAND);
  split->Add(detail_card, 1, wxEXPAND | wxTOP, 8);
  verify_archive_ = make_button(panel, L"Проверить архив", BtnIcon::Check);
  verify_archive_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { verify_local_archive(); });
  auto* actions = new wxBoxSizer(wxHORIZONTAL);
  actions->Add(verify_archive_, 0, wxRIGHT, 8);
  actions->Add(archive_action_);
  split->Add(actions, 0, wxALIGN_RIGHT | wxTOP, 8);
  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(top, 0, wxEXPAND | wxALL, 8);
  root->Add(split, 1, wxEXPAND | wxALL, 8);
  panel->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(panel, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);

  reload();
  filter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { reload(); });
  list_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { update_details(); });
  list_->Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent&) { update_details(); });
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
    if (!confirm_export_ || !confirm_export_()) return;
    wxFileDialog dlg(this, L"Сохранить журнал резервов", L"", L"backup_journal.txt", L"Text|*.txt",
                     wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    std::ofstream out(std::filesystem::path(dlg.GetPath().utf8_string()), std::ios::binary);
    out << journal_->export_text(&entries_);
  });
  del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { delete_selected(); });
  clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!ask_confirm(this, L"Журнал резервов", L"Очистить весь журнал резервных копий?", L"Очистить", false,
                     BtnIcon::Trash))
      return;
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
  list_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
    if (e.GetKeyCode() == WXK_DELETE) {
      delete_selected();
      return;
    }
    e.Skip();
  });

  if (journal_) {
    listener_id_ = journal_->add_listener([this, alive = alive_] {
      wxTheApp->CallAfter([this, alive] {
        if (!alive->load()) return;
        reload();
      });
    });
  }
}

BackupJournalWindow::~BackupJournalWindow() {
  *alive_ = false;
  if (journal_ && listener_id_) journal_->remove_listener(listener_id_);
}

const BackupJournalEntry* BackupJournalWindow::selected() const {
  const auto row = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  return row >= 0 && static_cast<std::size_t>(row) < entries_.size() ? &entries_[static_cast<std::size_t>(row)] : nullptr;
}

void BackupJournalWindow::update_details() {
  const auto* entry = selected();
  detail_->ChangeValue(entry ? wxString::FromUTF8(entry->as_text()) : wxString{});
  archive_action_->SetLabel(!entry || entry->archive_path.empty() ? L"Путь к архиву" :
                            entry->archive_local ? L"Открыть папку" : L"Скопировать путь");
  archive_action_->Enable(entry && !entry->archive_path.empty());
  verify_archive_->Enable(entry && entry->archive_local && !entry->archive_path.empty());
  Layout();
}

void BackupJournalWindow::verify_local_archive() {
  const auto* entry = selected();
  if (!entry || !entry->archive_local || entry->archive_path.empty()) return;
  const auto path = std::filesystem::path(wxString::FromUTF8(entry->archive_path).ToStdWstring());
  const auto id = entry->id;
  const auto expected = entry->archive_bytes;
  auto alive = alive_;
  verify_archive_->Disable();
  detail_->AppendText(L"\n\nПроверяю наличие и размер архива…");
  std::thread([this, alive, path, id, expected] {
    std::error_code ec;
    const bool present = std::filesystem::is_regular_file(path, ec);
    const auto bytes = present ? std::filesystem::file_size(path, ec) : 0;
    wxString message;
    if (ec && ec != std::errc::no_such_file_or_directory) {
      message = L"Не удалось проверить архив: " + wxString::FromUTF8(ec.message());
    } else if (!present) {
      message = L"Архив не найден.";
    } else if (bytes != static_cast<std::uintmax_t>(expected)) {
      message = wxString::Format(L"Размер отличается: %llu байт на диске, %lld байт в журнале.",
                                 static_cast<unsigned long long>(bytes), static_cast<long long>(expected));
    } else {
      message = wxString::Format(L"Архив найден. Размер совпадает: %llu байт.",
                                 static_cast<unsigned long long>(bytes));
    }
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, id, message] {
      if (!alive->load()) return;
      const auto* entry = selected();
      if (!entry || entry->id != id) return;
      update_details();
      detail_->AppendText(L"\n\n" + message);
    });
  }).detach();
}

void BackupJournalWindow::delete_selected() {
  long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || i >= static_cast<long>(entries_.size())) return;
  const auto id = entries_[static_cast<std::size_t>(i)].id;
  if (!ask_confirm(this, L"Удалить", L"Удалить выбранную запись журнала?", L"Удалить", false, BtnIcon::Trash))
    return;
  journal_->remove(id);
  detail_->Clear();
  reload();
}

void BackupJournalWindow::reload() {
  if (!journal_ || !list_) return;
  const auto filter = to_lower(trim(std::string(filter_->GetValue().utf8_string())));
  const auto* previous = selected();
  const auto keep = previous ? previous->id : std::string{};
  entries_.clear();
  for (auto& e : journal_->load()) {
    if (!filter.empty()) {
      const auto hay = to_lower(e.job_name + " " + e.server_name + " " + e.status_display() + " " +
                                e.kind_label + " " + e.dest_label + " " + e.error + " " + e.archive_name + " " + e.archive_path);
      if (hay.find(filter) == std::string::npos) continue;
    }
    entries_.push_back(std::move(e));
  }
  list_->DeleteAllItems();
  long selected_row = entries_.empty() ? -1 : 0;
  for (long row = 0; row < static_cast<long>(entries_.size()); ++row) {
    const auto& e = entries_[static_cast<std::size_t>(row)];
    list_->InsertItem(row, wxString::FromUTF8(e.started_display()));
    list_->SetItem(row, 1, wxString::FromUTF8(e.job_name.empty() ? "—" : e.job_name));
    list_->SetItem(row, 2, wxString::FromUTF8(e.server_name.empty() ? "—" : e.server_name));
    list_->SetItem(row, 3, wxString::FromUTF8(e.status_display()));
    list_->SetItem(row, 5, wxString::FromUTF8(e.archive_name));
    if (!e.archive_name.empty()) list_->SetItem(row, 6, wxString::FromUTF8(format_size(e.archive_bytes)));
    if (e.id == keep) selected_row = row;
    list_->SetItem(row, 4, wxString::FromUTF8(format_duration(e.duration_sec)));
  }
  if (selected_row >= 0) {
    list_->SetItemState(selected_row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
  update_details();
}

}  // namespace fatty
