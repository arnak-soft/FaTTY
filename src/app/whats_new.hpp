#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• Журнал команд фильтруется по датам и показывает предпросмотр экспорта выбранных записей\n"
    "• Импорт и восстановление профиля показывают изменения до подтверждения\n"
    "• Состояние VPS отмечает устаревшие замеры. Резервные копии показывают следующий запуск\n"
    "• В SFTP есть закладки, безопасное переименование и сравнение версий при конфликте";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
