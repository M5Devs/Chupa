#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace chupa::process {

struct SpawnOptions {
  std::string working_directory;
  bool inherit_io = true;
};

// Owns a child process. The destructor terminates a still-running child.
class ChildProcess {
 public:
  ChildProcess();
  ~ChildProcess();

  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
  ChildProcess(ChildProcess&&) = delete;
  ChildProcess& operator=(ChildProcess&&) = delete;

  static std::unique_ptr<ChildProcess> spawn(
      const std::vector<std::string>& argv, const SpawnOptions& options,
      std::string& error);

  // Blocks until the child exits. Returns the exit code, or -1 on error.
  int wait();

  // Waits up to timeout_ms. Returns true when the child has exited.
  bool wait_for(int timeout_ms, int& exit_code);

  // True while the child is still running. May reap a finished child.
  bool running();

  // Asks the child (and its process group on POSIX) to stop.
  void terminate();

  // Forcefully stops the child.
  void kill();

  int id() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  explicit ChildProcess(std::unique_ptr<Impl> impl);
};

// Runs a command in the foreground and returns its exit code.
int run(const std::vector<std::string>& argv, const SpawnOptions& options,
        std::string& error);

// Runs a shell command in the foreground and returns its exit code.
int run_shell(std::string_view command, const SpawnOptions& options,
              std::string& error);

// Returns the platform shell argv for a command string.
std::vector<std::string> shell_argv(std::string_view command);

}  // namespace chupa::process
