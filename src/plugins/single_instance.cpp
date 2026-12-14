#include <chupa/plugins.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif !defined(CHUPA_ANDROID)
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace chupa::plugins {
namespace {

#if !defined(CHUPA_ANDROID)
std::uint64_t fnv1a(std::string_view value) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const unsigned char byte : value) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  return hash;
}

#if !defined(_WIN32)
std::string hash_suffix(std::string_view app_id) {
  std::array<char, 17> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "%016llx",
                static_cast<unsigned long long>(fnv1a(app_id)));
  return std::string(buffer.data());
}
#endif

#if !defined(_WIN32) && !defined(CHUPA_ANDROID)
bool write_full(int fd, const void* data, std::size_t size) {
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  std::size_t written = 0;
  while (written < size) {
    const ssize_t count = ::write(fd, bytes + written, size - written);
    if (count <= 0) {
      return false;
    }
    written += static_cast<std::size_t>(count);
  }
  return true;
}
#endif

std::vector<std::uint8_t> encode_args(const std::vector<std::string>& args) {
  std::vector<std::uint8_t> message;
  const auto append_u32 = [&message](std::uint32_t value) {
    message.push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
    message.push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
    message.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    message.push_back(static_cast<std::uint8_t>(value & 0xff));
  };
  append_u32(static_cast<std::uint32_t>(args.size()));
  for (const std::string& arg : args) {
    append_u32(static_cast<std::uint32_t>(arg.size()));
    message.insert(message.end(), arg.begin(), arg.end());
  }
  return message;
}


#endif
}  // namespace

struct SingleInstanceGuard::Impl {
  std::string app_id;
  std::vector<std::string> args;
  bool primary = false;

  std::mutex callback_mutex;
  std::function<void(std::vector<std::string>)> callback;
  std::optional<std::vector<std::string>> pending;

#if defined(_WIN32)
  HANDLE mutex = nullptr;
  HANDLE pipe = INVALID_HANDLE_VALUE;
  std::wstring pipe_name;
  std::wstring mutex_name;
  std::thread listener;
  std::atomic<bool> stop{false};
  std::mutex pipe_mutex;
#elif defined(CHUPA_ANDROID)
  // Android has no cross-process single-instance primitive in this backend.
#else
  int lock_fd = -1;
  int listen_fd = -1;
  std::string lock_path;
  std::string socket_path;
  std::thread listener;
  std::atomic<bool> stop{false};
#endif

  Impl(std::string id, std::vector<std::string> arguments)
      : app_id(std::move(id)), args(std::move(arguments)) {
    if (app_id.empty()) {
      app_id = "chupa-app";
    }
#if defined(CHUPA_ANDROID)
    primary = true;
#elif defined(_WIN32)
    acquire_windows();
#else
    acquire_posix();
#endif
  }

  ~Impl() {
#if defined(_WIN32)
    stop.store(true, std::memory_order_release);
    if (pipe != INVALID_HANDLE_VALUE) {
      CancelIoEx(pipe, nullptr);
      CloseHandle(pipe);
      pipe = INVALID_HANDLE_VALUE;
    }
    if (listener.joinable()) {
      listener.join();
    }
    if (mutex != nullptr) {
      CloseHandle(mutex);
      mutex = nullptr;
    }
#elif !defined(CHUPA_ANDROID)
    stop.store(true, std::memory_order_release);
    if (listener.joinable()) {
      listener.join();
    }
    if (listen_fd >= 0) {
      ::close(listen_fd);
      listen_fd = -1;
    }
    if (lock_fd >= 0) {
      ::flock(lock_fd, LOCK_UN);
      ::close(lock_fd);
      lock_fd = -1;
    }
    if (primary && !socket_path.empty()) {
      ::unlink(socket_path.c_str());
    }
    if (primary && !lock_path.empty()) {
      ::unlink(lock_path.c_str());
    }
#endif
  }

  void set_callback(std::function<void(std::vector<std::string>)> new_callback) {
    std::optional<std::vector<std::string>> flush;
    {
      std::lock_guard<std::mutex> lock(callback_mutex);
      callback = std::move(new_callback);
      if (pending.has_value()) {
        flush = std::move(pending);
        pending.reset();
      }
    }
    if (flush.has_value() && callback) {
      callback(std::move(*flush));
    }
  }

