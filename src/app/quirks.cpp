#include "app/quirks.hpp"

#include <random>

namespace fatty {
namespace {

std::mt19937& rng() {
  static thread_local std::mt19937 gen{std::random_device{}()};
  return gen;
}

}  // namespace

const std::vector<QuirkInfo>& quirk_catalog() {
  static const std::vector<QuirkInfo> kCatalog = {
      {"about7", "О программе ×7", "Справка → О программе: семь кликов по строке версии"},
      {"ready50", "Готово с характером", "Каждый 50-й успешный запуск команды в статусе"},
      {"dirty_notes", "Что нового (dirty)", "Сборка с суффиксом -dirty в «Что нового»"},
      {"icon_shift", "FaTTYcat", "Shift+клик по иконке в заголовке окна"},
      {"ping_soul", "Душа сервера", "Иногда после успешной «Проверить связь»"},
      {"todo_empty", "TODO", "Пустой список «Задачи…» — иногда другой текст"},
      {"ssh100", "100 SSH", "Сотый успешный запуск команды"},
      {"amber1983", "Янтарь 1983", "Последний цвет в палитре VPS"},
      {"queue5", "Очередь как техдолг", "Когда в очереди 5 и больше заданий"},
      {"exit_shell", "Shell ещё дышит", "Редко — подтверждение при выходе"},
      {"catalog", "Этот список", "Семь кликов по версии в «О программе», затем Shift+клик по ASCII"},
  };
  return kCatalog;
}

bool version_looks_dirty(std::string_view version) {
  return version.find("dirty") != std::string_view::npos;
}

std::string whats_new_notes_for_build(std::string_view notes, std::string_view version) {
  std::string out{notes};
  if (!version_looks_dirty(version)) return out;
  if (!out.empty() && out.back() != '\n') out.push_back('\n');
  out += "• ты это читаешь";
  return out;
}

bool quirk_chance(int one_in_n) {
  if (one_in_n <= 1) return true;
  std::uniform_int_distribution<int> dist(1, one_in_n);
  return dist(rng()) == 1;
}

std::string maybe_joke_ready_status(std::string_view status, int ok_runs) {
  if (ok_runs <= 0 || ok_runs % 50 != 0) return std::string{status};
  constexpr std::string_view kPrefix = "Готово";
  if (status.size() < kPrefix.size() || status.compare(0, kPrefix.size(), kPrefix) != 0) {
    return std::string{status};
  }
  std::string out = "Готово. Сервер тоже надеется.";
  out.append(status.substr(kPrefix.size()));
  return out;
}

std::string queue_quirk_suffix(std::size_t queue_size) {
  if (queue_size < 5) return {};
  return "  ·  Очередь растёт. Как техдолг.";
}

std::string_view about_ascii_tty() {
  return "  .--------.\n"
         "  | FaTTY  |\n"
         "  | ______ |\n"
         "  ||______||\n"
         "  '--------'\n"
         "Это не PuTTY. Это FaTTY.";
}

std::string_view todo_empty_quirk_hint() { return "TODO: придумать шутку"; }

std::string_view connection_ok_quirk_status() {
  return "Пинг есть. Душа сервера — неизвестно.";
}

std::string_view milestone_100_message() { return "100 SSH без ручного ssh. Достойно."; }

std::string_view exit_quirk_confirm() { return "Точно? Shell ещё дышит."; }

std::string_view title_quirk_a() { return "FaTTYcat"; }

std::string_view title_quirk_b() { return "ФаТТЙ"; }

}  // namespace fatty
