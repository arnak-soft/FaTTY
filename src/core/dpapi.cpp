#include "core/dpapi.hpp"

#include "core/util.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <wincred.h>
#include <lmcons.h>
#include <objbase.h>
#endif

#include <stdexcept>
#include <vector>

namespace fatty {

std::string dpapi_protect(const std::string& plaintext) {
  if (plaintext.empty()) {
    return "";
  }
#ifdef _WIN32
  DATA_BLOB in{};
  in.cbData = static_cast<DWORD>(plaintext.size());
  in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
  DATA_BLOB out{};
  if (!CryptProtectData(&in, L"FaTTY", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    throw std::runtime_error("Не удалось зашифровать пароль через DPAPI Windows.");
  }
  std::string token = b64_encode(out.pbData, out.cbData);
  if (out.pbData) {
    LocalFree(out.pbData);
  }
  return token;
#else
  throw std::runtime_error("DPAPI доступен только на Windows");
#endif
}

std::string dpapi_unprotect(const std::string& token) {
  if (token.empty()) {
    return "";
  }
#ifdef _WIN32
  auto raw = b64_decode(token);
  DATA_BLOB in{};
  in.cbData = static_cast<DWORD>(raw.size());
  in.pbData = raw.empty() ? nullptr : raw.data();
  DATA_BLOB out{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    throw std::runtime_error(
        "Не удалось расшифровать пароль. Файл конфига привязан к этой учётной записи Windows.");
  }
  std::string text(reinterpret_cast<char*>(out.pbData), out.cbData);
  if (out.pbData) {
    LocalFree(out.pbData);
  }
  return text;
#else
  throw std::runtime_error("DPAPI доступен только на Windows");
#endif
}

bool confirm_windows_user(void* hwnd_parent, const std::wstring& message) {
#ifdef _WIN32
  wchar_t user[UNLEN + 1]{};
  DWORD user_len = UNLEN + 1;
  if (!GetUserNameW(user, &user_len)) {
    return false;
  }

  CREDUI_INFOW cui{};
  cui.cbSize = sizeof(cui);
  cui.hwndParent = static_cast<HWND>(hwnd_parent);
  cui.pszMessageText = message.empty() ? L"Подтвердите учётную запись Windows, чтобы продолжить."
                                       : message.c_str();
  cui.pszCaptionText = L"FaTTY";

  ULONG auth_package = 0;
  LPVOID out_cred = nullptr;
  ULONG out_cred_size = 0;
  BOOL save = FALSE;
  DWORD flags = CREDUIWIN_GENERIC | CREDUIWIN_ENUMERATE_CURRENT_USER;

  const DWORD prompt_rc = CredUIPromptForWindowsCredentialsW(
      &cui, 0, &auth_package, nullptr, 0, &out_cred, &out_cred_size, &save, flags);
  if (prompt_rc != ERROR_SUCCESS || !out_cred || out_cred_size == 0) {
    if (out_cred) {
      SecureZeroMemory(out_cred, out_cred_size);
      CoTaskMemFree(out_cred);
    }
    return false;
  }

  WCHAR user_buf[UNLEN + 1]{};
  WCHAR domain_buf[DNLEN + 1]{};
  WCHAR password_buf[CREDUI_MAX_PASSWORD_LENGTH + 1]{};
  DWORD user_buf_size = UNLEN + 1;
  DWORD domain_buf_size = DNLEN + 1;
  DWORD password_buf_size = CREDUI_MAX_PASSWORD_LENGTH + 1;

  const BOOL unpacked = CredUnPackAuthenticationBufferW(
      0, out_cred, out_cred_size, user_buf, &user_buf_size, domain_buf, &domain_buf_size, password_buf,
      &password_buf_size);
  SecureZeroMemory(out_cred, out_cred_size);
  CoTaskMemFree(out_cred);
  if (!unpacked) {
    SecureZeroMemory(password_buf, sizeof(password_buf));
    return false;
  }

  // Сравниваем с текущим пользователем (домен\имя или только имя).
  std::wstring entered = user_buf;
  std::wstring current = user;
  auto lower = [](std::wstring s) {
    for (auto& ch : s) {
      if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return s;
  };
  const auto entered_l = lower(entered);
  const auto current_l = lower(current);
  bool same_user = (entered_l == current_l);
  if (!same_user) {
    const auto slash = entered_l.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
      same_user = (entered_l.substr(slash + 1) == current_l);
    }
  }
  if (!same_user) {
    SecureZeroMemory(password_buf, sizeof(password_buf));
    return false;
  }

  HANDLE token = nullptr;
  const BOOL logged_on = LogonUserW(user_buf, domain_buf[0] ? domain_buf : nullptr, password_buf,
                                    LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &token);
  SecureZeroMemory(password_buf, sizeof(password_buf));
  if (!logged_on || !token) {
    return false;
  }
  CloseHandle(token);
  return true;
#else
  (void)hwnd_parent;
  (void)message;
  return false;
#endif
}

}  // namespace fatty