  void deliver(std::vector<std::string> forwarded) {
    std::function<void(std::vector<std::string>)> target;
    {
      std::lock_guard<std::mutex> lock(callback_mutex);
      if (!callback) {
        pending = std::move(forwarded);
        return;
      }
      target = callback;
    }
    target(std::move(forwarded));
  }

#if defined(_WIN32)
  void acquire_windows() {
    const std::wstring suffix = std::to_wstring(fnv1a(app_id));
    mutex_name = L"Local\\ChupaSingleInstance-" + suffix;
    pipe_name = L"\\\\.\\pipe\\ChupaSingleInstance-" + suffix;
    mutex = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    if (mutex == nullptr) {
      primary = false;
      return;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
      CloseHandle(mutex);
      mutex = nullptr;
      primary = false;
      forward_windows();
      return;
    }
    primary = true;
    listener = std::thread([this] { listen_windows(); });
  }

  static bool read_full(HANDLE handle, void* data, DWORD size) {
    auto* bytes = static_cast<std::uint8_t*>(data);
    DWORD offset = 0;
    while (offset < size) {
      DWORD read = 0;
      if (!ReadFile(handle, bytes + offset, size - offset, &read, nullptr) || read == 0) {
        return false;
      }
      offset += read;
    }
    return true;
  }

