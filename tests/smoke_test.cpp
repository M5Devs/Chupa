#include <chupa/app.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#include <stdlib.h>
#define CHUPA_SET_ENV(name, value, overwrite) _putenv_s(name, value)
#else
#define CHUPA_SET_ENV(name, value, overwrite) setenv(name, value, overwrite)
#endif

namespace {

constexpr char kHtml[] = R"HTML(<!doctype html>
<html>
  <head>
    <meta charset="utf-8" />
    <title>Chupa smoke test</title>
  </head>
  <body>
    <div id="status">waiting</div>
    <script>
      window.chupa.postMessage("ping");
    </script>
  </body>
</html>
)HTML";

}  // namespace

int main() {
  CHUPA_SET_ENV("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 0);
  CHUPA_SET_ENV("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
  CHUPA_SET_ENV("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 0);
  CHUPA_SET_ENV("LIBGL_ALWAYS_SOFTWARE", "1", 0);
  CHUPA_SET_ENV("GDK_BACKEND", "x11", 0);
  CHUPA_SET_ENV("NO_AT_BRIDGE", "1", 0);

  try {
    chupa::AppConfig config;
    config.title = "Chupa smoke test";
    config.width = 640;
    config.height = 480;

    chupa::App app(config);
    chupa::Window& window = app.window();

    std::atomic<bool> got_ping{false};
    std::atomic<bool> got_pong{false};
    std::atomic<bool> got_dom{false};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};

    window.on_message([&](std::string_view message) {
      if (message == "ping") {
        got_ping.store(true);
        window.eval_js(
            "document.getElementById('status').textContent = 'pong';"
            "window.chupa.postMessage('pong');");
      } else if (message == "pong") {
        got_pong.store(true);
        window.eval_js(
            "window.chupa.postMessage('dom:' + "
            "document.getElementById('status').textContent);");
      } else if (message == "dom:pong") {
        got_dom.store(true);
        done.store(true);
        window.quit();
      } else {
        std::fprintf(stderr, "FAIL: unexpected message: %.*s\n",
                     static_cast<int>(message.size()), message.data());
        failed.store(true);
        done.store(true);
        window.quit();
      }
    });

    window.show();
    window.set_html(kHtml);

    std::thread watchdog([&] {
      for (int i = 0; i < 300; ++i) {
        if (done.load()) {
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if (!done.load()) {
        std::fprintf(stderr, "FAIL: timed out waiting for the web view\n");
        failed.store(true);
        done.store(true);
        window.quit();
      }
    });

    window.run();

    done.store(true);
    watchdog.join();

    if (!got_ping.load()) {
      std::fprintf(stderr, "FAIL: C++ did not receive the 'ping' message\n");
      return 1;
    }
    if (!got_pong.load()) {
      std::fprintf(stderr, "FAIL: C++ did not receive the 'pong' message\n");
      return 1;
    }
    if (!got_dom.load()) {
      std::fprintf(stderr, "FAIL: eval_js did not update the DOM to 'pong'\n");
      return 1;
    }
    if (failed.load()) {
      return 1;
    }

    std::printf("PASS: ping -> eval_js DOM update -> pong verified\n");
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
