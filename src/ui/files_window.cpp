#include "ui/files_window.hpp"

#include "core/remote_text.hpp"
#include "core/util.hpp"
#include "ui/chrome.hpp"
#include "ui/dialogs.hpp"
#include "ui/file_editor_dialog.hpp"
#include "ui/layout.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/dirdlg.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/choicdlg.h>
#include <wx/weakref.h>
#include <algorithm>
#include <wx/stattext.h>
#include <wx/textdlg.h>
#include <wx/textctrl.h>
#include <wx/wrapsizer.h>
#include <wx/imaglist.h>
#include <wx/artprov.h>
#include <wx/app.h>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace fatty {

FilesWindow::FilesWindow(wxWindow* parent, const Server& server, std::string start_path, Config* config,
                         std::function<bool()> persist)
    : wxPanel(parent),
      server_(server),
      config_(config),
      persist_(std::move(persist)),
      start_path_(std::move(start_path)) {
  SetName(L"card-page");
  path_ = new wxTextCtrl(this, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
  auto* up = make_button(this, L"Вверх", BtnIcon::ArrowUp);
  auto* bookmarks = make_button(this, L"Закладки", BtnIcon::None);
  auto* mkdir = make_button(this, L"Новая папка", BtnIcon::FolderPlus);
  auto* upload_btn = make_button(this, L"Загрузить", BtnIcon::Upload);
  auto* download_btn = make_button(this, L"Скачать", BtnIcon::Download);
  auto* del = make_button(this, L"Удалить", BtnIcon::Trash);
  auto* stop = make_button(this, L"Стоп", BtnIcon::Stop);
  stop_btn_ = stop;
  busy_disable_ = {up, bookmarks, mkdir, upload_btn, download_btn, del, path_};
  auto* list_card = new RoundedCard(this);
  list_ = new wxListCtrl(list_card, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL | wxBORDER_NONE);
  list_->AppendColumn(L"Имя", wxLIST_FORMAT_LEFT, FromDIP(280));
  list_->AppendColumn(L"Тип", wxLIST_FORMAT_LEFT, FromDIP(120));
  list_->AppendColumn(L"Размер", wxLIST_FORMAT_RIGHT, FromDIP(90));
  list_->AppendColumn(L"Изменён", wxLIST_FORMAT_LEFT, FromDIP(140));
  auto* list_sz = new wxBoxSizer(wxVERTICAL);
  list_sz->Add(list_, 1, wxEXPAND);
  list_card->SetSizer(list_sz);
  gauge_ = new wxGauge(this, wxID_ANY, 100);
  status_ = new wxStaticText(this, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
  status_->SetName(L"muted");
  auto* top = new wxBoxSizer(wxHORIZONTAL);
  top->Add(path_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  path_->SetMinSize(wxSize(-1, up->GetBestSize().GetHeight()));
  top->Add(up, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  top->Add(bookmarks, 0, wxALIGN_CENTER_VERTICAL);
  auto* connection_row = new wxBoxSizer(wxHORIZONTAL);
  connection_ = new wxStaticText(this, wxID_ANY, L"Подключение…", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
  reconnect_ = make_button(this, L"Подключиться снова", BtnIcon::Refresh);
  reconnect_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { connect(); });
  connection_row->Add(connection_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  connection_row->Add(reconnect_, 0, wxALIGN_CENTER_VERTICAL);
  auto* acts = new wxWrapSizer(wxHORIZONTAL);
  acts->Add(mkdir, 0, wxRIGHT | wxBOTTOM, 8);
  acts->Add(upload_btn, 0, wxRIGHT | wxBOTTOM, 8);
  acts->Add(download_btn, 0, wxRIGHT | wxBOTTOM, 8);
  acts->Add(del, 0, wxRIGHT | wxBOTTOM, 8);
  acts->Add(stop, 0, wxBOTTOM, 8);
  auto* root = new wxBoxSizer(wxVERTICAL);
  root->Add(connection_row, 0, wxEXPAND | wxALL, 8);
  root->Add(top, 0, wxEXPAND | wxALL, 8);
  root->Add(acts, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
  root->Add(list_card, 1, wxEXPAND | wxALL, 8);
  root->Add(gauge_, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
  root->Add(status_, 0, wxEXPAND | wxALL, 8);
  SetSizer(root);
  apply_dark(this);
  up->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { go_up(); });
  bookmarks->Bind(wxEVT_BUTTON, [this, bookmarks](wxCommandEvent&) { show_bookmarks(bookmarks); });
  path_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) {
    enter_folder(std::string(path_->GetValue().utf8_string()));
  });
  list_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& e) {
    if (busy_ || !connected_) return;
    long i = e.GetIndex();
    if (i == 0) {
      go_up();
      return;
    }
    auto& ent = entries_[static_cast<std::size_t>(i - 1)];
    if (ent.is_dir) {
      enter_folder(ent.path);
    } else {
      // Двойной клик / Enter — только скачать; правка только из ПКМ.
      download_selected();
    }
  });
  list_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) {
    if (busy_ || !connected_) return;
    show_list_context_menu(e.GetIndex());
  });
  list_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& e) {
    if (busy_ || !connected_ || e.GetColumn() < 0 || e.GetColumn() > 3) return;
    if (sort_column_ == e.GetColumn()) sort_ascending_ = !sort_ascending_;
    else {
      sort_column_ = e.GetColumn();
      sort_ascending_ = true;
    }
    render_files();
  });
  list_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
    const long row = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (row > 0 && !busy_ && connected_) {
      if (e.GetKeyCode() == WXK_F2) {
        const auto entry = entries_[static_cast<std::size_t>(row - 1)];
        rename_entry(entry, wxString::FromUTF8(entry.name));
        return;
      }
      if (e.GetKeyCode() == WXK_MENU || (e.GetKeyCode() == WXK_F10 && e.ShiftDown())) {
        wxRect rect;
        if (list_->GetItemRect(row, rect)) show_list_context_menu(row, list_->ClientToScreen(rect.GetBottomLeft()));
        else show_list_context_menu(row);
        return;
      }
    }
    e.Skip();
  });
  mkdir->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    wxTextEntryDialog dlg(this, L"Имя папки", L"Новая папка");
    if (dlg.ShowModal() != wxID_OK) return;
    try {
      session_->mkdir(std::string(dlg.GetValue().utf8_string()));
      refresh();
    } catch (const std::exception& exc) {
      show_error(exc.what(), session_->connection_lost());
    }
  });
  upload_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { upload(); });
  download_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { download_selected(); });
  del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (i <= 0) return;
    auto& ent = entries_[static_cast<std::size_t>(i - 1)];
    if (!ask_confirm(this, L"Файлы", L"Удалить «" + wxString::FromUTF8(ent.name) + L"»?", L"Удалить", false,
                     BtnIcon::Trash))
      return;
    try {
      session_->remove(ent);
      refresh();
    } catch (const std::exception& exc) {
      show_error(exc.what(), session_->connection_lost());
    }
  });
  stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { session_->cancel_transfer(); });
  update_connection_controls();
  CallAfter([this] { connect(); });
}

