#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• SFTP сохраняет файлы через временную копию, а редактор ждёт ответа сервера\n"
    "• При ошибке сохранения настроек FaTTY показывает причину и предлагает повторить\n"
    "• Подтверждения запуска показывают VPS. F5 работает в разделе «Команды»\n"
    "• Остановка запуска ставит очередь на паузу. Её можно продолжить или очистить";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
