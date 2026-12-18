#pragma once

#include "core/store.hpp"
#include "net/ssh_session.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace fatty {

class SFTPError : public SSHError {
 public:
  using SSHError::SSHError;
};

class TransferCancelled : public SFTPError {
 public:
  TransferCancelled() : SFTPError("Передача прервана") {}
};

class RemoteFileExists : public SFTPError {
 public:
  using SFTPError::SFTPError;
};

class RemoteFileChanged : public SFTPError {
 public:
  using SFTPError::SFTPError;
};

struct RemoteEntry {
  std::string name;
  std::string path;
  bool is_dir = false;
  long long size = 0;
  long long mtime = 0;
  bool is_link = false;
  std::string kind_label() const;
};

std::string format_size(long long n);
std::string format_mtime(long long ts);
std::string guess_start_path(const std::vector<Command>& commands);

class SFTPSession {
 public:
  using ProgressCb = std::function<void(long long sent, long long total)>;

  SFTPSession();
  ~SFTPSession();

  void connect(const Server& server, const std::string& start_path = ".");
  void close();
  void cancel_transfer();
  bool connection_lost() const;
  void prepare_transfer() { cancel_ = false; }
  std::vector<RemoteEntry> listdir();
  void enter(const std::string& path);
  void go_up();
  void mkdir(const std::string& name);
  void remove(const RemoteEntry& entry);
  void rename(const RemoteEntry& entry, const std::string& new_name);
  bool exists(const std::string& name);
  void upload(const std::filesystem::path& local, const std::string& remote_name, ProgressCb on_progress,
              bool replace = true);
  void download(const std::string& remote_name, const std::filesystem::path& local, long long size,
                ProgressCb on_progress);

  struct FileStat {
    long long size = 0;
    long long mtime = 0;
    bool is_dir = false;
  };
  struct FileBytes {
    std::string data;
    long long size = 0;
    long long mtime = 0;
  };

  FileStat stat_name(const std::string& remote_name);
  /// Читает файл целиком в память (для встроенного редактора).
  FileBytes read_file(const std::string& remote_name, long long known_size = -1, ProgressCb on_progress = {});
  /// Записывает через временный файл. Если expected_mtime >= 0, проверяет версию перед заменой.
  void write_file(const std::string& remote_name, std::string_view data, long long expected_mtime = -1,
                  ProgressCb on_progress = {}, long long expected_size = -1);

  std::string remote_cwd;

 private:
  void chdir(const std::string& path);

  std::mutex mutex_;
  std::atomic<bool> cancel_{false};
  void* raw_ = nullptr;
  void* sftp_ = nullptr;  // LIBSSH2_SFTP*
};

}  // namespace fatty
