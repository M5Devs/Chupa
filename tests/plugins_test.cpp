#include <chupa/app.hpp>
#include <chupa/plugins.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <stdlib.h>
#define CHUPA_SET_ENV(name, value, overwrite) _putenv_s(name, value)
#else
#define CHUPA_SET_ENV(name, value, overwrite) setenv(name, value, overwrite)
#endif

namespace {

constexpr char kPluginHtml[] = R"HTML(<!doctype html>
<html><body><script>
(async function () {
  try {
    var pong = await window.chupa.invoke("plugin:test|ping", []);
    window.chupa.postMessage("plugin:" + pong);
    await window.chupa.invoke("plugin:clipboard|write_text", ["hello chupa"]);
    var text = await window.chupa.invoke("plugin:clipboard|read_text", []);
    window.chupa.postMessage("clipboard:" + text);
  } catch (error) {
    window.chupa.postMessage("plugin_error:" + error.message);
  }
})();
</script></body></html>)HTML";

constexpr char kDialogHtml[] = R"HTML(<!doctype html>
<html><body><script>
(async function () {
  try {
    await window.chupa.invoke("plugin:dialog|open_file", [{ title: "Must not open" }]);
    window.chupa.postMessage("dialog_allowed");
  } catch (error) {
    window.chupa.postMessage("dialog_denied:" + error.message);
  }
})();
</script></body></html>)HTML";

struct LifecycleState {
  std::atomic<int> registered{0};
  std::atomic<int> shutdown{0};
};

class TestPlugin final : public chupa::Plugin {
 public:
  explicit TestPlugin(std::shared_ptr<LifecycleState> state)
      : state_(std::move(state)) {}

  std::string_view name() const override { return "test"; }

  void on_register(chupa::App& app) override {
    state_->registered.fetch_add(1);
    app.bind("plugin:test|ping", []() { return std::string("pong"); });
  }

  void on_shutdown(chupa::App&) override { state_->shutdown.fetch_add(1); }

 private:
  std::shared_ptr<LifecycleState> state_;
};

std::string file_url(const std::filesystem::path& path) {
  std::string generic = path.generic_string();
#if defined(_WIN32)
  if (!generic.empty() && generic.front() != '/') {
    generic.insert(generic.begin(), '/');
  }
#endif
  return "file://" + generic;
}

bool guard_checks() {
  const std::string app_id =
      "chupa-plugin-test-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  std::mutex mutex;
  std::condition_variable condition;
  std::vector<std::string> received;
  bool called = false;

  {
    chupa::plugins::SingleInstanceGuard primary(app_id, {"primary"});
    if (!primary.is_primary()) {
      std::fprintf(stderr, "FAIL: first single-instance guard is not primary\n");
      return false;
    }
    primary.set_callback([&](std::vector<std::string> forwarded) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        received = std::move(forwarded);
        called = true;
      }
      condition.notify_all();
    });

    chupa::plugins::SingleInstanceGuard secondary(app_id,
                                                 {"--forwarded", "hello"});
    if (secondary.is_primary()) {
      std::fprintf(stderr, "FAIL: second single-instance guard is primary\n");
      return false;
    }

    std::unique_lock<std::mutex> lock(mutex);
    if (!condition.wait_for(lock, std::chrono::seconds(5), [&] { return called; })) {
      std::fprintf(stderr, "FAIL: secondary args were not forwarded\n");
      return false;
    }
    if (received != std::vector<std::string>{"--forwarded", "hello"}) {
      std::fprintf(stderr, "FAIL: forwarded args did not match\n");
      return false;
    }
  }

  chupa::plugins::SingleInstanceGuard third(app_id, {});
  if (!third.is_primary()) {
    std::fprintf(stderr, "FAIL: single-instance lock was not released\n");
    return false;
  }
  return true;
}

bool app_checks() {
  const auto directory =
      std::filesystem::temp_directory_path() /
      ("chupa-plugins-" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  if (error) {
    std::fprintf(stderr, "FAIL: could not create plugin test directory\n");
    return false;
  }
  const std::filesystem::path dialog_file = directory / "dialog.html";
  {
    std::ofstream output(dialog_file);
    output << kDialogHtml;
  }
  const std::string dialog_url = file_url(dialog_file);

  auto lifecycle = std::make_shared<LifecycleState>();
  std::atomic<bool> plugin_ok{false};
  std::atomic<bool> clipboard_ok{false};
  std::atomic<bool> dialog_ok{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> done{false};
  bool shutdown_ok = false;

  {
    chupa::App app;
    auto& plugin = app.add_plugin<TestPlugin>(lifecycle);
    if (plugin.name() != "test" || lifecycle->registered.load() != 1) {
      std::fprintf(stderr, "FAIL: custom plugin did not register\n");
      std::filesystem::remove_all(directory, error);
      return false;
    }
    app.add_plugin<chupa::plugins::ClipboardPlugin>();
    app.add_plugin<chupa::plugins::DialogPlugin>();

    app.window().on_message([&](std::string_view message) {
      const std::string text(message);
      if (text.rfind("{\"__chupa_type\"", 0) == 0) {
        return;
      }
      if (text == "plugin:pong") {
        plugin_ok.store(true);
      } else if (text == "clipboard:hello chupa") {
        clipboard_ok.store(true);
        app.window().navigate(dialog_url);
      } else if (text == "dialog_denied:permission denied") {
        dialog_ok.store(true);
        app.quit();
      } else {
        failed.store(true);
        std::fprintf(stderr, "FAIL: unexpected plugin message: %s\n", text.c_str());
        app.quit();
      }
    });

    app.window().set_html(kPluginHtml);
    std::thread watchdog([&] {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (!done.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      if (!done.load()) {
        failed.store(true);
        std::fprintf(stderr, "FAIL: plugin test timed out\n");
        app.quit();
      }
    });
    app.run();
    done.store(true);
    watchdog.join();
  }

  shutdown_ok = lifecycle->shutdown.load() == 1;
  std::filesystem::remove_all(directory, error);
  if (!shutdown_ok) {
    std::fprintf(stderr, "FAIL: custom plugin on_shutdown was not called\n");
    return false;
  }
  if (failed.load() || !plugin_ok.load()) {
    std::fprintf(stderr, "FAIL: custom plugin command did not round-trip\n");
    return false;
  }
  if (!clipboard_ok.load()) {
    std::fprintf(stderr, "FAIL: clipboard text did not round-trip\n");
    return false;
  }
  if (!dialog_ok.load()) {
    std::fprintf(stderr, "FAIL: dialog command did not reject an untrusted origin\n");
    return false;
  }
  return true;
}

}  // namespace

int main() {
  CHUPA_SET_ENV("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 1);
  CHUPA_SET_ENV("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 1);
  CHUPA_SET_ENV("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 1);
  CHUPA_SET_ENV("LIBGL_ALWAYS_SOFTWARE", "1", 1);
  CHUPA_SET_ENV("GDK_BACKEND", "x11", 1);
  CHUPA_SET_ENV("NO_AT_BRIDGE", "1", 1);

  if (!guard_checks()) {
    return 1;
  }
  if (!app_checks()) {
    return 1;
  }
  std::printf("PASS: plugin lifecycle, clipboard, dialog ACL, and single instance verified\n");
  return 0;
}
