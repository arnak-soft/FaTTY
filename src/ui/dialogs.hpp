#pragma once

#include "core/config_io.hpp"
#include "core/presets.hpp"
#include "core/store.hpp"
#include "core/vault.hpp"
#include "ui/layout.hpp"
#include "ui/chrome.hpp"
#include "ui/striped_list.hpp"

#include <wx/datectrl.h>
#include <wx/dialog.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

class wxBoxSizer;
class wxScrolledWindow;

namespace fatty {

class ServerDialog : public PositionedDialog {
 public:
  ServerDialog(wxWindow* parent, const Server& server, const wxString& title, bool is_new,
               std::vector<std::string> provider_choices = {});
  Server result;
  bool accepted = false;

 private:
  void on_ok(wxCommandEvent&);
  void mark_error(wxTextCtrl* field, const wxString& message);
  void clear_errors();
  void refresh_colour_swatches();
  void open_colour_picker();
  void pick_provider_from_list();
  Server server_;
  bool is_new_;
  std::vector<std::string> provider_choices_;
  wxTextCtrl* name_{};
  wxTextCtrl* host_{};
  wxTextCtrl* port_{};
  wxTextCtrl* user_{};
  wxTextCtrl* password_{};
  wxTextCtrl* key_{};
  wxTextCtrl* provider_{};
  wxDatePickerCtrl* created_at_{};
  wxTextCtrl* notes_{};
  ThemedCheckBox* show_pw_{};
  ThemedCheckBox* clear_pw_{};
  ThemedChoice* shell_{};
  ThemedChoice* environment_{};
  ThemedCheckBox* health_{};
  wxPanel* colour_swatch_dark_{};
  wxPanel* colour_swatch_light_{};
  ThemedChoice* font_face_{};
  wxTextCtrl* font_pt_{};
  ThemedCheckBox* ignore_ssh_{};
  ThemedCheckBox* ignore_oom_{};
  ThemedCheckBox* ignore_failed_{};
  ThemedCheckBox* ignore_reboot_{};
  ThemedCheckBox* ignore_docker_{};
  ThemedCheckBox* ignore_time_{};
  ThemedCheckBox* ignore_net_{};
  wxStaticText* error_{};
  std::string stored_password_;
  std::string ui_colour_dark_;
  std::string ui_colour_light_;
};

/// Палитра из готовых пар (тёмная / светлая) + свой hex. Пустые строки — отмена.
bool pick_server_ui_colour(wxWindow* parent, std::string& dark, std::string& light);

class PresetDialog : public PositionedDialog {
 public:
  PresetDialog(wxWindow* parent, Config& config, const std::string& server_id,
               const std::string& initial_group_id);
  bool dirty() const { return dirty_; }
  int added_count() const { return added_count_; }
  int updated_count() const { return updated_count_; }
  int skipped_count() const { return skipped_count_; }

 private:
  enum class DupPolicy { Skip = 0, Update = 1, Copy = 2 };
  enum class Filter { All = 0, Deploy = 1, Server = 2 };

  void rebuild_groups();
  void rebuild_list();
  void refresh_preview();
  void set_status(const wxString& text, bool ok = false);
  void flush_server_params();
  void ensure_library();
  std::string selected_group_id() const;
  DupPolicy dup_policy() const;
  bool name_exists(const std::string& name) const;
  std::string unique_name(const std::string& base) const;
  std::string resolve_cwd(const ExpandedPreset& exp) const;
  bool confirm_destination(std::size_t count);
  bool apply_one(const PresetTemplate& tmpl, bool from_row);
  void apply_selected();
  void edit_template(bool is_new);
  void on_close(wxCommandEvent&);

  Config& config_;
  std::string server_id_;
  bool dirty_ = false;
  int added_count_ = 0;
  int updated_count_ = 0;
  int skipped_count_ = 0;
  Filter filter_ = Filter::All;
  std::string selected_id_;
  std::vector<std::string> group_ids_;
  std::vector<char> checked_;  // not vector<bool> — need swappable refs

  wxTextCtrl* app_dir_{};
  wxTextCtrl* branch_{};
  wxTextCtrl* pm2_{};
  ThemedChoice* group_{};
  ThemedChoice* dup_{};
  ThemedCheckBox* use_group_cwd_{};
  ThemedChoice* filter_choice_{};
  wxScrolledWindow* list_{};
  wxBoxSizer* list_sizer_{};
  wxTextCtrl* preview_{};
  wxStaticText* status_{};
  std::vector<ThemedCheckBox*> checks_;
};

class CommandDialog : public PositionedDialog {
 public:
  CommandDialog(wxWindow* parent, const Command& command, const Config& config, const wxString& title);
  Command result;
  bool accepted = false;

 private:
  void on_ok(wxCommandEvent&);
  void fill_groups();
  void sync_cd_ui();
  void apply_preset_choice();
  Command command_;
  std::vector<Server> servers_;
  std::vector<CommandGroup> groups_;
  std::vector<PresetTemplate> presets_;
  std::vector<std::string> group_ids_;
  wxTextCtrl* name_{};
  ThemedChoice* server_{};
  ThemedChoice* group_{};
  wxTextCtrl* working_dir_{};
  ThemedCheckBox* cd_before_{};
  wxTextCtrl* timeout_{};
  ThemedCheckBox* login_{};
  ThemedCheckBox* confirm_{};
  ThemedChoice* shell_{};
  ThemedChoice* environment_{};
  ThemedChoice* preset_{};
  wxTextCtrl* comment_{};
  wxTextCtrl* text_{};
};

/// Результат диалога мастер-пароля: сброс хранилища (нужно снова показать setup).
inline constexpr int kIdMasterPasswordReset = wxID_HIGHEST + 40;
/// Отказ от мастер-пароля (секреты через DPAPI).
inline constexpr int kIdMasterPasswordSkip = wxID_HIGHEST + 41;

enum class ForgotMasterAction { Cancel, KeepData, FullReset };

/// Выбор после «Забыл мастер-пароль»: оставить данные без паролей или полный сброс.
ForgotMasterAction ask_forgot_master_password(wxWindow* parent);

class MasterPasswordDialog : public PositionedDialog {
 public:
  MasterPasswordDialog(wxWindow* parent, Config& config, SessionVault& vault);
  bool ok = false;

