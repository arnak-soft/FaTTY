#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• Общая очередь: команда и связка ждут, если уже что-то идёт\n"
    "• Список VPS: порядок Ctrl+↑/↓ или «Вверх»/«Вниз» в меню\n"
    "• Дата создания VPS — из календаря, по умолчанию день записи\n"
    "• Клик по пустому месту в списке снимает выделение";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