FilesWindow::~FilesWindow() {
  alive_->store(false);
  session_->cancel_transfer();
}

void FilesWindow::set_busy(bool busy) {
  busy_ = busy;
  update_connection_controls();
}

void FilesWindow::update_connection_controls() {
  const bool ready = connected_ && !busy_;
  for (auto* control : busy_disable_) control->Enable(ready);
  list_->Enable(ready);
  stop_btn_->Enable(connected_ && busy_);
  reconnect_->Show(!connected_ && !busy_);
  Layout();
}

void FilesWindow::show_error(const std::string& error, bool disconnected) {
  const auto text = wxString::FromUTF8(error);
  if (disconnected) {
    connected_ = false;
    connection_->SetLabel(L"Связь потеряна");
    update_connection_controls();
  }
  status_->SetLabel(text);
  status_->SetToolTip(text);
}

void FilesWindow::connect() {
  if (busy_) return;
  connected_ = false;
  set_busy(true);
  connection_->SetLabel(L"Подключение…");
  status_->SetLabel(L"");
  auto alive = alive_;
  auto previous = std::move(session_);
  session_ = std::make_shared<SFTPSession>();
  auto session = session_;
  auto server = server_;
  auto start = start_path_;
  std::thread([this, alive, previous = std::move(previous), session, server, start]() mutable {
    previous.reset();
    std::string error;
    std::vector<RemoteEntry> files;
    try {
      session->connect(server, start);
      files = session->listdir();
    } catch (const std::exception& exc) {
      error = exc.what();
    }
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, error, files = std::move(files)]() mutable {
      if (!alive->load()) return;
      connected_ = error.empty();
      set_busy(false);
      if (connected_) {
        connection_->SetLabel(L"Подключено");
        entries_ = std::move(files);
        render_files();
      } else {
        connection_->SetLabel(L"Не удалось подключиться");
        status_->SetLabel(wxString::FromUTF8(error));
        status_->SetToolTip(wxString::FromUTF8(error));
      }
    });
  }).detach();
}

