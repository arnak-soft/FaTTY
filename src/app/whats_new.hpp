#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• В выводе видны VPS, команда и причина ошибки. Подробности открывают нужную запись журнала\n"
    "• Журнал фильтруется по VPS и результату. При повторе можно выбрать версию команды\n"
    "• Связки показывают результат каждого шага. Упавший шаг можно повторить отдельно\n"
    "• Файлы показывают связь и прогресс, состояние — время проверки, журнал бэкапов — путь к архиву";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
