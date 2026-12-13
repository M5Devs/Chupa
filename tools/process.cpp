#include "process.hpp"

#include <chrono>
#include <cstddef>
#include <cstring>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace chupa::process {
namespace {

#ifdef _WIN32

std::string quote_windows_arg(std::string_view arg) {
  if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) {
    return std::string(arg);
  }

  std::string out;
  out.push_back('"');
  for (std::size_t i = 0; i < arg.size();) {
    std::size_t backslashes = 0;
    while (i < arg.size() && arg[i] == '\\') {
      ++i;
      ++backslashes;
    }
    if (i == arg.size()) {
      out.append(backslashes * 2, '\\');
      break;
    }
    if (arg[i] == '"') {
      out.append(backslashes * 2 + 1, '\\');
      out.push_back('"');
    } else {
      out.append(backslashes, '\\');
      out.push_back(arg[i]);
    }
    ++i;
  }
  out.push_back('"');
  return out;
}

std::string build_windows_command_line(const std::vector<std::string>& argv) {
  std::string command_line;
  for (std::size_t i = 0; i < argv.size(); ++i) {
    if (i != 0) {
      command_line.push_back(' ');
    }
    command_line += quote_windows_arg(argv[i]);
  }
  return command_line;
}

#else

bool write_all(int fd, const void* data, std::size_t size) {
  const char* bytes = static_cast<const char*>(data);
  while (size > 0) {
    const ssize_t written = ::write(fd, bytes, size);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (written == 0) {
      return false;
    }
    bytes += written;
    size -= static_cast<std::size_t>(written);
  }
  return true;
}

#endif

}  // namespace

struct ChildProcess::Impl {
#ifdef _WIN32
  HANDLE process = nullptr;
  HANDLE job = nullptr;
  DWORD pid = 0;

  ~Impl() {
    if (process != nullptr) {
      (void)CloseHandle(process);
    }
    if (job != nullptr) {
      (void)CloseHandle(job);
    }
  }
#else
  int pid = -1;
#endif
  bool has_exit = false;
  int exit_code = -1;
};

ChildProcess::ChildProcess() : impl_(std::make_unique<Impl>()) {}
ChildProcess::ChildProcess(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ChildProcess::~ChildProcess() {
  if (!impl_) {
    return;
  }
  if (impl_->has_exit) {
    return;
  }
#ifdef _WIN32
  if (impl_->process == nullptr) {
    return;
  }
#else
  if (impl_->pid <= 0) {
    return;
  }
#endif
  terminate();
  int code = 0;
  if (!wait_for(2000, code)) {
    kill();
    wait();
  }
}

#ifdef _WIN32

std::unique_ptr<ChildProcess> ChildProcess::spawn(
    const std::vector<std::string>& argv, const SpawnOptions& options,
    std::string& error) {
  if (argv.empty()) {
    error = "cannot spawn an empty command";
    return nullptr;
  }

  std::string command_line;
  if (argv.size() == 3 && argv[0] == "cmd.exe" && argv[1] == "/C") {
    // cmd.exe parses its /C payload itself; escaping it as a normal argv
    // would turn embedded quotes into literal backslash-quote sequences.
    command_line = "cmd.exe /S /C \"" + argv[2] + "\"";
  } else {
    command_line = build_windows_command_line(argv);
  }
  STARTUPINFOA startup{};
  startup.cb = static_cast<DWORD>(sizeof(startup));

  HANDLE null_handle = INVALID_HANDLE_VALUE;
  BOOL inherit_handles = FALSE;
  if (options.inherit_io) {
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    inherit_handles = TRUE;
  } else {
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = static_cast<DWORD>(sizeof(attributes));
    attributes.bInheritHandle = TRUE;
    null_handle = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                              OPEN_EXISTING, 0, nullptr);
    if (null_handle == INVALID_HANDLE_VALUE) {
      error = "cannot open NUL device (error " +
              std::to_string(GetLastError()) + ")";
      return nullptr;
    }
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = null_handle;
    startup.hStdOutput = null_handle;
    startup.hStdError = null_handle;
    inherit_handles = TRUE;
  }

  PROCESS_INFORMATION information{};
  const char* working_directory =
      options.working_directory.empty() ? nullptr
                                        : options.working_directory.c_str();
  const BOOL created =
      CreateProcessA(nullptr, command_line.data(), nullptr, nullptr,
                     inherit_handles, CREATE_NEW_PROCESS_GROUP, nullptr,
                     working_directory, &startup, &information);
  const DWORD create_error = GetLastError();
  if (null_handle != INVALID_HANDLE_VALUE) {
    (void)CloseHandle(null_handle);
  }
  if (!created) {
    error = "cannot start '" + argv.front() + "' (error " +
            std::to_string(create_error) + ")";
    return nullptr;
  }

  (void)CloseHandle(information.hThread);

  HANDLE job = CreateJobObjectA(nullptr, nullptr);
  if (job != nullptr) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(
            job, JobObjectExtendedLimitInformation, &limits,
            static_cast<DWORD>(sizeof(limits))) ||
        !AssignProcessToJobObject(job, information.hProcess)) {
      (void)CloseHandle(job);
      job = nullptr;
    }
  }

  auto impl = std::make_unique<Impl>();
  impl->process = information.hProcess;
  impl->job = job;
  impl->pid = information.dwProcessId;
  return std::unique_ptr<ChildProcess>(new ChildProcess(std::move(impl)));
}

