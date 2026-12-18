#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• У каждого VPS свой черновик. Команды можно искать по всем группам, а частые VPS поднимать автоматически\n"
    "• Очередь предупреждает о дубликате. Вывод сохраняет позицию прокрутки\n"
    "• Импорт показывает изменения заранее. Профиль можно восстановить с сохранением предыдущей версии\n"
    "• Журнал проверяет локальные архивы и получает результаты cron. Редактор показывает обе версии файла";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
