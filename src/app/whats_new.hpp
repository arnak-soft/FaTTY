#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• Журнал запоминает наборы фильтров и открывает сохранённую команду из записи\n"
    "• Бэкапы показывают причину ожидания, размер и длительность последней успешной копии\n"
    "• На экране состояния можно показать только проблемные VPS\n"
    "• В SFTP можно сортировать список и копировать полные пути. В диалогах проще работать с клавиатуры";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