void FilesWindow::refresh() {
  entries_ = session_->listdir();
  render_files();
}

void FilesWindow::render_files() {
  const bool same_directory = last_listed_path_ == session_->remote_cwd;
  const long selected = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  const auto selected_name = same_directory && selected > 0
      ? std::string(list_->GetItemText(selected).utf8_string()) : std::string{};
  start_path_ = session_->remote_cwd;
  last_listed_path_ = start_path_;
  path_->ChangeValue(wxString::FromUTF8(start_path_));
  std::sort(entries_.begin(), entries_.end(), [this](const RemoteEntry& a, const RemoteEntry& b) {
    if (a.is_dir != b.is_dir) return a.is_dir;
    int comparison = 0;
    if (sort_column_ == 1) comparison = a.kind_label().compare(b.kind_label());
    if (sort_column_ == 2 && !a.is_dir) comparison = (a.size > b.size) - (a.size < b.size);
    if (sort_column_ == 3) comparison = (a.mtime > b.mtime) - (a.mtime < b.mtime);
    if (comparison == 0) comparison = wxString::FromUTF8(a.name).CmpNoCase(wxString::FromUTF8(b.name));
    if (comparison == 0) comparison = a.name.compare(b.name);
    return sort_ascending_ ? comparison < 0 : comparison > 0;
  });
  list_->DeleteAllItems();
  list_->ShowSortIndicator(sort_column_, sort_ascending_);
  long row = list_->InsertItem(0, L"..");
  list_->SetItem(row, 1, L"папка");
  for (const auto& e : entries_) {
    row = list_->InsertItem(list_->GetItemCount(), wxString::FromUTF8(e.name));
    list_->SetItem(row, 1, wxString::FromUTF8(e.kind_label()));
    list_->SetItem(row, 2, wxString::FromUTF8(e.is_dir ? "—" : format_size(e.size)));
    list_->SetItem(row, 3, wxString::FromUTF8(format_mtime(e.mtime)));
    if (e.name == selected_name) {
      list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
      list_->EnsureVisible(row);
    }
  }
}

void FilesWindow::go_up() {
  if (busy_ || !connected_) return;
  try {
    session_->go_up();
    refresh();
  } catch (const std::exception& exc) {
    show_error(exc.what(), session_->connection_lost());
  }
}

void FilesWindow::enter_folder(const std::string& path) {
  if (busy_ || !connected_) return;
  try {
    session_->enter(path);
    refresh();
  } catch (const std::exception& exc) {
    show_error(exc.what(), session_->connection_lost());
  }
}

