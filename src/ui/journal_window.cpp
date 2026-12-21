#include "ui/journal_window.hpp"

#include "core/util.hpp"
#include "ui/dialogs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <wx/app.h>
#include <wx/checkbox.h>
#include <wx/clipbrd.h>
#include <wx/dateevt.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/choicdlg.h>
#include <algorithm>
#include <unordered_set>

namespace fatty {

namespace {
std::string server_key(const JournalEntry& entry) {
  return entry.server_id.empty() ? entry.target() : entry.server_id;
}
enum Period { AllTime, Today, RecentWeek, Custom };
}  // namespace

JournalWindow::JournalWindow(wxWindow* parent, std::shared_ptr<Journal> journal,
                             std::function<void(const JournalEntry&)> on_rerun, AppSettings* settings,
                             std::function<bool()> persist, std::function<bool(const JournalEntry&)> reveal,
                             std::function<bool()> confirm_export)
    : wxFrame(parent, wxID_ANY, L"Журнал команд", wxDefaultPosition, wxDefaultSize),
      journal_(std::move(journal)),
      on_rerun_(std::move(on_rerun)),
      settings_(settings),
      persist_(std::move(persist)),
      reveal_(std::move(reveal)),
      confirm_export_(std::move(confirm_export)) {
  set_icon(this);
  const bool had_geometry = settings && settings->dialog_geometry.count("journal");
  SetSize(FromDIP(wxSize(960, 580)));
  setup_frame_geometry(this, settings, "journal", true, [this] { if (persist_) persist_(); });
  if (!had_geometry) CentreOnParent();
  auto* panel = new wxPanel(this);
  filter_ = new wxTextCtrl(panel, wxID_ANY);
  filter_->SetHint(L"Команда, сервер или текст вывода");
  servers_filter_ = new wxChoice(panel, wxID_ANY);
  const wxArrayString results{L"Все результаты", L"Только ошибки", L"Успешные", L"Прерванные"};
  results_filter_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, results);
  results_filter_->SetSelection(0);
  const wxArrayString periods{L"За всё время", L"Сегодня", L"Последние 7 дней", L"Выбрать даты…"};
  period_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, periods);
  period_->SetSelection(AllTime);
  servers_filter_->SetName(L"VPS");
  results_filter_->SetName(L"Результат");
  period_->SetName(L"Период");
  auto* presets = make_button(panel, L"Наборы фильтров", BtnIcon::List);
  presets->Show(settings_ != nullptr);
  const auto today = wxDateTime::Today();
  from_ = new wxDatePickerCtrl(panel, wxID_ANY, today - wxDateSpan::Days(6));
  to_ = new wxDatePickerCtrl(panel, wxID_ANY, today);
  from_->SetName(L"Начальная дата");
  to_->SetName(L"Конечная дата");
  filter_->SetName(L"Поиск в журнале");
  filter_->MoveAfterInTabOrder(to_);
  period_hint_ = new wxStaticText(panel, wxID_ANY, L"Начальная дата позже конечной.");
  period_hint_->SetForegroundColour(Theme::err());
  auto* rerun = make_button(panel, L"Повтор", BtnIcon::Repeat);
  reveal_button_ = make_button(panel, L"К команде", BtnIcon::None);
  auto* copy = make_button(panel, L"Копировать", BtnIcon::Copy);
  auto* save = make_button(panel, L"Экспорт…", BtnIcon::Save);
  auto* del = make_button(panel, L"Удалить", BtnIcon::Trash);
  rerun_ = rerun;
  copy_ = copy;
  save_ = save;
  delete_ = del;
  auto* clear = make_button(panel, L"Очистить", BtnIcon::Clear);
  auto* list_card = new RoundedCard(panel);
  list_ = new wxListCtrl(list_card, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxBORDER_NONE);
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
  auto* actions = new wxBoxSizer(wxHORIZONTAL);
  for (auto* control : {static_cast<wxWindow*>(rerun), reveal_button_, copy_, save_, delete_}) {
    actions->Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  }
  actions->AddStretchSpacer();
  actions->Add(clear, 0, wxALIGN_CENTER_VERTICAL);
  auto* split = new wxBoxSizer(wxVERTICAL);
  split->Add(list_card, 1, wxEXPAND);
  split->Add(detail_card, 1, wxEXPAND | wxTOP, 8);
  auto* root = new wxBoxSizer(wxVERTICAL);
  auto* facets = new wxBoxSizer(wxHORIZONTAL);
  facets->Add(servers_filter_, 1, wxRIGHT | wxALIGN_CENTER_VERTICAL, 8);
  facets->Add(results_filter_, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 8);
  facets->Add(period_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
  facets->Add(presets, 0, wxALIGN_CENTER_VERTICAL);
  root->Add(facets, 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, 8);
  dates_ = new wxBoxSizer(wxHORIZONTAL);
  dates_->Add(new wxStaticText(panel, wxID_ANY, L"С"), 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 6);
  dates_->Add(from_, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 8);
  dates_->Add(new wxStaticText(panel, wxID_ANY, L"по"), 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 6);
  dates_->Add(to_, 0, wxALIGN_CENTER_VERTICAL);
  root->Add(dates_, 0, wxTOP | wxLEFT | wxRIGHT, 8);
  root->Add(period_hint_, 0, wxTOP | wxLEFT | wxRIGHT, 8);
  root->Add(top, 0, wxEXPAND | wxALL, 8);
  root->Add(actions, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
  root->Add(split, 1, wxEXPAND | wxALL, 8);
  panel->SetSizer(root);
  auto* outer = new wxBoxSizer(wxVERTICAL);
  outer->Add(panel, 1, wxEXPAND);
  SetSizer(outer);
  apply_dark(this);
  reload();
  presets->Bind(wxEVT_BUTTON, [this, presets](wxCommandEvent&) { show_presets(presets); });
  reveal_button_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_command(); });
  filter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { reload_preserving_selection(); });
  servers_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { reload_preserving_selection(); });
  results_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { reload_preserving_selection(); });
  period_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { reload_preserving_selection(); });
  from_->Bind(wxEVT_DATE_CHANGED, [this](wxDateEvent&) { reload_preserving_selection(); });
  to_->Bind(wxEVT_DATE_CHANGED, [this](wxDateEvent&) { reload_preserving_selection(); });
  list_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { update_selection(); });
  list_->Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent&) { update_selection(); });
  rerun->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (list_->GetSelectedItemCount() != 1) return;
    long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (i >= 0 && on_rerun_) {
      const auto entry = entries_[static_cast<std::size_t>(i)];
      on_rerun_(entry);
    }
  });
  copy->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (list_->GetSelectedItemCount() != 1) return;
    long i = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    if (i < 0) return;
    auto text = entries_[static_cast<std::size_t>(i)].as_text();
    if (wxTheClipboard->Open()) {
      wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(text)));
      wxTheClipboard->Close();
    }
  });
  save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { export_entries(); });
  del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { delete_selected(); });
  clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
    if (!ask_confirm(this, L"Журнал", L"Очистить журнал?", L"Очистить", false, BtnIcon::Trash)) return;
    journal_->clear();
    detail_->Clear();
    reload();
  });
  list_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& e) {
    if (!(list_->GetItemState(e.GetIndex(), wxLIST_STATE_SELECTED) & wxLIST_STATE_SELECTED)) {
      for (long row : selected_rows()) list_->SetItemState(row, 0, wxLIST_STATE_SELECTED);
    }
    list_->SetItemState(e.GetIndex(), wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    wxMenu menu;
    menu.Append(1, L"Удалить запись");
    menu.Enable(1, list_->GetSelectedItemCount() == 1);
    menu.Append(2, L"Экспортировать выбранное…");
    if (reveal_button_->IsEnabled()) menu.Append(3, L"Перейти к команде");
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { delete_selected(); }, 1);
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { export_entries(); }, 2);
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) { show_command(); }, 3);
    show_themed_menu(this, &menu);
  });
  Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
    if (e.GetKeyCode() == WXK_DELETE && wxWindow::FindFocus() == list_) {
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
  const long focused = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_FOCUSED);
  const auto focused_id = focused >= 0 && static_cast<std::size_t>(focused) < entries_.size()
      ? entries_[static_cast<std::size_t>(focused)].id : std::string{};
  std::unordered_set<std::string> keep;
  for (long row : selected_rows()) keep.insert(entries_[static_cast<std::size_t>(row)].id);
  reload();
  long first = -1;
  long next_focus = -1;
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    const auto row = static_cast<long>(i);
    if (entries_[i].id == focused_id) next_focus = row;
    if (!keep.contains(entries_[i].id)) continue;
    if (first < 0) first = row;
    list_->SetItemState(row, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
  }
  if (next_focus < 0) next_focus = first;
  if (next_focus >= 0) {
    list_->SetItemState(next_focus, wxLIST_STATE_FOCUSED, wxLIST_STATE_FOCUSED);
    if (list_->HasFocus()) list_->EnsureVisible(next_focus);
  }
  update_selection();
}