int ChildProcess::wait() {
  if (!impl_) {
    return -1;
  }
  if (impl_->has_exit) {
    return impl_->exit_code;
  }
  if (impl_->process == nullptr) {
    return -1;
  }
  const DWORD result = WaitForSingleObject(impl_->process, INFINITE);
  if (result != WAIT_OBJECT_0) {
    return -1;
  }
  DWORD code = 0;
  if (!GetExitCodeProcess(impl_->process, &code)) {
    return -1;
  }
  (void)CloseHandle(impl_->process);
  impl_->process = nullptr;
  impl_->has_exit = true;
  impl_->exit_code = static_cast<int>(code);
  return impl_->exit_code;
}

bool ChildProcess::wait_for(int timeout_ms, int& exit_code) {
  if (!impl_) {
    return false;
  }
  if (impl_->has_exit) {
    exit_code = impl_->exit_code;
    return true;
  }
  if (impl_->process == nullptr) {
    return false;
  }
  const DWORD timeout =
      timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms);
  const DWORD result = WaitForSingleObject(impl_->process, timeout);
  if (result == WAIT_TIMEOUT) {
    return false;
  }
  if (result != WAIT_OBJECT_0) {
    return false;
  }
  DWORD code = 0;
  if (!GetExitCodeProcess(impl_->process, &code)) {
    return false;
  }
  (void)CloseHandle(impl_->process);
  impl_->process = nullptr;
  impl_->has_exit = true;
  impl_->exit_code = static_cast<int>(code);
  exit_code = impl_->exit_code;
  return true;
}

bool ChildProcess::running() {
  if (!impl_ || impl_->has_exit || impl_->process == nullptr) {
    return false;
  }
  const DWORD result = WaitForSingleObject(impl_->process, 0);
  if (result == WAIT_TIMEOUT) {
    return true;
  }
  if (result != WAIT_OBJECT_0) {
    return false;
  }
  DWORD code = 0;
  if (GetExitCodeProcess(impl_->process, &code)) {
    impl_->exit_code = static_cast<int>(code);
  }
  (void)CloseHandle(impl_->process);
  impl_->process = nullptr;
  impl_->has_exit = true;
  return false;
}

void ChildProcess::terminate() {
  if (!impl_ || impl_->process == nullptr || impl_->has_exit) {
    return;
  }
  if (impl_->job != nullptr) {
    (void)TerminateJobObject(impl_->job, 1);
  } else {
    (void)TerminateProcess(impl_->process, 1);
  }
}

void ChildProcess::kill() { terminate(); }

int ChildProcess::id() const {
  if (!impl_) {
    return -1;
  }
  return static_cast<int>(impl_->pid);
}

#else

std::unique_ptr<ChildProcess> ChildProcess::spawn(
    const std::vector<std::string>& argv, const SpawnOptions& options,
    std::string& error) {
  if (argv.empty()) {
    error = "cannot spawn an empty command";
    return nullptr;
  }

  int pipe_fds[2] = {-1, -1};
  if (::pipe(pipe_fds) != 0) {
    error = std::string("cannot create pipe: ") + std::strerror(errno);
    return nullptr;
  }
  (void)::fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
  (void)::fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);

  const pid_t pid = ::fork();
  if (pid < 0) {
    error = std::string("cannot fork: ") + std::strerror(errno);
    (void)::close(pipe_fds[0]);
    (void)::close(pipe_fds[1]);
    return nullptr;
  }

  if (pid == 0) {
    (void)::close(pipe_fds[0]);
    (void)::setpgid(0, 0);

    if (!options.working_directory.empty() &&
        ::chdir(options.working_directory.c_str()) != 0) {
      const int child_error = errno;
      (void)write_all(pipe_fds[1], &child_error, sizeof(child_error));
      _exit(127);
    }

    if (!options.inherit_io) {
      const int null_fd = ::open("/dev/null", O_RDWR);
      if (null_fd >= 0) {
        (void)::dup2(null_fd, STDIN_FILENO);
        (void)::dup2(null_fd, STDOUT_FILENO);
        (void)::dup2(null_fd, STDERR_FILENO);
        if (null_fd > STDERR_FILENO) {
          (void)::close(null_fd);
        }
      }
    }

    std::vector<char*> arguments;
    arguments.reserve(argv.size() + 1);
    for (const std::string& argument : argv) {
      arguments.push_back(const_cast<char*>(argument.c_str()));
    }
    arguments.push_back(nullptr);

    ::execvp(arguments[0], arguments.data());
    const int child_error = errno;
    (void)write_all(pipe_fds[1], &child_error, sizeof(child_error));
    _exit(127);
  }

  (void)::close(pipe_fds[1]);

  int child_error = 0;
  ssize_t read_result = 0;
  do {
    read_result = ::read(pipe_fds[0], &child_error, sizeof(child_error));
  } while (read_result < 0 && errno == EINTR);
  (void)::close(pipe_fds[0]);

  if (read_result == static_cast<ssize_t>(sizeof(child_error))) {
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    error = std::string("cannot execute '") + argv.front() +
            "': " + std::strerror(child_error);
    return nullptr;
  }
  if (read_result < 0) {
    error = std::string("cannot read exec status: ") + std::strerror(errno);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return nullptr;
  }

  (void)::setpgid(pid, pid);

  auto impl = std::make_unique<Impl>();
  impl->pid = static_cast<int>(pid);
  return std::unique_ptr<ChildProcess>(new ChildProcess(std::move(impl)));
}

