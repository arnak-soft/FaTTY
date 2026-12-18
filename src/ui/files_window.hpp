#pragma once

#include "core/store.hpp"
#include "net/sftp_session.hpp"
#include "ui/chrome.hpp"

#include <wx/gauge.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fatty {

class FileEditorDialog;

/// Панель SFTP для одного VPS (встраивается; у каждого VPS своя).
class FilesWindow : public wxPanel {
 public:
  FilesWindow(wxWindow* parent, const Server& server, std::string start_path, Config* config,
              std::function<bool()> persist);
  ~FilesWindow() override;
  bool is_busy() const { return busy_.load(); }
  const std::string& server_id() const { return server_.id; }

 private:
  void connect();
  void refresh();
  void render_files();
  void go_up();
  void enter_folder(const std::string& path);
  void show_bookmarks(wxWindow* anchor);
  void save_bookmarks(std::vector<std::string> paths);
  void rename_entry(const RemoteEntry& entry, const wxString& proposed);
  void download_selected();
  void open_selected_for_edit();
  void save_edited_file(FileEditorDialog& editor, const std::string& name, std::string bytes,
                        long long expected_mtime, long long expected_size);
  void upload();
  void upload_file(const std::filesystem::path& local, const std::string& name, bool replace);
  void update_progress(long long sent, long long total);
  void begin_transfer(const wxString& direction, const std::string& name);
  void show_error(const std::string& error, bool disconnected);
  void update_connection_controls();
  void show_list_context_menu(long row, const wxPoint& screen = wxDefaultPosition);
  void set_busy(bool busy);
  RemoteEntry* selected_file_entry();
  Server server_;
  Config* config_;
  std::function<bool()> persist_;
  std::string start_path_;
  std::string last_listed_path_;
  std::shared_ptr<SFTPSession> session_ = std::make_shared<SFTPSession>();
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  std::vector<RemoteEntry> entries_;
  wxTextCtrl* path_{};
  wxListCtrl* list_{};
  wxGauge* gauge_{};
  wxStaticText* status_{};
  wxStaticText* connection_{};
  RoundButton* reconnect_{};
  bool connected_ = false;
  int sort_column_ = 0;
  bool sort_ascending_ = true;
  wxString transfer_caption_;
  RoundButton* stop_btn_{};
  std::vector<wxWindow*> busy_disable_;
  std::atomic<bool> busy_{false};
};

}  // namespace fatty