void FilesWindow::show_bookmarks(wxWindow* anchor) {
  const auto* server = config_->server_by_id(server_.id);
  if (!connected_ || busy_ || !server) return;
  const auto paths = server->sftp_bookmarks;
  const auto current = session_->remote_cwd;
  const bool saved = std::find(paths.begin(), paths.end(), current) != paths.end();
  wxMenu menu;
  menu.Append(1, saved ? L"Убрать текущую папку из закладок" : L"Добавить текущую папку");
  menu.Bind(wxEVT_MENU, [this, current, paths, saved](wxCommandEvent&) mutable {
    auto updated = paths;
    if (saved) std::erase(updated, current);
    else updated.push_back(current);
    save_bookmarks(std::move(updated));
  }, 1);
  if (!paths.empty()) {
    menu.Append(2, L"Удалить закладку…");
    menu.Bind(wxEVT_MENU, [this, paths](wxCommandEvent&) {
      wxArrayString choices;
      for (const auto& path : paths) choices.Add(wxString::FromUTF8(path));
      wxSingleChoiceDialog dialog(this, L"Выберите папку, чтобы убрать её из закладок.", L"Закладки", choices);
      if (dialog.ShowModal() != wxID_OK || dialog.GetSelection() == wxNOT_FOUND) return;
      auto updated = paths;
      updated.erase(updated.begin() + dialog.GetSelection());
      save_bookmarks(std::move(updated));
    }, 2);
    menu.AppendSeparator();
    int id = 100;
    for (const auto& path : paths) {
      auto label = wxString::FromUTF8(path);
      label.Replace(L"&", L"&&");
      label.Replace(L"\t", L" ");
      label.Replace(L"\n", L" ");
      menu.Append(id, label);
      menu.Bind(wxEVT_MENU, [this, path](wxCommandEvent&) { enter_folder(path); }, id++);
    }
  }
  show_themed_menu(this, &menu, anchor->ClientToScreen(wxPoint(0, anchor->GetClientSize().y)));
}

void FilesWindow::save_bookmarks(std::vector<std::string> paths) {
  auto* server = config_->server_by_id(server_.id);
  if (!server) return;
  std::swap(server->sftp_bookmarks, paths);
  if (persist_()) {
    status_->SetLabel(L"Закладки сохранены");
    status_->UnsetToolTip();
  } else {
    std::swap(server->sftp_bookmarks, paths);
    show_error("Не удалось сохранить закладки.", false);
  }
}

RemoteEntry* FilesWindow::selected_file_entry() {
  long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i <= 0) return nullptr;
  auto& ent = entries_[static_cast<std::size_t>(i - 1)];
  if (ent.is_dir) return nullptr;
  return &ent;
}

void FilesWindow::show_list_context_menu(long row, const wxPoint& screen) {
  if (!connected_ || busy_ || row < 0 || row >= list_->GetItemCount()) return;
  list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                      wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  if (row == 0) return;
  auto& ent = entries_[static_cast<std::size_t>(row - 1)];
  wxMenu menu;
  if (!ent.is_dir) {
    menu.Append(1, L"Открыть…");
    menu.Append(2, L"Скачать");
    menu.AppendSeparator();
  }
  menu.Append(5, L"Копировать полный путь");
  menu.Append(4, L"Переименовать…\tF2");
  menu.Append(3, L"Удалить");
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_selected_for_edit(); }, 1);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { download_selected(); }, 2);
  menu.Bind(wxEVT_MENU, [this, entry = ent](wxCommandEvent&) {
    rename_entry(entry, wxString::FromUTF8(entry.name));
  }, 4);
  menu.Bind(wxEVT_MENU, [this, path = ent.path](wxCommandEvent&) {
    if (!wxTheClipboard->Open()) {
      show_error("Не удалось открыть буфер обмена.", false);
      return;
    }
    const bool copied = wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(path)));
    wxTheClipboard->Close();
    if (copied) {
      status_->SetLabel(L"Путь скопирован");
      status_->UnsetToolTip();
    } else {
      show_error("Не удалось скопировать путь.", false);
    }
    list_->SetFocus();
  }, 5);
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    auto* file = selected_file_entry();
    RemoteEntry* ent_ptr = file;
    if (!ent_ptr) {
      long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
      if (i <= 0) return;
      ent_ptr = &entries_[static_cast<std::size_t>(i - 1)];
    }
    if (!ask_confirm(this, L"Файлы", L"Удалить «" + wxString::FromUTF8(ent_ptr->name) + L"»?", L"Удалить", false,
                     BtnIcon::Trash))
      return;
    try {
      session_->remove(*ent_ptr);
      refresh();
    } catch (const std::exception& exc) {
      show_error(exc.what(), session_->connection_lost());
    }
  }, 3);
  show_themed_menu(this, &menu, screen);
}

