#include "net/sftp_session.hpp"

#include "core/remote_text.hpp"
#include "core/util.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <regex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <libssh2.h>
#include <libssh2_sftp.h>

namespace fatty {

std::string RemoteEntry::kind_label() const {
  if (is_link && is_dir) return "ссылка → папка";
  if (is_link) return "ссылка";
  return is_dir ? "папка" : "файл";
}

std::string format_size(long long n) {
  if (n < 0) return "—";
  if (n < 1024) return std::to_string(n) + " Б";
  const char* units[] = {"КБ", "МБ", "ГБ"};
  long long div = 1024;
  for (int i = 0; i < 3; ++i) {
    if (n < div * 1024 || i == 2) {
      double value = static_cast<double>(n) / static_cast<double>(div);
      char buf[32];
      if (value < 10) {
        std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[i]);
      } else {
        std::snprintf(buf, sizeof(buf), "%.0f %s", value, units[i]);
      }
      return buf;
    }
    div *= 1024;
  }
  return std::to_string(n) + " Б";
}

std::string format_mtime(long long ts) {
  if (ts <= 0) return "—";
  std::time_t t = static_cast<std::time_t>(ts);
  std::tm tm{};
#ifdef _WIN32
  if (localtime_s(&tm, &t) != 0) return "—";
#else
  if (!localtime_r(&t, &tm)) return "—";
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%d.%m.%Y %H:%M", &tm);
  return buf;
}

std::string guess_start_path(const std::vector<Command>& commands) {
  static const std::regex cd_re(R"((?:^|[;&|\n])\s*cd\s+(/[^\s;&|]+))");
  for (const auto& command : commands) {
    std::smatch m;
    if (std::regex_search(command.command, m, cd_re)) {
      return m[1].str();
    }
  }
  return ".";
}

SFTPSession::SFTPSession() = default;

SFTPSession::~SFTPSession() {
  close();
}

void SFTPSession::connect(const Server& server, const std::string& start_path) {
  cancel_ = false;
  raw_ = ssh_connect_raw(server);
  auto* session = static_cast<LIBSSH2_SESSION*>(ssh_libssh2_session(raw_));
  sftp_ = libssh2_sftp_init(session);
  if (!sftp_) {
    close();
    throw SFTPError("Не удалось открыть SFTP. На сервере должна быть включена подсистема sftp.");
  }
  chdir(".");
  auto wanted = trim(start_path);
  if (!wanted.empty() && wanted != "." && wanted != remote_cwd) {
    try {
      chdir(wanted);
    } catch (const SFTPError&) {
    }
  }
}

void SFTPSession::close() {
  cancel_ = true;
  if (sftp_) {
    libssh2_sftp_shutdown(static_cast<LIBSSH2_SFTP*>(sftp_));
    sftp_ = nullptr;
  }
  if (raw_) {
    ssh_close_raw(raw_);
    raw_ = nullptr;
  }
  remote_cwd.clear();
}

void SFTPSession::cancel_transfer() {
  cancel_ = true;
}

bool SFTPSession::connection_lost() const {
  if (!raw_ || !sftp_) return true;
  auto* session = static_cast<LIBSSH2_SESSION*>(ssh_libssh2_session(raw_));
  switch (libssh2_session_last_errno(session)) {
    case LIBSSH2_ERROR_SOCKET_NONE:
    case LIBSSH2_ERROR_SOCKET_SEND:
    case LIBSSH2_ERROR_SOCKET_RECV:
    case LIBSSH2_ERROR_SOCKET_DISCONNECT:
    case LIBSSH2_ERROR_SOCKET_TIMEOUT:
    case LIBSSH2_ERROR_CHANNEL_CLOSED:
    case LIBSSH2_ERROR_CHANNEL_EOF_SENT:
      return true;
    default:
      return false;
  }
}

void SFTPSession::chdir(const std::string& path) {
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  auto* handle = libssh2_sftp_opendir(sftp, path.c_str());
  if (!handle) {
    throw SFTPError("Не удалось открыть каталог «" + path + "»");
  }
  libssh2_sftp_closedir(handle);
  char buf[1024];
  int n = libssh2_sftp_realpath(sftp, path.c_str(), buf, sizeof(buf));
  if (n > 0) {
    remote_cwd.assign(buf, static_cast<std::size_t>(n));
  } else {
    remote_cwd = path;
  }
}

