#pragma once

#include <string>

namespace fatty {

/// Шифрует plaintext через DPAPI текущей учётной записи Windows (без UI).
std::string dpapi_protect(const std::string& plaintext);

/// Расшифровывает токен DPAPI (без UI). Пустой token → пустая строка.
std::string dpapi_unprotect(const std::string& token);

/// Запрос учётных данных текущего пользователя Windows (CredUI).
/// hwnd_parent — HWND родителя или nullptr. Возвращает true при успешной проверке.
bool confirm_windows_user(void* hwnd_parent, const std::wstring& message);

}  // namespace fatty