void FilesWindow::rename_entry(const RemoteEntry& entry, const wxString& proposed) {
  if (!connected_ || busy_) return;
  wxTextEntryDialog dialog(this, L"Новое имя в текущей папке", L"Переименовать", proposed);
  const int decision = dialog.ShowModal();
  list_->SetFocus();
  if (decision != wxID_OK) return;
  auto name = std::string(dialog.GetValue().utf8_string());
  if (name == entry.name) return;
  set_busy(true);
  stop_btn_->Disable();
  status_->SetLabel(L"Переименование…");
  const auto alive = alive_;
  const auto session = session_;
  std::thread([this, alive, session, entry, name = std::move(name)] {
    std::string error;
    bool conflict = false;
    bool renamed = false;
    std::vector<RemoteEntry> files;
    try {
      session->rename(entry, name);
      renamed = true;
      files = session->listdir();
    } catch (const RemoteFileExists& exc) {
      conflict = true;
      error = exc.what();
    } catch (const std::exception& exc) {
      error = exc.what();
    }
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, entry, name, error, conflict, renamed, files = std::move(files)]() mutable {
      if (!alive->load()) return;
      set_busy(false);
      if (IsShownOnScreen()) list_->SetFocus();
      if (!error.empty()) {
        show_error(renamed ? "Имя изменено. " + error : error, session_->connection_lost());
        if (conflict && ask_confirm(this, L"Имя уже занято", wxString::FromUTF8(error),
                                    L"Ввести другое имя", false)) {
          rename_entry(entry, wxString::FromUTF8(name));
        }
        return;
      }
      entries_ = std::move(files);
      render_files();
      const auto item = std::find_if(entries_.begin(), entries_.end(), [&](const auto& file) { return file.name == name; });
      if (item != entries_.end()) {
        const auto row = static_cast<long>(std::distance(entries_.begin(), item)) + 1;
        list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                            wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        list_->EnsureVisible(row);
      }
      status_->SetLabel(L"Переименовано в «" + wxString::FromUTF8(name) + L"»");
      status_->UnsetToolTip();
    });
  }).detach();
}

void FilesWindow::open_selected_for_edit() {
  if (busy_ || !connected_) return;
  auto* ent = selected_file_entry();
  if (!ent) return;
  if (ent->is_link) {
    wxMessageBox(L"Ссылки пока не редактируются — скачайте цель или откройте реальный файл.", L"Файлы",
                 wxOK | wxICON_INFORMATION, this);
    return;
  }
  if (ent->size > static_cast<long long>(kRemoteTextMaxBytes)) {
    wxMessageBox(wxString::FromUTF8("Файл больше " + std::to_string(kRemoteTextMaxBytes / 1024) +
                                    " КБ. Встроенный редактор его не открывает — используйте «Скачать»."),
                 L"Файлы", wxOK | wxICON_INFORMATION, this);
    return;
  }
  begin_transfer(L"Чтение с VPS", ent->name);
  auto alive = alive_;
  auto session = session_;
  const auto name = ent->name;
  const auto size = ent->size;
  const auto mtime = ent->mtime;
  std::thread([this, alive, session, name, size, mtime] {
    std::string err;
    SFTPSession::FileBytes bytes;
    try {
      bytes = session->read_file(name, size, [this, alive](long long sent, long long total) {
        wxTheApp->CallAfter([this, alive, sent, total] {
          if (!alive->load()) return;
          update_progress(sent, total);
        });
      });
    } catch (const std::exception& exc) {
      err = exc.what();
    }
    const bool lost = !err.empty() && session->connection_lost();
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, err, lost, bytes = std::move(bytes), name, mtime]() mutable {
      if (!alive->load()) return;
      set_busy(false);
      if (!err.empty()) {
        show_error(err, lost);
        return;
      }
      status_->SetLabel(L"Прочитан · " + wxString::FromUTF8(name));
      const auto decoded = decode_remote_text(bytes.data);
      if (!decoded.ok) {
        wxMessageBox(wxString::FromUTF8(decoded.error), L"Файлы", wxOK | wxICON_WARNING, this);
        return;
      }
      const auto expected = bytes.mtime > 0 ? bytes.mtime : mtime;
      FileEditorDialog dlg(this, L"Редактор — " + wxString::FromUTF8(name), decoded.view,
                           [this, name, expected, size = bytes.size](FileEditorDialog& editor, std::string payload,
                                                                     std::optional<RemoteTextComparison> version) {
        save_edited_file(editor, name, std::move(payload), version ? version->mtime : expected,
                         version ? version->size : size);
      });
      dlg.ShowModal();
    });
  }).detach();
}