std::vector<RemoteEntry> SFTPSession::listdir() {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  std::string cwd = remote_cwd.empty() ? "." : remote_cwd;
  auto* handle = libssh2_sftp_opendir(sftp, cwd.c_str());
  if (!handle) throw SFTPError("Не удалось прочитать каталог");
  std::vector<RemoteEntry> entries;
  char name[512];
  char longentry[512];
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  int read_result = 0;
  while ((read_result = libssh2_sftp_readdir_ex(handle, name, sizeof(name), longentry, sizeof(longentry), &attrs)) > 0) {
    std::string nm = name;
    if (nm.empty() || nm == "." || nm == "..") continue;
    RemoteEntry e;
    e.name = nm;
    e.path = posix_join(cwd, nm);
    e.is_link = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISLNK(attrs.permissions);
    e.is_dir = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
    if (e.is_link) {
      LIBSSH2_SFTP_ATTRIBUTES followed{};
      auto full = posix_join(cwd, nm);
      if (libssh2_sftp_stat(sftp, full.c_str(), &followed) == 0) {
        e.is_dir = (followed.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(followed.permissions);
      }
    }
    e.size = (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<long long>(attrs.filesize) : 0;
    e.mtime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<long long>(attrs.mtime) : 0;
    entries.push_back(std::move(e));
  }
  const bool lost = read_result < 0 && connection_lost();
  libssh2_sftp_closedir(handle);
  if (read_result < 0) {
    if (lost) {
      auto* session = static_cast<LIBSSH2_SESSION*>(ssh_libssh2_session(raw_));
      libssh2_session_set_last_error(session, LIBSSH2_ERROR_SOCKET_DISCONNECT, "SFTP connection lost");
    }
    throw SFTPError("Не удалось прочитать каталог полностью");
  }
  std::sort(entries.begin(), entries.end(), [](const RemoteEntry& a, const RemoteEntry& b) {
    if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
    return to_lower(a.name) < to_lower(b.name);
  });
  return entries;
}

void SFTPSession::enter(const std::string& path) {
  std::lock_guard lock(mutex_);
  chdir(path);
}

void SFTPSession::go_up() {
  std::lock_guard lock(mutex_);
  auto cwd = remote_cwd.empty() ? "/" : remote_cwd;
  if (cwd == "/") return;
  chdir(posix_parent(cwd));
}

void SFTPSession::mkdir(const std::string& name_in) {
  auto name = trim(name_in);
  while (!name.empty() && (name.back() == '/' || name.back() == '\\')) name.pop_back();
  if (name.empty() || name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
    throw SFTPError("Укажите имя папки без слэшей.");
  }
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  auto path = posix_join(remote_cwd, name);
  if (libssh2_sftp_mkdir(sftp, path.c_str(), 0755) != 0) {
    throw SFTPError("Не удалось создать папку");
  }
}

void SFTPSession::remove(const RemoteEntry& entry) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  auto path = posix_join(remote_cwd, entry.name);
  int rc = (entry.is_dir && !entry.is_link) ? libssh2_sftp_rmdir(sftp, path.c_str())
                                           : libssh2_sftp_unlink(sftp, path.c_str());
  if (rc != 0) {
    throw SFTPError("Не удалось удалить «" + entry.name + "»");
  }
}

namespace {

bool remote_file_info(LIBSSH2_SFTP* sftp, const std::string& path, LIBSSH2_SFTP_ATTRIBUTES& attrs) {
  if (libssh2_sftp_lstat(sftp, path.c_str(), &attrs) == 0) return true;
  if (libssh2_sftp_last_error(sftp) == LIBSSH2_FX_NO_SUCH_FILE) return false;
  throw SFTPError("Не удалось проверить «" + path + "»");
}

std::string destination_path(LIBSSH2_SFTP* sftp, const std::string& path) {
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  if (!remote_file_info(sftp, path, attrs) || !(attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) ||
      !LIBSSH2_SFTP_S_ISLNK(attrs.permissions)) return path;
  char resolved[4096];
  const int count = libssh2_sftp_realpath(sftp, path.c_str(), resolved, sizeof(resolved));
  if (count < 0) throw SFTPError("Не удалось разрешить ссылку «" + path + "»");
  return std::string(resolved, static_cast<std::size_t>(count));
}

class RemoteUpload {
 public:
  RemoteUpload(LIBSSH2_SFTP* sftp, const std::string& destination)
      : sftp_(sftp), path_(posix_join(destination.substr(0, destination.find_last_of('/') + 1),
                                     ".fatty-" + new_uuid() + ".part")) {
    handle_ = libssh2_sftp_open(sftp_, path_.c_str(),
                                 LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_EXCL, 0600);
    if (!handle_) throw SFTPError("Не удалось создать временный файл рядом с «" + destination + "»");
  }

  ~RemoteUpload() {
    if (handle_) libssh2_sftp_close(handle_);
    if (!published_) libssh2_sftp_unlink(sftp_, path_.c_str());
  }

  void write(std::string_view bytes, const std::atomic<bool>& cancel) {
    while (!bytes.empty()) {
      if (cancel) throw TransferCancelled();
      const auto count = libssh2_sftp_write(handle_, bytes.data(), bytes.size());
      if (count <= 0) throw SFTPError("Не удалось записать временный файл на сервере");
      bytes.remove_prefix(static_cast<std::size_t>(count));
    }
  }

  void publish(const std::string& destination, bool replace, long long expected_mtime,
               const std::atomic<bool>& cancel, long long expected_size = -1) {
    LIBSSH2_SFTP_ATTRIBUTES attrs{};
    bool exists = remote_file_info(sftp_, destination, attrs);
    check_target(destination, exists, attrs, replace, expected_mtime, expected_size);
    if (exists && (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS)) {
      LIBSSH2_SFTP_ATTRIBUTES mode{};
      mode.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
      mode.permissions = attrs.permissions & 0777;
      if (libssh2_sftp_fsetstat(handle_, &mode) != 0) {
        throw SFTPError("Не удалось сохранить права исходного файла");
      }
    }
    const int close_result = libssh2_sftp_close(handle_);
    handle_ = nullptr;
    if (close_result != 0) throw SFTPError("Сервер не подтвердил запись файла");

    attrs = {};
    exists = remote_file_info(sftp_, destination, attrs);
    check_target(destination, exists, attrs, replace, expected_mtime, expected_size);
    if (cancel) throw TransferCancelled();
    int rc = exists
        ? libssh2_sftp_posix_rename(sftp_, path_.c_str(), destination.c_str())
        : libssh2_sftp_rename_ex(sftp_, path_.c_str(), static_cast<unsigned>(path_.size()),
                                 destination.c_str(), static_cast<unsigned>(destination.size()), 0);
    if (exists && (rc == LIBSSH2_FX_OP_UNSUPPORTED ||
                   (rc == LIBSSH2_ERROR_SFTP_PROTOCOL &&
                    libssh2_sftp_last_error(sftp_) == LIBSSH2_FX_OP_UNSUPPORTED))) {
      if (cancel) throw TransferCancelled();
      rc = libssh2_sftp_rename_ex(sftp_, path_.c_str(), static_cast<unsigned>(path_.size()),
                                   destination.c_str(), static_cast<unsigned>(destination.size()),
                                   LIBSSH2_SFTP_RENAME_ATOMIC | LIBSSH2_SFTP_RENAME_OVERWRITE);
    }
    if (rc != 0) {
      if (!exists && !replace && remote_file_info(sftp_, destination, attrs)) {
        throw RemoteFileExists("Файл уже существует: " + destination);
      }
      throw SFTPError("Сервер не подтвердил замену файла «" + destination + "»");
    }
    published_ = true;
  }

 private:
  static void check_target(const std::string& path, bool exists, const LIBSSH2_SFTP_ATTRIBUTES& attrs,
                           bool replace, long long expected_mtime, long long expected_size) {
    if (expected_mtime >= 0 &&
        (!exists || !(attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ||
         static_cast<long long>(attrs.mtime) != expected_mtime ||
         (expected_size >= 0 && (!(attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ||
                                  static_cast<long long>(attrs.filesize) != expected_size)))) {
      throw RemoteFileChanged("Файл на сервере изменился или был удалён: " + path);
    }
    if (!exists) return;
    if (!replace) throw RemoteFileExists("Файл уже существует: " + path);
    if ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && !LIBSSH2_SFTP_S_ISREG(attrs.permissions)) {
      throw SFTPError("Назначение не является обычным файлом: " + path);
    }
  }

  LIBSSH2_SFTP* sftp_;
  std::string path_;
  LIBSSH2_SFTP_HANDLE* handle_ = nullptr;
  bool published_ = false;
};

class TransferProgress {
 public:
  TransferProgress(long long total, SFTPSession::ProgressCb callback)
      : total_(total), callback_(std::move(callback)) {}

  void advance(long long count) {
    sent_ += count;
    const auto now = std::chrono::steady_clock::now();
    if (callback_ && (sent_ >= total_ || now - last_ >= std::chrono::milliseconds(50))) {
      last_ = now;
      callback_(sent_, total_ > 0 ? total_ : sent_);
    }
  }

 private:
  long long total_;
  long long sent_ = 0;
  SFTPSession::ProgressCb callback_;
  std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();
};

}  // namespace

void SFTPSession::rename(const RemoteEntry& entry, const std::string& new_name) {
  if (new_name.empty() || new_name == "." || new_name == ".." ||
      new_name.find('/') != std::string::npos || new_name.find('\0') != std::string::npos) {
    throw SFTPError("Укажите новое имя без пути.");
  }
  if (new_name == entry.name) return;
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  const auto from = posix_join(remote_cwd, entry.name);
  const auto to = posix_join(remote_cwd, new_name);
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  if (!remote_file_info(sftp, to, attrs)) {
    const auto rc = libssh2_sftp_rename_ex(sftp, from.c_str(), static_cast<unsigned>(from.size()),
                                           to.c_str(), static_cast<unsigned>(to.size()), 0);
    if (rc == 0) return;
    if (libssh2_sftp_last_error(sftp) != LIBSSH2_FX_FILE_ALREADY_EXISTS && !remote_file_info(sftp, to, attrs)) {
      throw SFTPError("Не удалось переименовать «" + entry.name + "».");
    }
  }
  throw RemoteFileExists("Имя «" + new_name + "» уже занято в этой папке.");
}

bool SFTPSession::exists(const std::string& name) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  return remote_file_info(sftp, posix_join(remote_cwd, name), attrs);
}

void SFTPSession::upload(const std::filesystem::path& local, const std::string& remote_name, ProgressCb on_progress,
                         bool replace) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  const auto total = static_cast<long long>(std::filesystem::file_size(local));
  std::ifstream input(local, std::ios::binary);
  if (!input) throw SFTPError("Не удалось открыть локальный файл");
  auto path = posix_join(remote_cwd, remote_name);
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  if (!replace && remote_file_info(sftp, path, attrs)) throw RemoteFileExists("Файл уже существует: " + path);
  if (replace) path = destination_path(sftp, path);

  RemoteUpload temporary(sftp, path);
  TransferProgress progress(total, std::move(on_progress));
  long long sent = 0;
  char buffer[32768];
  while (input.read(buffer, sizeof(buffer)) || input.gcount() > 0) {
    const auto count = input.gcount();
    temporary.write({buffer, static_cast<std::size_t>(count)}, cancel_);
    sent += count;
    progress.advance(count);
  }
  if (input.bad() || !input.eof() || sent != total) throw SFTPError("Локальный файл изменился или не прочитан полностью");
  temporary.publish(path, replace, -1, cancel_);
}