bool JournalWindow::select_entry(const std::string& id) {
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].id != id) continue;
    const auto row = static_cast<long>(i);
    for (long selected : selected_rows()) list_->SetItemState(selected, 0, wxLIST_STATE_SELECTED);
    list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                        wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
    list_->EnsureVisible(row);
    detail_->ChangeValue(wxString::FromUTF8(entries_[i].as_text()));
    return true;
  }
  return false;
}

void JournalWindow::focus_entry(const std::string& id) {
  if (id.empty() || select_entry(id)) {
    list_->SetFocus();
    return;
  }
  servers_filter_->SetSelection(0);
  results_filter_->SetSelection(0);
  period_->SetSelection(AllTime);
  filter_->ChangeValue(L"");
  reload();
  if (select_entry(id)) list_->SetFocus();
  else detail_->ChangeValue(L"Запись больше недоступна в журнале.");
}

void JournalWindow::delete_selected() {
  if (list_->GetSelectedItemCount() != 1) return;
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

std::vector<long> JournalWindow::selected_rows() const {
  std::vector<long> rows;
  for (long row = -1; (row = list_->GetNextItem(row, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) != -1;) {
    if (static_cast<std::size_t>(row) < entries_.size()) rows.push_back(row);
  }
  return rows;
}

void JournalWindow::update_selection() {
  const auto count = list_->GetSelectedItemCount();
  const auto row = list_->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
  const auto* entry = row >= 0 && static_cast<std::size_t>(row) < entries_.size()
                          ? &entries_[static_cast<std::size_t>(row)] : nullptr;
  rerun_->Enable(count == 1);
  copy_->Enable(count == 1);
  delete_->Enable(count == 1);
  save_->Enable(!entries_.empty());
  reveal_button_->Enable(reveal_ && count == 1 && entry && entry->kind == "command" && !entry->command_id.empty());
  if (count > 1) {
    detail_->ChangeValue(wxString::Format(L"Выбрано записей: %d. Их можно сохранить через «Экспорт…».", count));
    return;
  }
  detail_->ChangeValue(entry ? wxString::FromUTF8(entry->as_text()) : wxString{});
}

void JournalWindow::show_command() {
  const auto rows = selected_rows();
  if (!reveal_ || rows.size() != 1) return;
  const auto entry = entries_[static_cast<std::size_t>(rows.front())];
  if (entry.kind != "command" || entry.command_id.empty()) return;
  if (reveal_(entry)) Hide();
  else wxMessageBox(L"Сохранённая команда или её VPS больше недоступны.", L"Журнал команд", wxOK | wxICON_INFORMATION, this);
}

void JournalWindow::save_presets(std::vector<JournalFilterPreset> presets) {
  std::swap(settings_->journal_filter_presets, presets);
  if (persist_ && !persist_()) {
    std::swap(settings_->journal_filter_presets, presets);
    wxMessageBox(L"Не удалось сохранить наборы фильтров.", L"Журнал команд", wxOK | wxICON_ERROR, this);
  }
}

void JournalWindow::apply_preset(const JournalFilterPreset& preset) {
  filter_->ChangeValue(wxString::FromUTF8(preset.query));
  results_filter_->SetSelection(preset.result);
  period_->SetSelection(preset.period);
  wxDateTime from, through;
  if (from.ParseISODate(wxString::FromUTF8(preset.from_date))) from_->SetValue(from);
  if (through.ParseISODate(wxString::FromUTF8(preset.through_date))) to_->SetValue(through);
  servers_filter_->SetSelection(0);
  if (!preset.server_key.empty()) {
    const auto existing = std::find(server_keys_.begin(), server_keys_.end(), preset.server_key);
    if (existing == server_keys_.end()) {
      servers_filter_->Append(wxString::FromUTF8(preset.server_label));
      server_keys_.push_back(preset.server_key);
      servers_filter_->SetSelection(static_cast<int>(server_keys_.size()));
    } else {
      servers_filter_->SetSelection(static_cast<int>(std::distance(server_keys_.begin(), existing)) + 1);
    }
  }
  reload_preserving_selection();
  list_->SetFocus();
}

void JournalWindow::show_presets(wxWindow* anchor) {
  if (!settings_) return;
  wxMenu menu;
  menu.Append(1, L"Сохранить текущие фильтры…");
  menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
    if (period_->GetSelection() == Custom && from_->GetValue() > to_->GetValue()) {
      from_->SetFocus();
      return;
    }
    wxTextEntryDialog dialog(this, L"Название набора фильтров", L"Сохранить набор");
    if (dialog.ShowModal() != wxID_OK) return;
    const auto name = dialog.GetValue().Strip(wxString::both);
    if (name.empty()) return;
    auto presets = settings_->journal_filter_presets;
    const auto existing = std::find_if(presets.begin(), presets.end(), [&name](const auto& saved) {
      return wxString::FromUTF8(saved.name).CmpNoCase(name) == 0;
    });
    if (existing != presets.end() &&
        !ask_confirm(this, L"Набор уже есть", L"Сохранить текущие фильтры в набор «" + name + L"»?",
                     L"Заменить", false, BtnIcon::Save)) return;
    const auto server = servers_filter_->GetSelection();
    JournalFilterPreset preset{
        std::string(name.utf8_string()), server > 0 ? server_keys_.at(static_cast<std::size_t>(server - 1)) : "",
        server > 0 ? std::string(servers_filter_->GetStringSelection().utf8_string()) : "",
        std::string(filter_->GetValue().utf8_string()), results_filter_->GetSelection(), period_->GetSelection(),
        std::string(from_->GetValue().FormatISODate().utf8_string()),
        std::string(to_->GetValue().FormatISODate().utf8_string())};
    if (existing == presets.end()) presets.push_back(std::move(preset));
    else *existing = std::move(preset);
    save_presets(std::move(presets));
  }, 1);
  const auto& presets = settings_->journal_filter_presets;
  if (!presets.empty()) {
    menu.Append(2, L"Удалить набор…");
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
      auto saved = settings_->journal_filter_presets;
      wxArrayString choices;
      for (const auto& preset : saved) choices.Add(wxString::FromUTF8(preset.name));
      wxSingleChoiceDialog dialog(this, L"Выберите набор фильтров для удаления.", L"Наборы фильтров", choices);
      if (dialog.ShowModal() != wxID_OK || dialog.GetSelection() == wxNOT_FOUND) return;
      saved.erase(saved.begin() + dialog.GetSelection());
      save_presets(std::move(saved));
    }, 2);
    menu.AppendSeparator();
    int id = 100;
    for (const auto& preset : presets) {
      auto label = wxString::FromUTF8(preset.name);
      label.Replace(L"&", L"&&");
      label.Replace(L"\t", L" ");
      menu.Append(id, label);
      menu.Bind(wxEVT_MENU, [this, preset](wxCommandEvent&) { apply_preset(preset); }, id++);
    }
  }
  show_themed_menu(this, &menu, anchor->ClientToScreen(wxPoint(0, anchor->GetClientSize().y)));
}