void FilesWindow::save_edited_file(FileEditorDialog& editor, const std::string& name, std::string payload,
                                  long long expected_mtime, long long expected_size) {
  const bool reconnect = !connected_;
  std::shared_ptr<SFTPSession> previous;
  if (reconnect) {
    previous = std::move(session_);
    session_ = std::make_shared<SFTPSession>();
    connection_->SetLabel(L"Подключение…");
  }
  begin_transfer(L"Сохранение на VPS", name);
  auto alive = alive_;
  auto session = session_;
  auto dialog = std::make_shared<wxWeakRef<FileEditorDialog>>(&editor);
  std::thread([this, alive, session, dialog, name, payload = std::move(payload), expected_mtime, expected_size, reconnect,
               previous = std::move(previous), server = server_, start = start_path_]() mutable {
    previous.reset();
    bool established = !reconnect;
    std::string error;
    std::optional<RemoteTextComparison> conflict;
    try {
      if (reconnect) {
        session->connect(server, start);
        if (session->remote_cwd != start) throw SFTPError("Не удалось вернуться в исходный каталог файла");
        established = true;
      }
      session->write_file(name, payload, expected_mtime, [this, alive](long long sent, long long total) {
        wxTheApp->CallAfter([this, alive, sent, total] {
          if (alive->load()) update_progress(sent, total);
        });
      }, expected_size);
    } catch (const RemoteFileChanged& exc) {
      error = exc.what();
      try {
        const auto remote = session->read_file(name);
        const auto decoded = decode_remote_text(remote.data);
        if (!decoded.ok || remote.mtime <= 0) throw SFTPError("Не удалось получить читаемую версию с VPS.");
        conflict = RemoteTextComparison{decoded.view.display_utf8, remote.mtime, remote.size};
      } catch (const std::exception& compare_error) {
        error += "\nСравнение недоступно: " + std::string(compare_error.what());
      }
    } catch (const std::exception& exc) {
      error = exc.what();
    }
    established = established && (error.empty() || !session->connection_lost());
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, dialog, error, conflict, established] {
      if (!alive->load()) return;
      set_busy(false);
      connected_ = established;
      connection_->SetLabel(established ? L"Подключено" : L"Связь потеряна");
      update_connection_controls();
      if (!error.empty()) show_error(error, !established);
      else status_->SetLabel(L"Сохранено");
      if (error.empty()) {
        try {
          refresh();
        } catch (const std::exception& exc) {
          show_error(std::string("Сохранено. Список не обновлён: ") + exc.what(), session_->connection_lost());
        }
      }
      if (auto* editor = dialog->get()) editor->save_finished(error, conflict);
    });
  }).detach();
}

void FilesWindow::begin_transfer(const wxString& direction, const std::string& name) {
  session_->prepare_transfer();
  gauge_->SetValue(0);
  transfer_caption_ = direction + L" · " + wxString::FromUTF8(name);
  status_->SetLabel(transfer_caption_);
  status_->SetToolTip(transfer_caption_);
  set_busy(true);
}

void FilesWindow::update_progress(long long sent, long long total) {
  auto progress = transfer_caption_ + L" · " + wxString::FromUTF8(format_size(sent));
  if (total > 0) progress += L" из " + wxString::FromUTF8(format_size(total));
  status_->SetLabel(progress);
  status_->SetToolTip(progress);
  gauge_->SetValue(total > 0 ? static_cast<int>(100.0 * std::clamp(
      static_cast<double>(sent) / static_cast<double>(total), 0.0, 1.0)) : 0);
}

