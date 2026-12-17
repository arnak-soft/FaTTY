#pragma once

#include <string>
#include <string_view>

namespace fatty {

// Пользователю при первом запуске новой версии. 1–4 коротких пункта
// с последнего git-тега. Агент обновляет после каждого заметного изменения.
inline constexpr std::string_view kWhatsNew =
    "• Можно работать без мастер-пароля (секреты через Windows)\n"
    "• Мастер-пароль включается позже в Настройках\n"
    "• «Показать пароль» без vault — подтверждение Windows\n"
    "• «Забыл мастер-пароль…»: оставить данные или полный сброс";

std::string release_version_id(std::string_view version);
bool should_show_whats_new(std::string_view last_seen, std::string_view current,
                           std::string_view notes = kWhatsNew);

}  // namespace fatty