 private:
  void on_submit(wxCommandEvent&);
  void on_forgot(wxCommandEvent&);
  void refresh_lockout();
  Config& config_;
  SessionVault& vault_;
  bool setup_;
  wxTextCtrl* pw_{};
  wxTextCtrl* pw2_{};
  wxStaticText* error_{};
  RoundButton* continue_btn_{};
};

class BundleDialog : public PositionedDialog {
 public:
  BundleDialog(wxWindow* parent, const Bundle& bundle, const Config& config, const wxString& title);
  Bundle result;
  bool accepted = false;

 private:
  void rebuild_lists();
  void add_selected();
  void remove_selected();
  void duplicate_selected();
  void move_selected(int delta);
  void on_ok(wxCommandEvent&);
  std::string group_label(const Command& cmd) const;
  Bundle bundle_;
  Config config_;
  std::vector<std::string> available_ids_;
  std::vector<std::string> selected_ids_;
  wxTextCtrl* name_{};
  wxTextCtrl* interval_{};
  StripedListCtrl* available_{};
  StripedListCtrl* selected_{};
};

class ChangeMasterDialog : public PositionedDialog {
 public:
  ChangeMasterDialog(wxWindow* parent, SessionVault& vault, bool allow_short);
  bool ok = false;

 private:
  void on_submit(wxCommandEvent&);
  SessionVault& vault_;
  bool allow_short_;
  wxTextCtrl* old_{};
  wxTextCtrl* neu_{};
  wxTextCtrl* neu2_{};
  wxStaticText* error_{};
};

/// Задать мастер-пароль впервые (из настроек, когда vault ещё нет).
class CreateMasterDialog : public PositionedDialog {
 public:
  CreateMasterDialog(wxWindow* parent, Config& config, SessionVault& vault, bool allow_short);
  bool ok = false;

 private:
  void on_submit(wxCommandEvent&);
  Config& config_;
  SessionVault& vault_;
  bool allow_short_;
  wxTextCtrl* neu_{};
  wxTextCtrl* neu2_{};
  wxStaticText* error_{};
};

/// Повторный ввод мастер-пароля (каждый раз). Не меняет состояние vault при ошибке.
bool confirm_master_password(wxWindow* parent, SessionVault& vault, Config& config,
                             const wxString& reason = L"");

/// Подтверждение учётной записи Windows (CredUI), когда мастер-пароля нет.
bool confirm_windows_password(wxWindow* parent, const wxString& reason = L"",
                              const wxString& title = L"Пароль VPS");

/// Перед экспортом: мастер-пароль, либо подтверждение Windows, если от vault отказались.
bool confirm_export_access(wxWindow* parent, SessionVault& vault, Config& config);

/// Показать сохранённый пароль VPS и скопировать в буфер.
void show_revealed_password(wxWindow* parent, const wxString& title, const std::string& password);

enum class ImportApply { Cancel, Merge, Replace };

struct ExportChoice {
  bool accepted = false;
  bool secrets = false;
  bool settings = true;
  /// Пустой после accept не бывает: диалог требует хотя бы один VPS (или отмену).
  std::vector<std::string> server_ids;
};

struct ImportChoice {
  bool accepted = false;
  ImportApply mode = ImportApply::Cancel;
  bool settings = true;
  /// Выбранные VPS из файла (name, host).
  std::vector<std::pair<std::string, std::string>> servers;
};

// Импорт: превью содержимого, галочки VPS/настроек; «Добавить» — Enter, «Заменить всё» — слева.
ImportChoice ask_import_options(wxWindow* parent, const wxString& filename,
                                const std::vector<ExportServerInfo>& servers, bool has_settings);
// Экспорт: сначала мастер-пароль, затем список VPS с галочками; пароли выключены, пока не отметили.
// preselect_server_id — если не пусто, отмечен только этот VPS (остальные сняты).
ExportChoice ask_export_options(wxWindow* parent, Config& config, SessionVault& vault,
                                const std::string& preselect_server_id = {});
// accept_default == false — Enter и Escape оставляют отказ. Кнопка согласия тогда без акцента.
bool ask_confirm(wxWindow* parent, const wxString& title, const wxString& message, const wxString& accept_label,
                 bool accept_default, BtnIcon accept_icon = BtnIcon::Check, const wxString& details = {});

// PuTTY / WinSCP не найдены: не «Да/Нет», а скачать или указать файл.
enum class MissingTool { Cancel, Download, Locate };
MissingTool ask_missing_tool(wxWindow* parent, const wxString& app_name);

class UpdateAvailableDialog : public wxDialog {
 public:
  UpdateAvailableDialog(wxWindow* parent, const std::string& current, const std::string& latest);
  bool dont_remind() const;

 private:
  ThemedCheckBox* skip_{};
};

class WhatsNewDialog : public wxDialog {
 public:
  WhatsNewDialog(wxWindow* parent, const std::string& version, const std::string& notes);
};

}  // namespace fatty
