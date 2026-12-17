#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• SFTP заменяет файлы после записи, а редактор сохраняет текст при сбое\n"
    "• Очередь показывает ожидающие запуски. Их можно отменять по одному\n"
    "• Метка VPS видна в списке, шапке и подтверждении. Для продакшена Enter оставляет отмену\n"
    "• Установка и снятие cron выполняются в фоне. Нижнюю панель можно свернуть";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
