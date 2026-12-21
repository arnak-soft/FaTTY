#include "ui/backup_window.hpp"

#include "core/health.hpp"
#include "core/journal.hpp"
#include "core/util.hpp"
#include "core/vps_backup.hpp"
#include "core/vps_backup_engine.hpp"
#include "ui/backup_journal_window.hpp"
#include "ui/dialogs.hpp"
#include "ui/theme.hpp"

#include <wx/app.h>
#include <wx/dirdlg.h>
#include <wx/msgdlg.h>
#include <wx/radiobut.h>
#include <wx/sizer.h>

#include <algorithm>
#include <sstream>
#include <thread>

namespace fatty {
namespace {

wxString source_target(const Config& config, const BackupJob& job) {
  const auto* server = config.server_by_id(job.source_server_id);
  if (!server) return L"Исходный VPS не найден";
  const auto name = server->name.empty() ? server->host : server->name;
  return wxString::FromUTF8(name + " · " + server_environment_label(server->environment));
}


wxStaticText* muted_label(wxWindow* parent, const wxString& text, int wrap_dip = 520) {
  auto* t = new wxStaticText(parent, wxID_ANY, text);
  t->SetName(L"muted");
  t->SetForegroundColour(Theme::muted());
  t->Wrap(parent->FromDIP(wrap_dip));
  return t;
}

class BackupJobDialog : public PositionedDialog {
 public:
  BackupJobDialog(wxWindow* parent, BackupJob job, Config& config, AppSettings* settings,
                  std::function<void()> persist)
      : PositionedDialog(parent, L"Задание резервного копирования", wxSize(780, 700)),
        job_(std::move(job)),
        config_(config) {
    SetName(L"dialog");
    auto* root = new wxBoxSizer(wxVERTICAL);
    auto* nb = new RoundedNotebook(this);

    // --- Источник ---
    auto* src = new wxScrolledWindow(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL);
    src->SetName(L"card-page");
    src->SetScrollRate(0, 16);
    auto* ssz = new wxBoxSizer(wxVERTICAL);
    ssz->Add(muted_label(src, L"Что копировать. Для папок указывайте абсолютные пути на VPS, например /var/www."),
             0, wxALL, 8);
    auto* nrow = new wxBoxSizer(wxHORIZONTAL);
    nrow->Add(new wxStaticText(src, wxID_ANY, L"Название"), 0, wxALIGN_CENTER_VERTICAL);
    name_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(job_.name));
    nrow->Add(name_, 1, wxLEFT, 8);
    ssz->Add(nrow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* vrow = new wxBoxSizer(wxHORIZONTAL);
    vrow->Add(new wxStaticText(src, wxID_ANY, L"VPS"), 0, wxALIGN_CENTER_VERTICAL);
    {
      wxArrayString names;
      int sel = 0;
      for (const auto& s : config_.servers) {
        if (s.archived && s.id != job_.source_server_id) continue;
        server_ids_.push_back(s.id);
        names.Add(wxString::FromUTF8(s.name.empty() ? s.host : s.name));
        if (s.id == job_.source_server_id) sel = static_cast<int>(server_ids_.size() - 1);
      }
      server_ = new ThemedChoice(src, wxID_ANY, wxDefaultPosition, wxDefaultSize, names);
      if (!names.empty()) server_->SetSelection(sel);
    }
    vrow->Add(server_, 1, wxLEFT, 8);
    ssz->Add(vrow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    {
      wxArrayString kinds;
      kinds.Add(L"Папки (всё содержимое)");
      kinds.Add(L"База данных на хосте");
      kinds.Add(L"База данных в Docker");
      kind_ = new ThemedChoice(src, wxID_ANY, wxDefaultPosition, wxDefaultSize, kinds);
      kind_->SetSelection(static_cast<int>(job_.kind));
    }
    ssz->Add(new wxStaticText(src, wxID_ANY, L"Тип"), 0, wxLEFT | wxRIGHT, 8);
    ssz->Add(kind_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    paths_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(join_lines(job_.paths)), wxDefaultPosition,
                            FromDIP(wxSize(-1, 90)), wxTE_MULTILINE);
    ssz->Add(new wxStaticText(src, wxID_ANY, L"Папки (по одной на строку)"), 0, wxLEFT | wxRIGHT, 8);
    ssz->Add(paths_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    ssz->Add(muted_label(src, L"Пример: /var/www и /etc/nginx. Не указывайте / — это опасно и запрещено."), 0,
             wxLEFT | wxRIGHT | wxBOTTOM, 8);

    excludes_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(join_lines(job_.exclude_globs)),
                               wxDefaultPosition, FromDIP(wxSize(-1, 60)), wxTE_MULTILINE);
    ssz->Add(new wxStaticText(src, wxID_ANY, L"Исключения (glob, по одному)"), 0, wxLEFT | wxRIGHT, 8);
    ssz->Add(excludes_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    {
      wxArrayString engines;
      engines.Add(L"PostgreSQL");
      engines.Add(L"MySQL");
      engines.Add(L"MariaDB");
      db_engine_ = new ThemedChoice(src, wxID_ANY, wxDefaultPosition, wxDefaultSize, engines);
      db_engine_->SetSelection(static_cast<int>(job_.db_engine));
    }
    ssz->Add(new wxStaticText(src, wxID_ANY, L"СУБД"), 0, wxLEFT | wxRIGHT, 8);
    ssz->Add(db_engine_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    db_name_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(job_.db_name));
    db_user_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(job_.db_user));
    db_password_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(job_.db_password), wxDefaultPosition,
                                  wxDefaultSize, wxTE_PASSWORD);
    db_port_ = new wxTextCtrl(src, wxID_ANY, job_.db_port ? std::to_wstring(job_.db_port) : L"");
    docker_ = new wxTextCtrl(src, wxID_ANY, wxString::FromUTF8(job_.docker_container));
    auto add_labeled = [&](const wchar_t* label, wxWindow* w) {
      ssz->Add(new wxStaticText(src, wxID_ANY, label), 0, wxLEFT | wxRIGHT, 8);
      ssz->Add(w, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    };
    add_labeled(L"База (пусто = все)", db_name_);
    add_labeled(L"Пользователь БД", db_user_);
    add_labeled(L"Пароль БД", db_password_);
    add_labeled(L"Порт БД (пусто = по умолчанию)", db_port_);
    add_labeled(L"Docker-контейнер", docker_);
    ssz->Add(muted_label(src, L"Пароль БД хранится в том же vault, что и пароли VPS. Для peer-auth Postgres "
                              L"оставьте пароль пустым."),
             0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    src->SetSizer(ssz);
    nb->AddPage(src, L"Источник");

    // --- Назначение ---
    auto* dst = new wxScrolledWindow(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL);
    dst->SetName(L"card-page");
    dst->SetScrollRate(0, 16);
    auto* dsz = new wxBoxSizer(wxVERTICAL);
    dsz->Add(muted_label(dst, L"Куда класть готовые архивы. Путь назначения обязателен и должен быть абсолютным."),
             0, wxALL, 8);
    dest_same_ = new wxRadioButton(dst, wxID_ANY, L"На этом же VPS", wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
    dest_other_ = new wxRadioButton(dst, wxID_ANY, L"На другую VPS из списка FaTTY");
    dest_local_ = new wxRadioButton(dst, wxID_ANY, L"На этот компьютер (где запущен FaTTY)");
    dest_same_->SetValue(job_.dest_kind == BackupDestKind::SameVps);
    dest_other_->SetValue(job_.dest_kind == BackupDestKind::OtherVps);
    dest_local_->SetValue(job_.dest_kind == BackupDestKind::LocalPc);
    dsz->Add(dest_same_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    dsz->Add(muted_label(dst, L"Быстро и без трафика через ПК. Удобно, если на сервере есть отдельный диск."), 0,
             wxLEFT | wxRIGHT | wxBOTTOM, 8);
    dsz->Add(dest_other_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    dsz->Add(muted_label(dst, L"В режиме «пока FaTTY открыт» копия идёт через ваш ПК. Для больших объёмов лучше "
                              L"потом поставить cron и прямой rsync между серверами."),
             0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    {
      wxArrayString names;
      int sel = 0;
      for (const auto& s : config_.servers) {
        if (s.archived && s.id != job_.dest_server_id) continue;
        dest_server_ids_.push_back(s.id);
        names.Add(wxString::FromUTF8(s.name.empty() ? s.host : s.name));
        if (s.id == job_.dest_server_id) sel = static_cast<int>(dest_server_ids_.size() - 1);
      }
      dest_server_ = new ThemedChoice(dst, wxID_ANY, wxDefaultPosition, wxDefaultSize, names);
      if (!names.empty()) dest_server_->SetSelection(sel);
    }
    dsz->Add(dest_server_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    dsz->Add(dest_local_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    dsz->Add(muted_label(dst, L"Архив скачивается по SFTP в выбранную папку Windows. Cron для этого режима "
                              L"недоступен — ПК может быть выключен."),
             0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* prow = new wxBoxSizer(wxHORIZONTAL);
    dest_path_ = new wxTextCtrl(dst, wxID_ANY, wxString::FromUTF8(job_.dest_path));
    auto* browse = make_button(dst, L"Обзор…", BtnIcon::Folder);
    browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
      wxDirDialog dlg(this, L"Папка для копий на этом компьютере", dest_path_->GetValue());
      if (dlg.ShowModal() == wxID_OK) dest_path_->SetValue(dlg.GetPath());
    });
    prow->Add(dest_path_, 1, wxALIGN_CENTER_VERTICAL);
    prow->Add(browse, 0, wxLEFT, 8);
    dsz->Add(new wxStaticText(dst, wxID_ANY, L"Папка назначения"), 0, wxLEFT | wxRIGHT, 8);
    dsz->Add(prow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    dst->SetSizer(dsz);
    nb->AddPage(dst, L"Назначение");

    // --- Расписание ---
    auto* sch = new wxScrolledWindow(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL);
    sch->SetName(L"card-page");
    sch->SetScrollRate(0, 16);
    auto* zsz = new wxBoxSizer(wxVERTICAL);
    enabled_ = new ThemedCheckBox(sch, wxID_ANY, L"Включить автоматический запуск");
    enabled_->SetValue(job_.enabled);
    zsz->Add(enabled_, 0, wxALL, 8);
    zsz->Add(muted_label(sch, L"Клиентский режим работает только пока открыт FaTTY (как автоопрос «Состояние»). "
                              L"Минимальный интервал — 1 час."),
             0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    {
      wxArrayString modes;
      modes.Add(L"Пока FaTTY открыт (клиент)");
      modes.Add(L"На сервере (cron)");
      schedule_ = new ThemedChoice(sch, wxID_ANY, wxDefaultPosition, wxDefaultSize, modes);
      schedule_->SetSelection(job_.schedule_mode == BackupScheduleMode::Cron ? 1 : 0);
    }
    zsz->Add(schedule_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    {
      wxArrayString intervals;
      intervals.Add(L"1 час");
      intervals.Add(L"6 часов");
      intervals.Add(L"12 часов");
      intervals.Add(L"1 сутки");
      intervals.Add(L"1 неделя");
      intervals.Add(L"свой (секунды)…");
      interval_ = new ThemedChoice(sch, wxID_ANY, wxDefaultPosition, wxDefaultSize, intervals);
      const int presets[] = {3600, 6 * 3600, 12 * 3600, 86400, 7 * 86400};
      int sel = 5;
      for (int i = 0; i < 5; ++i) {
        if (job_.interval_sec == presets[i]) {
          sel = i;
          break;
        }
      }
      interval_->SetSelection(sel);
    }
    interval_sec_ = new wxTextCtrl(sch, wxID_ANY, std::to_wstring(job_.interval_sec));
    zsz->Add(new wxStaticText(sch, wxID_ANY, L"Интервал"), 0, wxLEFT | wxRIGHT, 8);
    zsz->Add(interval_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    zsz->Add(interval_sec_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    sch->SetSizer(zsz);
    nb->AddPage(sch, L"Расписание");

    // --- Лимиты ---
    auto* lim = new wxScrolledWindow(nb, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL);
    lim->SetName(L"card-page");
    lim->SetScrollRate(0, 16);
    auto* lsz = new wxBoxSizer(wxVERTICAL);
    lsz->Add(muted_label(lim, L"Лимит защищает диск от переполнения. При достижении порога выполняются выбранные "
                              L"действия. Самую новую копию программа не удаляет."),
             0, wxALL, 8);
    max_gb_ = new wxTextCtrl(lim, wxID_ANY, wxString::Format(L"%.1f", job_.max_total_bytes / (1024.0 * 1024.0 * 1024.0)));
    overflow_pct_ = new wxTextCtrl(lim, wxID_ANY, std::to_wstring(job_.overflow_at_pct));
    auto add_num = [&](const wchar_t* label, wxTextCtrl* field) {
      auto* row = new wxBoxSizer(wxHORIZONTAL);
      row->Add(new wxStaticText(lim, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
      row->Add(field, 0, wxLEFT, 8);
      lsz->Add(row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    };
    add_num(L"Лимит всех копий, ГБ", max_gb_);
    add_num(L"Порог действий, %", overflow_pct_);

    act_warn_ = new ThemedCheckBox(lim, wxID_ANY, L"Предупреждение");
    act_oldest_ = new ThemedCheckBox(lim, wxID_ANY, L"Удалять самые старые");
    act_bytes_ = new ThemedCheckBox(lim, wxID_ANY, L"Удалить заданный объём старых");
    act_stride_ = new ThemedCheckBox(lim, wxID_ANY, L"Удаление через шаг (N удалить, M оставить)");
    auto has = [&](BackupOverflowAction a) {
      return std::find(job_.overflow_actions.begin(), job_.overflow_actions.end(), a) != job_.overflow_actions.end();
    };
    act_warn_->SetValue(has(BackupOverflowAction::Warn));
    act_oldest_->SetValue(has(BackupOverflowAction::DeleteOldest));
    act_bytes_->SetValue(has(BackupOverflowAction::DeleteBytes));
    act_stride_->SetValue(has(BackupOverflowAction::DeleteStride));
    lsz->Add(act_warn_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    lsz->Add(act_oldest_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    lsz->Add(act_bytes_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    delete_gb_ = new wxTextCtrl(lim, wxID_ANY,
                                wxString::Format(L"%.1f", job_.delete_bytes_amount / (1024.0 * 1024.0 * 1024.0)));
    add_num(L"Объём удаления, ГБ", delete_gb_);
    lsz->Add(act_stride_, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    stride_del_ = new wxTextCtrl(lim, wxID_ANY, std::to_wstring(job_.stride_delete));
    stride_keep_ = new wxTextCtrl(lim, wxID_ANY, std::to_wstring(job_.stride_keep));
    add_num(L"Удалить подряд", stride_del_);
    add_num(L"Оставить подряд", stride_keep_);
    preview_ = muted_label(lim, wxString::FromUTF8(describe_overflow_preview(job_)));
    lsz->Add(preview_, 0, wxALL, 8);
    min_free_gb_ =
        new wxTextCtrl(lim, wxID_ANY, wxString::Format(L"%.1f", job_.min_dest_free_bytes / (1024.0 * 1024.0 * 1024.0)));
    max_one_gb_ = new wxTextCtrl(
        lim, wxID_ANY,
        job_.max_single_archive_bytes > 0
            ? wxString::Format(L"%.1f", job_.max_single_archive_bytes / (1024.0 * 1024.0 * 1024.0))
            : wxString(L"0"));
    add_num(L"Мин. свободное место dest, ГБ", min_free_gb_);
    add_num(L"Макс. размер одной копии, ГБ (0 = без лимита)", max_one_gb_);
    auto refresh_preview = [this](wxCommandEvent&) { update_preview(); };
    for (auto* w : {max_gb_, overflow_pct_, stride_del_, stride_keep_, delete_gb_}) {
      w->Bind(wxEVT_TEXT, refresh_preview);
    }
    act_warn_->Bind(wxEVT_CHECKBOX, refresh_preview);
    act_oldest_->Bind(wxEVT_CHECKBOX, refresh_preview);
    act_bytes_->Bind(wxEVT_CHECKBOX, refresh_preview);
    act_stride_->Bind(wxEVT_CHECKBOX, refresh_preview);
    lim->SetSizer(lsz);
    nb->AddPage(lim, L"Лимиты");

    error_ = new wxStaticText(this, wxID_ANY, L"");
    error_->SetForegroundColour(Theme::err());
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    auto* cancel = make_button(this, L"Отмена", BtnIcon::Cancel);
    auto* ok = make_button(this, L"Сохранить", BtnIcon::Save);
    ok->SetDefault();
    buttons->AddStretchSpacer();
    buttons->Add(cancel, 0, wxRIGHT, 8);
    buttons->Add(ok, 0);
    cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { EndModal(wxID_CANCEL); });
    ok->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { on_ok(); });

    root->Add(nb, 1, wxEXPAND | wxALL, 8);
    root->Add(error_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    SetSizer(root);
    SetMinSize(FromDIP(wxSize(720, 640)));
    // Если сохранённой геометрии ещё нет — стартуем с нормального размера, не с крошечного default.
    if (!settings || settings->dialog_geometry.find("backup_job") == settings->dialog_geometry.end()) {
      SetSize(FromDIP(wxSize(780, 700)));
      if (GetParent()) CentreOnParent();
    }
    setup_layout(settings, "backup_job", true, std::move(persist));
    sync_kind_ui();
    kind_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { sync_kind_ui(); });
  }

  BackupJob result;
  bool accepted = false;

 private:
  static std::string join_lines(const std::vector<std::string>& lines) {
    std::ostringstream ss;
    for (std::size_t i = 0; i < lines.size(); ++i) {
      if (i) ss << '\n';
      ss << lines[i];
    }
    return ss.str();
  }
  static std::vector<std::string> split_lines(const wxString& text) {
    std::vector<std::string> out;
    std::istringstream in(text.utf8_string());
    std::string line;
    while (std::getline(in, line)) {
      auto t = trim(line);
      if (!t.empty()) out.push_back(std::move(t));
    }
    return out;
  }
  static std::int64_t gb_to_bytes(const wxString& text) {
    double gb = 0;
    text.ToDouble(&gb);
    if (gb < 0) gb = 0;
    return static_cast<std::int64_t>(gb * 1024.0 * 1024.0 * 1024.0);
  }

  void sync_kind_ui() {
    const int k = kind_->GetSelection();
    const bool files = k <= 0;
    const bool docker = k == 2;
    paths_->Enable(files);
    excludes_->Enable(files);
    db_engine_->Enable(!files);
    db_name_->Enable(!files);
    db_user_->Enable(!files);
    db_password_->Enable(!files);
    db_port_->Enable(!files);
    docker_->Enable(docker);
  }

  void update_preview() {
    BackupJob tmp = collect_unchecked();
    preview_->SetLabel(wxString::FromUTF8(describe_overflow_preview(tmp)));
    preview_->Wrap(FromDIP(520));
    Layout();
  }

  BackupJob collect_unchecked() {
    BackupJob j = job_;
    j.name = name_->GetValue().utf8_string();
    int si = server_->GetSelection();
    if (si >= 0 && si < static_cast<int>(server_ids_.size())) j.source_server_id = server_ids_[si];
    j.kind = static_cast<BackupKind>(std::max(0, kind_->GetSelection()));
    j.paths = split_lines(paths_->GetValue());
    j.exclude_globs = split_lines(excludes_->GetValue());
    j.db_engine = static_cast<BackupDbEngine>(std::max(0, db_engine_->GetSelection()));
    j.db_name = trim(db_name_->GetValue().utf8_string());
    j.db_user = trim(db_user_->GetValue().utf8_string());
    j.db_password = db_password_->GetValue().utf8_string();
    long port = 0;
    db_port_->GetValue().ToLong(&port);
    j.db_port = static_cast<int>(port);
    j.docker_container = trim(docker_->GetValue().utf8_string());
    if (dest_other_->GetValue())
      j.dest_kind = BackupDestKind::OtherVps;
    else if (dest_local_->GetValue())
      j.dest_kind = BackupDestKind::LocalPc;
    else
      j.dest_kind = BackupDestKind::SameVps;
    j.dest_path = trim(dest_path_->GetValue().utf8_string());
    int di = dest_server_->GetSelection();
    if (di >= 0 && di < static_cast<int>(dest_server_ids_.size())) j.dest_server_id = dest_server_ids_[di];
    j.enabled = enabled_->GetValue();
    j.schedule_mode = schedule_->GetSelection() == 1 ? BackupScheduleMode::Cron : BackupScheduleMode::Client;
    const int presets[] = {3600, 6 * 3600, 12 * 3600, 86400, 7 * 86400};
    int isel = interval_->GetSelection();
    if (isel >= 0 && isel < 5)
      j.interval_sec = presets[isel];
    else {
      long v = j.interval_sec;
      interval_sec_->GetValue().ToLong(&v);
      j.interval_sec = static_cast<int>(v);
    }
    j.max_total_bytes = gb_to_bytes(max_gb_->GetValue());
    long pct = j.overflow_at_pct;
    overflow_pct_->GetValue().ToLong(&pct);
    j.overflow_at_pct = static_cast<int>(pct);
    j.overflow_actions.clear();
    if (act_warn_->GetValue()) j.overflow_actions.push_back(BackupOverflowAction::Warn);
    if (act_oldest_->GetValue()) j.overflow_actions.push_back(BackupOverflowAction::DeleteOldest);
    if (act_bytes_->GetValue()) j.overflow_actions.push_back(BackupOverflowAction::DeleteBytes);
    if (act_stride_->GetValue()) j.overflow_actions.push_back(BackupOverflowAction::DeleteStride);
    long sd = j.stride_delete, sk = j.stride_keep;
    stride_del_->GetValue().ToLong(&sd);
    stride_keep_->GetValue().ToLong(&sk);
    j.stride_delete = static_cast<int>(sd);
    j.stride_keep = static_cast<int>(sk);
    j.delete_bytes_amount = gb_to_bytes(delete_gb_->GetValue());
    j.min_dest_free_bytes = gb_to_bytes(min_free_gb_->GetValue());
    j.max_single_archive_bytes = gb_to_bytes(max_one_gb_->GetValue());
    clamp_backup_job(j);
    return j;
  }

  void on_ok() {
    auto j = collect_unchecked();
    auto v = validate_backup_job(j, config_);
    if (!v.ok) {
      error_->SetLabel(wxString::FromUTF8(v.errors.front()));
      error_->Wrap(FromDIP(560));
      Layout();
      return;
    }
    if (!v.warnings.empty()) {
      wxString msg = L"Проверьте настройки:\n";
      for (const auto& w : v.warnings) msg += L"• " + wxString::FromUTF8(w) + L"\n";
      msg += L"\nСохранить всё равно?";
      if (!ask_confirm(this, L"Предупреждение", msg, L"Сохранить", false)) return;
    }
    result = std::move(j);
    accepted = true;
    EndModal(wxID_OK);
  }

  BackupJob job_;
  Config& config_;
  std::vector<std::string> server_ids_;
  std::vector<std::string> dest_server_ids_;
  wxTextCtrl* name_{};
  ThemedChoice* server_{};
  ThemedChoice* kind_{};
  wxTextCtrl* paths_{};
  wxTextCtrl* excludes_{};
  ThemedChoice* db_engine_{};
  wxTextCtrl* db_name_{};
  wxTextCtrl* db_user_{};
  wxTextCtrl* db_password_{};
  wxTextCtrl* db_port_{};
  wxTextCtrl* docker_{};
  wxRadioButton* dest_same_{};
  wxRadioButton* dest_other_{};
  wxRadioButton* dest_local_{};
  ThemedChoice* dest_server_{};
  wxTextCtrl* dest_path_{};
  ThemedCheckBox* enabled_{};
  ThemedChoice* schedule_{};
  ThemedChoice* interval_{};
  wxTextCtrl* interval_sec_{};
  wxTextCtrl* max_gb_{};
  wxTextCtrl* overflow_pct_{};
  ThemedCheckBox* act_warn_{};
  ThemedCheckBox* act_oldest_{};
  ThemedCheckBox* act_bytes_{};
  ThemedCheckBox* act_stride_{};
  wxTextCtrl* delete_gb_{};
  wxTextCtrl* stride_del_{};
  wxTextCtrl* stride_keep_{};
  wxTextCtrl* min_free_gb_{};
  wxTextCtrl* max_one_gb_{};
  wxStaticText* preview_{};
  wxStaticText* error_{};
};

}  // namespace

bool edit_backup_job_dialog(wxWindow* parent, BackupJob& job, Config& config, AppSettings* settings,
                            std::function<void()> persist) {
  BackupJobDialog dlg(parent, job, config, settings, std::move(persist));
  dlg.ShowModal();
  if (!dlg.accepted) return false;
  job = std::move(dlg.result);
  return true;
}

BackupWindow::BackupWindow(wxWindow* parent, Config* config, BackupMonitor* monitor,
                           std::shared_ptr<BackupJournal> journal, AppSettings* settings,
                           std::function<void()> persist, std::string preferred_server_id,
                           std::function<bool()> confirm_export)
    : wxPanel(parent),
      config_(config),
      monitor_(monitor),
      journal_(std::move(journal)),
      settings_(settings),
      persist_(std::move(persist)),
      preferred_server_id_(std::move(preferred_server_id)),
      confirm_export_(std::move(confirm_export)) {
  SetName(L"card-page");
  auto* root = new wxBoxSizer(wxVERTICAL);
  hint_ = muted_label(
      this,
      L"Это копии данных на VPS, не локальные копии config.json (Настройки → Данные). "
      L"Клиентский автозапуск работает только пока открыт FaTTY. Можно запускать вручную в любой момент.");
  root->Add(hint_, 0, wxALL, 8);

  show_all_cb_ = new ThemedCheckBox(this, wxID_ANY, L"Показать все VPS");
  show_all_cb_->SetValue(settings_ && settings_->backup_show_all_servers);
  root->Add(show_all_cb_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

  list_ = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                         wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES | wxBORDER_NONE);
  list_->AppendColumn(L"Название", wxLIST_FORMAT_LEFT, FromDIP(150));
  list_->AppendColumn(L"VPS", wxLIST_FORMAT_LEFT, FromDIP(100));
  list_->AppendColumn(L"Тип", wxLIST_FORMAT_LEFT, FromDIP(90));
  list_->AppendColumn(L"Куда", wxLIST_FORMAT_LEFT, FromDIP(110));
  list_->AppendColumn(L"Расписание", wxLIST_FORMAT_LEFT, FromDIP(145));
  list_->AppendColumn(L"Последняя копия", wxLIST_FORMAT_LEFT, FromDIP(140));
  list_->AppendColumn(L"Размер · длительность", wxLIST_FORMAT_LEFT, FromDIP(155));
  list_->AppendColumn(L"Последний результат FaTTY", wxLIST_FORMAT_LEFT, FromDIP(180));
  root->Add(list_, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
  next_run_ = new wxStaticText(this, wxID_ANY, L"");
  root->Add(next_run_, 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, 8);
  next_run_timer_.SetOwner(this);
  Bind(wxEVT_TIMER, [this](wxTimerEvent&) { if (IsShownOnScreen()) update_next_run(); }, next_run_timer_.GetId());
  next_run_timer_.Start(1000);

  auto* buttons = new wxBoxSizer(wxHORIZONTAL);
  auto* add = make_button(this, L"Добавить", BtnIcon::Plus);
  auto* edit = edit_btn_ = make_button(this, L"Изменить", BtnIcon::Pencil);
  auto* dup = make_button(this, L"Дублировать", BtnIcon::Copy);
  auto* del = delete_btn_ = make_button(this, L"Удалить", BtnIcon::Trash);
  run_btn_ = make_button(this, L"Запустить", BtnIcon::Play);
  cron_btn_ = make_button(this, L"Поставить cron", BtnIcon::Save);
  uncron_btn_ = make_button(this, L"Снять cron", BtnIcon::Trash);
  auto* journal_btn = make_button(this, L"Весь журнал…", BtnIcon::List);
  buttons->Add(add, 0, wxRIGHT, 6);
  buttons->Add(edit, 0, wxRIGHT, 6);
  buttons->Add(dup, 0, wxRIGHT, 6);
  buttons->Add(del, 0, wxRIGHT, 6);
  buttons->Add(run_btn_, 0, wxRIGHT, 6);
  buttons->Add(cron_btn_, 0, wxRIGHT, 6);
  buttons->Add(uncron_btn_, 0, wxRIGHT, 6);
  buttons->Add(journal_btn, 0);
  root->Add(buttons, 0, wxALL, 8);

  auto* log_header = new wxBoxSizer(wxHORIZONTAL);
  log_header->Add(new wxStaticText(this, wxID_ANY, L"Текущий запуск"), 0, wxALIGN_CENTER_VERTICAL);
  cron_result_hint_ = new wxStaticText(this, wxID_ANY, L"Результат серверного cron ещё не получен.");
  cron_result_hint_->Hide();
  cron_read_btn_ = make_button(this, L"Проверить последний запуск cron", BtnIcon::Refresh);
  log_header->Add(cron_read_btn_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  cron_read_btn_->Hide();
  cron_read_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (const auto* job = selected_job()) change_cron(job->id, CronAction::ReadResult);
  });
  root->Add(cron_result_hint_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
  log_header->AddStretchSpacer();
  cron_status_ = new wxStaticText(this, wxID_ANY, L"");
  log_header->Add(cron_status_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  cron_retry_btn_ = make_button(this, L"Повторить", BtnIcon::Refresh);
  cron_retry_btn_->Hide();
  log_header->Add(cron_retry_btn_, 0, wxALIGN_CENTER_VERTICAL);
  cron_retry_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!cron_retry_) return;
    const auto [id, action] = *cron_retry_;
    change_cron(id, action);
  });
  root->Add(log_header, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
  log_ = new wxTextCtrl(this, wxID_ANY, L"", wxDefaultPosition, FromDIP(wxSize(-1, 140)),
                        wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2);
  root->Add(log_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

  SetSizer(root);
  apply_dark(this);

  add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_job(); });
  edit->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { edit_selected(); });
  dup->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { duplicate_selected(); });
  del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { delete_selected(); });
  run_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { run_selected(); });
  cron_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { install_cron_selected(); });
  uncron_btn_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { uninstall_cron_selected(); });
  journal_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { open_journal(); });
  show_all_cb_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
    if (settings_) {
      settings_->backup_show_all_servers = show_all_cb_->GetValue();
      if (persist_) persist_();
    }
    rebuild_list();
  });
  list_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { update_action_buttons(); });
  list_->Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent&) { update_action_buttons(); });
  list_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { edit_selected(); });
  rebuild_list();
}

BackupWindow::~BackupWindow() {
  *alive_ = false;
  if (journal_window_) {
    journal_window_->Destroy();
    journal_window_ = nullptr;
  }
}

void BackupWindow::reload() { rebuild_list(); }

void BackupWindow::set_preferred_server(const std::string& server_id) {
  preferred_server_id_ = server_id;
  rebuild_list();
}

void BackupWindow::focus_job(const std::string& job_id) {
  const auto it = std::find(row_job_ids_.begin(), row_job_ids_.end(), job_id);
  if (it == row_job_ids_.end()) return;
  const auto row = static_cast<long>(it - row_job_ids_.begin());
  list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  list_->EnsureVisible(row);
  list_->SetFocus();
  update_action_buttons();
}

void BackupWindow::append_log(const std::string& line) {
  if (!log_) return;
  log_->AppendText(wxString::FromUTF8(line));
  if (line.empty() || line.back() != '\n') log_->AppendText(L"\n");
}

std::string BackupWindow::default_source_server_id() const {
  if (!config_ || config_->servers.empty()) return {};
  if (!preferred_server_id_.empty()) {
    if (auto* s = config_->server_by_id(preferred_server_id_); s && !s->archived) {
      return preferred_server_id_;
    }
  }
  for (const auto& s : config_->servers) {
    if (!s.archived) return s.id;
  }
  return {};
}

void BackupWindow::rebuild_list() {
  const auto* previous = selected_job();
  const auto selected_id = previous ? previous->id : std::string{};
  long selected_row = -1;
  list_->DeleteAllItems();
  row_job_ids_.clear();
  if (!config_) return;
  const bool show_all = settings_ && settings_->backup_show_all_servers;
  long row = 0;
  for (const auto& j : config_->backup_jobs) {
    if (!show_all && !preferred_server_id_.empty() && j.source_server_id != preferred_server_id_) {
      continue;
    }
    const Server* s = config_->server_by_id(j.source_server_id);
    list_->InsertItem(row, wxString::FromUTF8(j.name));
    list_->SetItem(row, 1, wxString::FromUTF8(s ? (s->name.empty() ? s->host : s->name) : "?"));
    list_->SetItem(row, 2, wxString::FromUTF8(backup_kind_label(j.kind)));
    list_->SetItem(row, 3, wxString::FromUTF8(backup_dest_label(j.dest_kind)));
    const auto schedule = j.cron_installed ? L"Cron установлен" :
        j.schedule_mode == BackupScheduleMode::Cron ? L"Cron не установлен" :
        j.enabled ? L"По расписанию FaTTY" : L"Выключено";
    list_->SetItem(row, 4, schedule);
    const auto when = format_unix_local(j.last_success_unix);
    auto latest = when.empty() ? wxString(j.last_archive_name.empty() ? L"Нет записей" : L"Дата неизвестна")
                               : wxString::FromUTF8(when);
    if (!j.last_archive_name.empty()) latest += L" · " + wxString::FromUTF8(j.last_archive_name);
    list_->SetItem(row, 5, latest);
    const auto [bytes, duration] = last_archive_stats(j);
    list_->SetItem(row, 6, bytes <= 0 && !duration ? wxString(L"—") :
        (bytes > 0 ? wxString::FromUTF8(format_size(bytes)) : wxString(L"—")) + L" · " +
        (duration ? wxString::FromUTF8(format_duration(*duration)) : wxString(L"—")));
    BackupJournalEntry history;
    history.status = j.last_status;
    const auto result = j.last_status.empty() ? wxString(L"Нет результата") :
                                               wxString::FromUTF8(history.status_display());
    list_->SetItem(row, 7, result);
    row_job_ids_.push_back(j.id);
    if (j.id == selected_id) selected_row = row;
    ++row;
  }
  if (selected_row >= 0) {
    list_->SetItemState(selected_row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    if (list_->HasFocus()) list_->EnsureVisible(selected_row);
  }
  update_action_buttons();
}

std::pair<std::int64_t, std::optional<double>> BackupWindow::last_archive_stats(const BackupJob& job) {
  if (!job.last_success_duration_sec && !job.last_archive_name.empty() && journal_) {
    if (!legacy_stats_loaded_) {
      legacy_stats_loaded_ = true;
      for (const auto& entry : journal_->load()) {
        if ((entry.status != "ok" && entry.status != "warned") || entry.archive_name.empty()) continue;
        legacy_archive_stats_.try_emplace({entry.job_id, entry.archive_name}, entry.archive_bytes, entry.duration_sec);
      }
    }
    const auto item = legacy_archive_stats_.find({job.id, job.last_archive_name});
    if (item != legacy_archive_stats_.end()) {
      return {job.last_archive_bytes > 0 ? job.last_archive_bytes : item->second.first, item->second.second};
    }
  }
  return {job.last_archive_bytes, job.last_success_duration_sec};
}

BackupJob* BackupWindow::selected_job() {
  long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  if (i < 0 || !config_ || i >= static_cast<long>(row_job_ids_.size())) return nullptr;
  return config_->backup_job_by_id(row_job_ids_[static_cast<std::size_t>(i)]);
}

void BackupWindow::add_job() {
  if (!config_ || config_->servers.empty()) {
    wxMessageBox(L"Сначала добавьте VPS.", L"Резервные копии");
    return;
  }
  BackupJob job = BackupJob::make_new(default_source_server_id());
  if (!edit_backup_job_dialog(this, job, *config_, settings_, persist_)) return;
  if (!ask_confirm(this, L"Создать задание", L"Создать задание «" + wxString::FromUTF8(job.name) + L"»?", L"Создать",
                   false))
    return;
  config_->backup_jobs.push_back(std::move(job));
  if (persist_) persist_();
  rebuild_list();
}

void BackupWindow::duplicate_selected() {
  auto* job = selected_job();
  if (!job) return;
  std::vector<std::string> names;
  for (const auto& j : config_->backup_jobs) names.push_back(j.name);
  auto clone = job->duplicate(copy_name(job->name, names));
  config_->backup_jobs.push_back(std::move(clone));
  if (persist_) persist_();
  rebuild_list();
}

void BackupWindow::edit_selected() {
  auto* job = selected_job();
  if (!job || maintenance_busy_) return;
  BackupJob copy = *job;
  if (!edit_backup_job_dialog(this, copy, *config_, settings_, persist_)) return;
  if (job->cron_installed && (copy.source_server_id != job->source_server_id ||
                             copy.schedule_mode != job->schedule_mode)) {
    wxMessageBox(L"Сначала снимите установленный cron.", L"Резервные копии", wxOK | wxICON_INFORMATION, this);
    return;
  }
  if (job->cron_installed && copy.cron_interval_sec == 0) copy.cron_interval_sec = job->interval_sec;
  if (cron_retry_ && cron_retry_->first == job->id) {
    cron_retry_.reset();
    cron_retry_btn_->Hide();
    Layout();
  }
  *job = std::move(copy);
  if (persist_) persist_();
  rebuild_list();
}

void BackupWindow::delete_selected() {
  const auto* job = selected_job();
  if (!job || maintenance_busy_) return;
  const auto id = job->id;
  const auto name = wxString::FromUTF8(job->name);
  if (job->cron_installed) {
    if (ask_confirm(this, L"Удалить задание", L"Снять расписание и удалить «" + name + L"»?\nVPS: " +
                    source_target(*config_, *job),
                    L"Снять cron и удалить", false, BtnIcon::Trash)) {
      change_cron(id, CronAction::Delete);
    }
    return;
  }
  if (ask_confirm(this, L"Удалить задание", L"Удалить «" + name + L"»? Созданные копии сохранятся.",
                  L"Удалить", false, BtnIcon::Trash)) erase_job(id);
}

void BackupWindow::erase_job(const std::string& id) {
  if (cron_retry_ && cron_retry_->first == id) {
    cron_retry_.reset();
    cron_retry_btn_->Hide();
    Layout();
  }
  std::erase_if(config_->backup_jobs, [&id](const BackupJob& job) { return job.id == id; });
  if (persist_) persist_();
  rebuild_list();
}

void BackupWindow::run_selected() {
  auto* job = selected_job();
  if (!job || !monitor_ || maintenance_busy_) return;
  const auto* server = config_->server_by_id(job->source_server_id);
  const bool production = server && server->environment == ServerEnvironment::Production;
  if (!ask_confirm(this, L"Запуск",
                   L"Запустить «" + wxString::FromUTF8(job->name) + L"»?\nVPS: " + source_target(*config_, *job),
                   L"Запустить", !production, BtnIcon::Play)) return;
  const auto when = format_unix_local(unix_now());
  log_->AppendText(L"\n— Запуск " + wxString::FromUTF8(job->name));
  if (!when.empty()) log_->AppendText(L" · " + wxString::FromUTF8(when));
  log_->AppendText(L" —\n");
  monitor_->run_now(job->id);
  update_next_run();
}

void BackupWindow::open_journal() {
  if (!journal_) {
    wxMessageBox(L"Журнал резервов недоступен.", L"Резервные копии");
    return;
  }
  if (!journal_window_) {
    journal_window_ = new BackupJournalWindow(wxGetTopLevelParent(this), journal_, settings_, persist_,
                                              confirm_export_);
    journal_window_->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
      journal_window_ = nullptr;
      ev.Skip();
    });
  }
  journal_window_->Show();
  journal_window_->Raise();
}

void BackupWindow::install_cron_selected() {
  const auto* job = selected_job();
  if (!job || maintenance_busy_) return;
  const auto id = job->id;
  if (ask_confirm(this, L"Cron", L"Установить скрипт и расписание?\nVPS: " + source_target(*config_, *job),
                  L"Установить", false)) change_cron(id, CronAction::Install);
}

void BackupWindow::uninstall_cron_selected() {
  const auto* job = selected_job();
  if (!job || maintenance_busy_) return;
  const auto id = job->id;
  if (ask_confirm(this, L"Снять cron", L"Снять расписание и удалить скрипт задания?\nVPS: " + source_target(*config_, *job),
                  L"Снять", false, BtnIcon::Trash)) change_cron(id, CronAction::Uninstall);
}

void BackupWindow::update_action_buttons() {
  const auto* job = selected_job();
  const bool ready = job && !maintenance_busy_;
  const bool installed = job && job->cron_installed;
  cron_result_hint_->Show(installed);
  cron_read_btn_->Show(installed);
  cron_read_btn_->Enable(ready && installed);
  update_next_run();
  if (installed) {
    const auto checked = format_unix_local(job->last_cron_result_unix);
    cron_result_hint_->SetLabel(checked.empty() ? wxString(L"Результат серверного cron ещё не получен.") :
                              L"Последний полученный запуск cron: " + wxString::FromUTF8(checked));
  }
  Layout();
  edit_btn_->Enable(ready);
  delete_btn_->Enable(ready);
  run_btn_->Enable(ready);
  cron_btn_->Enable(ready && job->dest_kind != BackupDestKind::LocalPc);
  uncron_btn_->Enable(ready && (job->cron_installed || job->schedule_mode == BackupScheduleMode::Cron));
}

void BackupWindow::update_next_run() {
  const auto* job = selected_job();
  wxString label;
  if (job) {
    const auto now = unix_now();
    using Activity = BackupMonitor::JobActivity;
    const auto activity = monitor_ ? monitor_->activity(*job, now) : Activity::Scheduled;
    if (activity == Activity::Running) {
      label = L"Задание выполняется";
    } else if (activity == Activity::WaitingForBackup) {
      label = L"Ожидает: выполняется другое задание резервного копирования";
    } else if (activity == Activity::WaitingForServer) {
      label = L"Ожидает: один из VPS занят выполнением команды";
    } else if (activity == Activity::WaitingForMaintenance) {
      label = L"Ожидает: выполняется операция с cron";
    } else if (job->cron_installed) {
      const auto next = backup_next_cron_run(*job, now);
      if (next > 0) {
        const int offset = *job->cron_utc_offset_minutes;
        const auto local_on_server = wxDateTime(static_cast<time_t>(next + offset * 60));
        label = L"Ожидаемый запуск cron: " + local_on_server.Format(L"%d.%m.%Y %H:%M", wxDateTime::UTC) +
                wxString::Format(L" · время VPS (UTC%c%02d:%02d)", offset < 0 ? L'-' : L'+',
                                 std::abs(offset) / 60, std::abs(offset) % 60);
      } else {
        label = L"Cron: " + wxString::FromUTF8(cron_schedule_description(*job)) +
                L" по времени VPS. Часовой пояс станет известен после проверки cron.";
      }
    } else if (job->schedule_mode == BackupScheduleMode::Cron) {
      label = L"Следующий запуск: cron ещё не установлен";
    } else if (!job->enabled) {
      label = L"Следующий запуск: расписание выключено";
    } else {
      const auto next = backup_next_client_run(*job, now);
      if (next <= now) {
        label = L"Следующий запуск: как только FaTTY сможет запустить задание";
      } else {
        const auto local = wxDateTime(static_cast<time_t>(next));
        label = L"Следующий запуск: " + local.Format(L"%d.%m.%Y %H:%M") + L" · время компьютера";
        const auto zone = local.Format(L"%z");
        if (parse_cron_utc_offset(std::string(zone.utf8_string()))) {
          label += L" (UTC" + zone.Left(3) + L":" + zone.Right(2) + L")";
        }
      }
    }
  }
  if (next_run_->GetLabel() != label) next_run_->SetLabel(label);
  if (next_run_->IsShown() != !label.empty()) {
    next_run_->Show(!label.empty());
    Layout();
  }
}

void BackupWindow::apply_cron_result(const std::string& id, const CronRunRecord& run) {
  auto* job = config_->backup_job_by_id(id);
  if (!job || !journal_) return;
  BackupJournalEntry entry;
  entry.id = "cron:" + id + ":" + std::to_string(run.started) + ":" + std::to_string(run.finished);
  entry.started_at = format_unix_local(static_cast<double>(run.started));
  entry.finished_at = format_unix_local(static_cast<double>(run.finished));
  entry.duration_sec = static_cast<double>(run.finished - run.started);
  entry.job_id = id;
  entry.job_name = job->name;
  entry.server_id = job->source_server_id;
  if (const auto* server = config_->server_by_id(job->source_server_id)) {
    entry.server_name = server->name.empty() ? server->host : server->name;
  }
  entry.kind_label = backup_kind_label(job->kind);
  entry.dest_label = entry.server_name;
  entry.status = run.exit_code == 0 ? "ok" : "error";
  if (run.exit_code != 0) entry.error = "Скрипт cron завершился с кодом " + std::to_string(run.exit_code);
  entry.archive_path = run.archive_path;
  if (!entry.archive_path.empty()) entry.archive_name = entry.archive_path.substr(entry.archive_path.find_last_of('/') + 1);
  entry.archive_bytes = run.bytes;
  entry.log = "Результат получен со скрипта cron на исходном VPS.";
  const auto saved = journal_->load(journal_->max_entries);
  if (std::none_of(saved.begin(), saved.end(), [&entry](const BackupJournalEntry& row) { return row.id == entry.id; })) {
    journal_->append(entry);
    cron_status_->SetLabel(L"Результат добавлен в журнал");
  } else {
    cron_status_->SetLabel(L"Этот запуск уже в журнале");
  }
  const auto when = static_cast<double>(run.finished);
  job->last_cron_result_unix = std::max(job->last_cron_result_unix, when);
  if (when >= job->last_run_unix) {
    job->last_run_unix = when;
    job->last_status = entry.status;
    job->last_error = entry.error;
  }
  if (run.exit_code == 0 && when >= job->last_success_unix) {
    job->last_success_unix = when;
    job->last_archive_name = entry.archive_name;
    job->last_archive_bytes = entry.archive_bytes;
    job->last_success_duration_sec = entry.duration_sec;
  }
  if (persist_) persist_();
  rebuild_list();
}

void BackupWindow::change_cron(const std::string& id, CronAction action) {
  auto* job = config_->backup_job_by_id(id);
  if (!job || maintenance_busy_ || !monitor_) return;
  if (!monitor_->begin_maintenance()) {
    wxMessageBox(L"Дождитесь завершения текущего резервного копирования и повторите.", L"Cron",
                 wxOK | wxICON_INFORMATION, this);
    return;
  }
  maintenance_busy_ = true;
  cron_retry_.reset();
  cron_retry_btn_->Hide();
  const auto action_text = wxString(action == CronAction::Install ? L"Установка cron…" :
                                    action == CronAction::ReadResult ? L"Получение результата cron…" : L"Снятие cron…");
  cron_status_->SetLabel(action_text);
  append_log(std::string(action_text.utf8_string()) + " " + job->name);
  Layout();
  update_action_buttons();

  auto alive = alive_;
  try {
    Config snapshot;
    snapshot.servers = config_->servers;
    std::thread([this, id, action, alive, snapshot = std::move(snapshot), copy = *job]() mutable {
      BackupRunResult result;
      std::optional<CronRunRecord> record;
      std::string log;
      const auto capture = [&log](const std::string& line) {
        log += line;
        if (line.empty() || line.back() != '\n') log += '\n';
      };
      try {
        BackupEngine engine;
        if (action == CronAction::ReadResult) {
          record = engine.read_cron_result(copy, snapshot);
          result.ok = true;
        } else {
          result = action == CronAction::Install ? engine.install_cron(copy, snapshot, capture)
                                                : engine.uninstall_cron(copy, snapshot, capture);
        }
      } catch (const std::exception& exc) {
        result.error = exc.what();
      }
      if (!alive->load()) return;
      wxTheApp->CallAfter([this, alive, id, action, copy = std::move(copy), result = std::move(result),
                          log = std::move(log), record = std::move(record)] {
        if (!alive->load()) return;
        maintenance_busy_ = false;
        monitor_->end_maintenance();
        if (!log.empty()) append_log(log);
        if (!result.ok) {
          cron_status_->SetLabel(L"Ошибка cron");
          cron_retry_ = std::make_pair(id, action);
          cron_retry_btn_->Show();
          append_log(result.error);
          Layout();
          update_action_buttons();
          return;
        }
        if (action == CronAction::ReadResult) {
          if (auto* saved = config_->backup_job_by_id(id);
              saved && saved->cron_utc_offset_minutes != copy.cron_utc_offset_minutes) {
            saved->cron_utc_offset_minutes = copy.cron_utc_offset_minutes;
            if (persist_) persist_();
          }
          if (record) {
            apply_cron_result(id, *record);
          } else {
            cron_status_->SetLabel(L"Результат ещё не появился");
            append_log("Скрипты предыдущей версии не записывают результат. Обновите установленный cron и дождитесь запуска.");
          }
          update_action_buttons();
          return;
        }
        cron_status_->SetLabel(action == CronAction::Install ? L"Cron установлен" : L"Cron снят");
        if (action == CronAction::Delete) {
          erase_job(id);
        } else if (auto* saved = config_->backup_job_by_id(id)) {
          saved->cron_installed = copy.cron_installed;
          saved->cron_interval_sec = copy.cron_interval_sec;
          saved->cron_utc_offset_minutes = copy.cron_utc_offset_minutes;
          saved->schedule_mode = copy.schedule_mode;
          if (persist_) persist_();
          rebuild_list();
        }
        Layout();
        update_action_buttons();
      });
    }).detach();
  } catch (const std::exception& exc) {
    maintenance_busy_ = false;
    monitor_->end_maintenance();
    cron_status_->SetLabel(L"Не удалось запустить операцию");
    cron_retry_ = std::make_pair(id, action);
    cron_retry_btn_->Show();
    append_log(exc.what());
    Layout();
    update_action_buttons();
  }
}

}  // namespace fatty