void SFTPSession::download(const std::string& remote_name, const std::filesystem::path& local, long long size,
                           ProgressCb on_progress) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  const auto parent = local.parent_path();
  if (!parent.empty()) std::filesystem::create_directories(parent);
  const auto staging_dir = parent / (".fatty-" + new_uuid());
  const auto temporary = staging_dir / "download.part";
  if (!std::filesystem::create_directory(staging_dir)) throw SFTPError("Не удалось создать временную папку");

  LIBSSH2_SFTP_HANDLE* handle = nullptr;
  try {
    const auto remote = posix_join(remote_cwd, remote_name);
    handle = libssh2_sftp_open(sftp, remote.c_str(), LIBSSH2_FXF_READ, 0);
    if (!handle) throw SFTPError("Не удалось открыть «" + remote + "»");
    LIBSSH2_SFTP_ATTRIBUTES attrs{};
    if (libssh2_sftp_fstat(handle, &attrs) != 0 || !(attrs.flags & LIBSSH2_SFTP_ATTR_SIZE)) {
      throw SFTPError("Не удалось проверить размер файла на сервере");
    }
    const auto expected = static_cast<long long>(attrs.filesize);
    TransferProgress progress(expected > 0 ? expected : size, std::move(on_progress));
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) throw SFTPError("Не удалось открыть временный файл для скачивания");
    long long received = 0;
    char buffer[32768];
    while (true) {
      if (cancel_) throw TransferCancelled();
      const auto count = libssh2_sftp_read(handle, buffer, sizeof(buffer));
      if (count == 0) break;
      if (count < 0) throw SFTPError("Не удалось прочитать файл с сервера");
      output.write(buffer, static_cast<std::streamsize>(count));
      if (!output) throw SFTPError("Не удалось записать скачанные данные");
      received += count;
      progress.advance(count);
    }
    output.close();
    if (!output || received != expected) throw SFTPError("Скачанный файл записан не полностью");
    const int close_result = libssh2_sftp_close(handle);
    handle = nullptr;
    if (close_result != 0) throw SFTPError("Сервер не подтвердил завершение скачивания");
    if (cancel_) throw TransferCancelled();
    std::filesystem::rename(temporary, local);
  } catch (...) {
    if (handle) libssh2_sftp_close(handle);
    std::error_code ec;
    std::filesystem::remove(temporary, ec);
    std::filesystem::remove(staging_dir, ec);
    throw;
  }
  std::error_code ec;
  std::filesystem::remove(staging_dir, ec);
}