void JournalWindow::export_entries() {
  if (entries_.empty()) return;
  if (!confirm_export_ || !confirm_export_()) return;
  const auto rows = selected_rows();
  const auto snapshot = entries_;
  wxDialog dialog(this, wxID_ANY, L"Экспорт журнала", wxDefaultPosition, FromDIP(wxSize(740, 520)),
                  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
  auto* root = new wxBoxSizer(wxVERTICAL);
  auto* scope = new wxChoice(&dialog, wxID_ANY);
  if (!rows.empty()) scope->Append(wxString::Format(L"Выбранные записи (%zu)", rows.size()));
  scope->Append(wxString::Format(L"Все записи по текущим фильтрам (%zu)", snapshot.size()));
  scope->SetSelection(0);
  root->Add(scope, 0, wxEXPAND | wxALL, FromDIP(10));
  auto* fields = new wxBoxSizer(wxHORIZONTAL);
  auto* commands = new wxCheckBox(&dialog, wxID_ANY, L"Текст команд");
  auto* addresses = new wxCheckBox(&dialog, wxID_ANY, L"Адреса VPS");
  auto* output = new wxCheckBox(&dialog, wxID_ANY, L"Вывод и ошибки");
  for (auto* check : {commands, addresses, output}) {
    check->SetValue(true);
    fields->Add(check, 0, wxRIGHT, FromDIP(12));
  }
  root->Add(fields, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
  auto* preview = new wxTextCtrl(&dialog, wxID_ANY, L"", wxDefaultPosition, wxDefaultSize,
                                 wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2);
  style_text(preview, true);
  root->Add(preview, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
  root->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, FromDIP(10));
  if (auto* ok = dialog.FindWindow(wxID_OK)) ok->SetLabel(L"Сохранить…");
  dialog.SetSizer(root);
  apply_dark(&dialog);
  std::string text;
  auto refresh = [&] {
    text.clear();
    auto add = [&](const JournalEntry& entry) {
      if (!text.empty()) text += "\n\n────────────────────────────────────────────────\n\n";
      text += entry.export_text(commands->GetValue(), addresses->GetValue(), output->GetValue());
    };
    if (!rows.empty() && scope->GetSelection() == 0) {
      for (long row : rows) add(snapshot[static_cast<std::size_t>(row)]);
    } else {
      for (const auto& entry : snapshot) add(entry);
    }
    preview->ChangeValue(wxString::FromUTF8(text));
  };
  scope->Bind(wxEVT_CHOICE, [&](wxCommandEvent&) { refresh(); });
  for (auto* check : {commands, addresses, output}) {
    check->Bind(wxEVT_CHECKBOX, [&](wxCommandEvent&) { refresh(); });
  }
  refresh();
  dialog.CentreOnParent();
  scope->SetFocus();
  const int decision = dialog.ShowModal();
  list_->SetFocus();
  if (decision != wxID_OK) return;
  wxFileDialog file(this, L"Сохранить журнал", L"", L"journal.txt", L"Текст (*.txt)|*.txt",
                    wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
  const int location = file.ShowModal();
  list_->SetFocus();
  if (location != wxID_OK) return;
  try {
    atomic_write_text(std::filesystem::path(file.GetPath().ToStdWstring()), text);
  } catch (const std::exception& exception) {
    wxMessageBox(wxString::FromUTF8(exception.what()), L"Ошибка экспорта", wxOK | wxICON_ERROR, this);
  }
}

void JournalWindow::reload() {
  auto all = journal_->load(journal_->max_entries);
  const int period = period_->GetSelection();
  const auto today = wxDateTime::Today();
  const auto from = period == Custom ? from_->GetValue().ResetTime() :
                    period == RecentWeek ? today - wxDateSpan::Days(6) : today;
  const auto through = period == Custom ? to_->GetValue().ResetTime() : today;
  const bool invalid_range = period == Custom && from > through;
  const auto until = through + wxDateSpan::Days(1);
  auto* panel = period_->GetParent();
  panel->GetSizer()->Show(dates_, period == Custom);
  period_hint_->Show(invalid_range);
  panel->Layout();
  const auto query = filter_->GetValue().Strip(wxString::both).Lower();
  const auto previous = servers_filter_->GetSelection();
  const auto server = previous > 0 && static_cast<std::size_t>(previous) <= server_keys_.size()
      ? server_keys_[static_cast<std::size_t>(previous - 1)] : std::string{};
  const auto previous_server_label = servers_filter_->GetStringSelection();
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
  if (index == 0 && !server.empty()) {
    servers_filter_->Append(previous_server_label);
    server_keys_.push_back(server);
    index = static_cast<int>(server_keys_.size());
  }
  servers_filter_->SetSelection(index);
  const int result = results_filter_->GetSelection();
  entries_.clear();
  for (auto& entry : all) {
    if (invalid_range) break;
    if (period != AllTime) {
      const auto started = entry.started_unix();
      if (!started || *started < static_cast<double>(from.GetTicks()) ||
          *started >= static_cast<double>(until.GetTicks())) continue;
    }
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
  update_selection();
}

}  // namespace fatty