  static bool write_full(HANDLE handle, const void* data, DWORD size) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    DWORD offset = 0;
    while (offset < size) {
      DWORD written = 0;
      if (!WriteFile(handle, bytes + offset, size - offset, &written, nullptr) ||
          written == 0) {
        return false;
      }
      offset += written;
    }
    return true;
  }

  static std::optional<std::vector<std::string>> read_windows_message(HANDLE handle) {
    std::uint32_t count = 0;
    if (!read_full(handle, &count, sizeof(count))) {
      return std::nullopt;
    }
    count = ((count & 0x000000ffU) << 24) | ((count & 0x0000ff00U) << 8) |
            ((count & 0x00ff0000U) >> 8) | ((count & 0xff000000U) >> 24);
    if (count > 4096) {
      return std::nullopt;
    }
    std::vector<std::string> result;
    result.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
      std::uint32_t length = 0;
      if (!read_full(handle, &length, sizeof(length))) {
        return std::nullopt;
      }
      length = ((length & 0x000000ffU) << 24) | ((length & 0x0000ff00U) << 8) |
               ((length & 0x00ff0000U) >> 8) | ((length & 0xff000000U) >> 24);
      if (length > 16 * 1024 * 1024) {
        return std::nullopt;
      }
      std::string arg(length, '\0');
      if (length > 0 && !read_full(handle, arg.data(), length)) {
        return std::nullopt;
      }
      result.push_back(std::move(arg));
    }
    return result;
  }

  void listen_windows() {
    while (!stop.load(std::memory_order_acquire)) {
      HANDLE current = CreateNamedPipeW(
          pipe_name.c_str(), PIPE_ACCESS_INBOUND,
          PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
          PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, nullptr);
      if (current == INVALID_HANDLE_VALUE) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(pipe_mutex);
        pipe = current;
      }
      const BOOL connected = ConnectNamedPipe(current, nullptr);
      if (!connected && GetLastError() != ERROR_PIPE_CONNECTED) {
        std::lock_guard<std::mutex> lock(pipe_mutex);
        if (pipe == current) {
          pipe = INVALID_HANDLE_VALUE;
        }
        CloseHandle(current);
        continue;
      }
      if (auto forwarded = read_windows_message(current); forwarded.has_value()) {
        deliver(std::move(*forwarded));
      }
      DisconnectNamedPipe(current);
      {
        std::lock_guard<std::mutex> lock(pipe_mutex);
        if (pipe == current) {
          pipe = INVALID_HANDLE_VALUE;
        }
      }
      CloseHandle(current);
    }
  }

  void forward_windows() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      HANDLE handle = CreateFileW(pipe_name.c_str(), GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
      if (handle != INVALID_HANDLE_VALUE) {
        const std::vector<std::uint8_t> message = encode_args(args);
        write_full(handle, message.data(), static_cast<DWORD>(message.size()));
        CloseHandle(handle);
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
#elif !defined(CHUPA_ANDROID)
  void acquire_posix() {
    std::filesystem::path directory;
    if (const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        runtime != nullptr && *runtime != '\0') {
      directory = runtime;
    } else {
      std::error_code error;
      directory = std::filesystem::temp_directory_path(error);
      if (error) {
        directory = "/tmp";
      }
    }
    const std::string suffix = hash_suffix(app_id);
    std::error_code error;
    directory /= "chupa-single-instance";
    std::filesystem::create_directories(directory, error);
    std::filesystem::permissions(directory,
                                 std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, error);

    std::filesystem::path lock_file = directory / ("chupa-" + suffix + ".lock");
    std::filesystem::path socket_file = directory / ("chupa-" + suffix + ".sock");
    if (socket_file.string().size() >= sizeof(sockaddr_un{}.sun_path) - 1) {
      lock_file = std::filesystem::path("/tmp") / ("chupa-" + suffix + ".lock");
      socket_file = std::filesystem::path("/tmp") / ("chupa-" + suffix + ".sock");
    }
    lock_path = lock_file.string();
    socket_path = socket_file.string();

    lock_fd = ::open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock_fd < 0) {
      primary = false;
      return;
    }
    if (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
      ::close(lock_fd);
      lock_fd = -1;
      primary = false;
      forward_posix();
      return;
    }
    primary = true;

    ::unlink(socket_path.c_str());
    listen_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd < 0) {
      return;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path.c_str());
    if (::bind(listen_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(listen_fd, 8) != 0) {
      ::close(listen_fd);
      listen_fd = -1;
      return;
    }
    listener = std::thread([this] { listen_posix(); });
  }

  static bool read_full(int fd, void* data, std::size_t size) {
    auto* bytes = static_cast<std::uint8_t*>(data);
    std::size_t offset = 0;
    while (offset < size) {
      const ssize_t count = ::read(fd, bytes + offset, size - offset);
      if (count <= 0) {
        return false;
      }
      offset += static_cast<std::size_t>(count);
    }
    return true;
  }

  static std::optional<std::vector<std::string>> read_posix_message(int fd) {
    std::uint32_t count = 0;
    if (!read_full(fd, &count, sizeof(count))) {
      return std::nullopt;
    }
    count = ((count & 0x000000ffU) << 24) | ((count & 0x0000ff00U) << 8) |
            ((count & 0x00ff0000U) >> 8) | ((count & 0xff000000U) >> 24);
    if (count > 4096) {
      return std::nullopt;
    }
    std::vector<std::string> result;
    result.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
      std::uint32_t length = 0;
      if (!read_full(fd, &length, sizeof(length))) {
        return std::nullopt;
      }
      length = ((length & 0x000000ffU) << 24) | ((length & 0x0000ff00U) << 8) |
               ((length & 0x00ff0000U) >> 8) | ((length & 0xff000000U) >> 24);
      if (length > 16 * 1024 * 1024) {
        return std::nullopt;
      }
      std::string arg(length, '\0');
      if (length > 0 && !read_full(fd, arg.data(), length)) {
        return std::nullopt;
      }
      result.push_back(std::move(arg));
    }
    return result;
  }

  void listen_posix() {
    while (!stop.load(std::memory_order_acquire)) {
      pollfd descriptor{listen_fd, POLLIN, 0};
      const int ready = ::poll(&descriptor, 1, 100);
      if (ready <= 0 || (descriptor.revents & POLLIN) == 0) {
        continue;
      }
      const int client = ::accept(listen_fd, nullptr, nullptr);
      if (client < 0) {
        continue;
      }
      if (auto forwarded = read_posix_message(client); forwarded.has_value()) {
        deliver(std::move(*forwarded));
      }
      ::close(client);
    }
  }

  void forward_posix() {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
      return;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path.c_str());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    bool connected = false;
    while (std::chrono::steady_clock::now() < deadline) {
      if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        connected = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (connected) {
      const std::vector<std::uint8_t> message = encode_args(args);
      write_full(fd, message.data(), message.size());
    }
    ::close(fd);
  }
#endif
};

SingleInstanceGuard::SingleInstanceGuard(std::string app_id,
                                         std::vector<std::string> args)
    : impl_(std::make_unique<Impl>(std::move(app_id), std::move(args))) {}

SingleInstanceGuard::~SingleInstanceGuard() = default;

bool SingleInstanceGuard::is_primary() const noexcept {
  return impl_ != nullptr && impl_->primary;
}

void SingleInstanceGuard::set_callback(
    std::function<void(std::vector<std::string>)> callback) {
  if (impl_ != nullptr) {
    impl_->set_callback(std::move(callback));
  }
}

}  // namespace chupa::plugins