void FilesWindow::download_selected() {
  if (busy_ || !connected_) return;
  auto* ent_ptr = selected_file_entry();
  if (!ent_ptr) return;
  auto& ent = *ent_ptr;
  wxFileDialog dlg(this, L"Сохранить как", L"", wxString::FromUTF8(ent.name), L"All|*.*", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
  if (dlg.ShowModal() != wxID_OK) return;
  auto dest = std::filesystem::path(dlg.GetPath().ToStdWstring());
  begin_transfer(L"Скачивание с VPS", ent.name);
  auto alive = alive_;
  auto session = session_;
  std::thread([this, alive, session, name = ent.name, size = ent.size, dest] {
    std::string err;
    try {
      session->download(name, dest, size, [this, alive](long long sent, long long total) {
        wxTheApp->CallAfter([this, alive, sent, total] {
          if (!alive->load()) return;
          update_progress(sent, total);
        });
      });
    } catch (const std::exception& exc) {
      err = exc.what();
    }
    const bool lost = !err.empty() && session->connection_lost();
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, err, lost, name] {
      if (!alive->load()) return;
      set_busy(false);
      if (err.empty()) status_->SetLabel(L"Скачано · " + wxString::FromUTF8(name));
      else show_error(err, lost);
    });
  }).detach();
}

void FilesWindow::upload() {
  if (busy_ || !connected_) return;
  wxFileDialog dlg(this, L"Загрузить", L"", L"", L"All|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
  if (dlg.ShowModal() != wxID_OK) return;
  auto local = std::filesystem::path(dlg.GetPath().ToStdWstring());
  const auto remote = local.filename().u8string();
  upload_file(local, std::string(remote.begin(), remote.end()), false);
}

void FilesWindow::upload_file(const std::filesystem::path& local, const std::string& name, bool replace) {
  begin_transfer(L"Загрузка на VPS", name);
  auto alive = alive_;
  auto session = session_;
  std::thread([this, alive, session, local, name, replace] {
    std::string error;
    bool exists = false;
    try {
      session->upload(local, name, [this, alive](long long sent, long long total) {
        wxTheApp->CallAfter([this, alive, sent, total] {
          if (alive->load()) update_progress(sent, total);
        });
      }, replace);
    } catch (const RemoteFileExists&) {
      exists = true;
    } catch (const std::exception& exc) {
      error = exc.what();
    }
    const bool lost = !error.empty() && session->connection_lost();
    if (!alive->load()) return;
    wxTheApp->CallAfter([this, alive, local, name, error, exists, lost] {
      if (!alive->load()) return;
      set_busy(false);
      if (exists) {
        status_->SetLabel(L"Файл уже есть на сервере");
        const auto full_path = wxString::FromUTF8(posix_join(session_->remote_cwd, name));
        wxArrayString choices;
        choices.Add(L"Заменить");
        choices.Add(L"Сохранить под другим именем");
        wxSingleChoiceDialog choice(this, full_path + L"\n\nФайл уже существует. Выберите действие.",
                                    L"Загрузка файла", choices);
        choice.SetSelection(1);
        if (choice.ShowModal() != wxID_OK) return;
        if (choice.GetSelection() == 0) {
          upload_file(local, name, true);
          return;
        }
        wxTextEntryDialog rename(this, L"Новое имя файла", L"Сохранить под другим именем",
                                 wxString::FromUTF8(name));
        while (rename.ShowModal() == wxID_OK) {
          const auto alternative = std::string(rename.GetValue().utf8_string());
          if (!trim(alternative).empty() && alternative != "." && alternative != ".." &&
              alternative.find_first_of("/\\") == std::string::npos) {
            upload_file(local, alternative, false);
            return;
          }
          wxMessageBox(L"Введите имя файла без разделителей пути.", L"Загрузка файла", wxOK | wxICON_WARNING, this);
        }
        return;
      }
      if (!error.empty()) {
        show_error(error, lost);
        return;
      }
      status_->SetLabel(L"Загружено · " + wxString::FromUTF8(name));
      try {
        refresh();
      } catch (const std::exception& exc) {
        show_error(std::string("Загружено. Список не обновлён: ") + exc.what(), session_->connection_lost());
      }
    });
  }).detach();
}

}  // namespace fatty