int ChildProcess::wait() {
  if (!impl_) {
    return -1;
  }
  if (impl_->has_exit) {
    return impl_->exit_code;
  }
  if (impl_->pid <= 0) {
    return -1;
  }

  int status = 0;
  pid_t result = -1;
  do {
    result = ::waitpid(impl_->pid, &status, 0);
  } while (result < 0 && errno == EINTR);

  impl_->pid = -1;
  impl_->has_exit = true;
  if (result < 0) {
    impl_->exit_code = -1;
  } else if (WIFEXITED(status)) {
    impl_->exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    impl_->exit_code = 128 + WTERMSIG(status);
  } else {
    impl_->exit_code = -1;
  }
  return impl_->exit_code;
}

bool ChildProcess::wait_for(int timeout_ms, int& exit_code) {
  if (!impl_) {
    return false;
  }
  if (impl_->has_exit) {
    exit_code = impl_->exit_code;
    return true;
  }
  if (impl_->pid <= 0) {
    return false;
  }

  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
  for (;;) {
    int status = 0;
    const pid_t result = ::waitpid(impl_->pid, &status, WNOHANG);
    if (result == 0) {
      if (timeout_ms >= 0 && std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      continue;
    }
    if (result < 0 && errno == EINTR) {
      continue;
    }

    impl_->pid = -1;
    impl_->has_exit = true;
    if (result < 0) {
      impl_->exit_code = -1;
    } else if (WIFEXITED(status)) {
      impl_->exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      impl_->exit_code = 128 + WTERMSIG(status);
    } else {
      impl_->exit_code = -1;
    }
    exit_code = impl_->exit_code;
    return true;
  }
}

bool ChildProcess::running() {
  if (!impl_ || impl_->has_exit || impl_->pid <= 0) {
    return false;
  }

  int status = 0;
  const pid_t result = ::waitpid(impl_->pid, &status, WNOHANG);
  if (result == 0) {
    return true;
  }
  if (result < 0 && errno == EINTR) {
    return true;
  }

  impl_->pid = -1;
  impl_->has_exit = true;
  if (result < 0) {
    impl_->exit_code = -1;
  } else if (WIFEXITED(status)) {
    impl_->exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    impl_->exit_code = 128 + WTERMSIG(status);
  } else {
    impl_->exit_code = -1;
  }
  return false;
}

void ChildProcess::terminate() {
  if (!impl_ || impl_->pid <= 0 || impl_->has_exit) {
    return;
  }
  if (::kill(-impl_->pid, SIGTERM) != 0) {
    (void)::kill(impl_->pid, SIGTERM);
  }
}

void ChildProcess::kill() {
  if (!impl_ || impl_->pid <= 0 || impl_->has_exit) {
    return;
  }
  if (::kill(-impl_->pid, SIGKILL) != 0) {
    (void)::kill(impl_->pid, SIGKILL);
  }
}

int ChildProcess::id() const { return impl_ ? impl_->pid : -1; }

#endif

std::vector<std::string> shell_argv(std::string_view command) {
#ifdef _WIN32
  return {"cmd.exe", "/C", std::string(command)};
#else
  return {"/bin/sh", "-c", std::string(command)};
#endif
}

int run(const std::vector<std::string>& argv, const SpawnOptions& options,
        std::string& error) {
  std::unique_ptr<ChildProcess> child = ChildProcess::spawn(argv, options, error);
  if (!child) {
    return -1;
  }
  return child->wait();
}

int run_shell(std::string_view command, const SpawnOptions& options,
              std::string& error) {
  return run(shell_argv(command), options, error);
}

}  // namespace chupa::process