SFTPSession::FileStat SFTPSession::stat_name(const std::string& remote_name) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  const auto path = posix_join(remote_cwd, remote_name);
  if (libssh2_sftp_stat(sftp, path.c_str(), &attrs) != 0) {
    throw SFTPError("Не удалось получить сведения о «" + remote_name + "»");
  }
  FileStat st;
  st.size = (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<long long>(attrs.filesize) : 0;
  st.mtime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<long long>(attrs.mtime) : 0;
  st.is_dir = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
  return st;
}

SFTPSession::FileBytes SFTPSession::read_file(const std::string& remote_name, long long known_size,
                                              ProgressCb on_progress) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  const auto path = posix_join(remote_cwd, remote_name);
  LIBSSH2_SFTP_ATTRIBUTES attrs{};
  if (libssh2_sftp_stat(sftp, path.c_str(), &attrs) != 0) {
    throw SFTPError("Не удалось открыть «" + remote_name + "»");
  }
  FileBytes out;
  out.size = (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<long long>(attrs.filesize) : 0;
  out.mtime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<long long>(attrs.mtime) : 0;
  if ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions)) {
    throw SFTPError("Это папка, а не файл");
  }
  const long long total = known_size >= 0 ? known_size : out.size;
  if (total > static_cast<long long>(kRemoteTextMaxBytes) || out.size > static_cast<long long>(kRemoteTextMaxBytes)) {
    throw SFTPError("Файл слишком большой для встроенного редактора");
  }
  auto* handle = libssh2_sftp_open(sftp, path.c_str(), LIBSSH2_FXF_READ, 0);
  if (!handle) throw SFTPError("Не удалось открыть «" + remote_name + "»");
  try {
    if (out.size > 0) out.data.reserve(static_cast<std::size_t>(out.size));
    char buf[32768];
    long long sent = 0;
    auto last = std::chrono::steady_clock::now();
    while (true) {
      if (cancel_) throw TransferCancelled();
      const auto n = libssh2_sftp_read(handle, buf, sizeof(buf));
      if (n == 0) break;
      if (n < 0) throw SFTPError("Не удалось прочитать «" + remote_name + "»");
      if (out.data.size() + static_cast<std::size_t>(n) > kRemoteTextMaxBytes) {
        throw SFTPError("Файл слишком большой для встроенного редактора");
      }
      out.data.append(buf, static_cast<std::size_t>(n));
      sent += n;
      const auto now = std::chrono::steady_clock::now();
      if (on_progress && (now - last >= std::chrono::milliseconds(50) || (total > 0 && sent >= total))) {
        last = now;
        on_progress(sent, total > 0 ? total : sent);
      }
    }
    out.size = static_cast<long long>(out.data.size());
  } catch (...) {
    libssh2_sftp_close(handle);
    throw;
  }
  libssh2_sftp_close(handle);
  return out;
}

void SFTPSession::write_file(const std::string& remote_name, std::string_view data, long long expected_mtime,
                             ProgressCb on_progress, long long expected_size) {
  std::lock_guard lock(mutex_);
  auto* sftp = static_cast<LIBSSH2_SFTP*>(sftp_);
  if (!sftp) throw SFTPError("SFTP-сессия закрыта");
  const auto path = destination_path(sftp, posix_join(remote_cwd, remote_name));
  RemoteUpload temporary(sftp, path);
  TransferProgress progress(static_cast<long long>(data.size()), std::move(on_progress));
  while (!data.empty()) {
    const auto chunk = data.substr(0, 32768);
    temporary.write(chunk, cancel_);
    progress.advance(static_cast<long long>(chunk.size()));
    data.remove_prefix(chunk.size());
  }
  temporary.publish(path, true, expected_mtime, cancel_, expected_size);
}

}  // namespace fatty
