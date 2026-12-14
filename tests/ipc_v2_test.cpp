#include <chupa/app.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

constexpr char kBlankHtml[] = R"HTML(<!doctype html>
<html><body><script>
window.chupa.invoke("acl_default", []).then(function (value) {
  window.chupa.postMessage("blank_ok:" + value);
}).catch(function (error) {
  window.chupa.postMessage("blank_fail:" + error.message);
});
</script></body></html>)HTML";

constexpr char kFileHtml[] = R"HTML(<!doctype html>
<html><body><script>
(async function () {
  try {
    await window.chupa.invoke("acl_default", []);
    window.chupa.postMessage("file_default_unexpected");
  } catch (error) {
    window.chupa.postMessage("file_denied:" + error.message);
  }
  try {
    var value = await window.chupa.invoke("acl_file", []);
    window.chupa.postMessage("file_allowed:" + value);
  } catch (error) {
    window.chupa.postMessage("file_allowed_error:" + error.message);
  }
  try {
    var fallbackBytes = new Uint8Array(await window.chupa.invoke("get_bytes", []));
    window.chupa.postMessage("fallback_bytes:" + Array.from(fallbackBytes).join(","));
  } catch (error) {
    window.chupa.postMessage("fallback_bytes_error:" + error.message);
  }
})();
</script></body></html>)HTML";

constexpr char kAppHtml[] = R"HTML(<!doctype html>
<html><body><script>
(async function () {
  try {
    var bytes = new Uint8Array(await window.chupa.invoke("get_bytes", []));
    window.chupa.postMessage("bytes:" + Array.from(bytes).join(","));
    var chunks = [];
    var channel = window.chupa.createChannel(function (data) {
      chunks.push(data);
    }, function () {
      window.chupa.postMessage("channel_close:" + chunks.join(","));
    });
    await window.chupa.invoke("stream", [channel.id]);
  } catch (error) {
    window.chupa.postMessage("app_error:" + error.message);
  }
})();
</script></body></html>)HTML";

bool static_checks() {
  chupa::IpcRouter router;
  router.bind("default", []() { return std::string("ok"); });
  router.bind("trusted", []() { return std::string("trusted-ok"); },
              chupa::CommandOptions{{"https://trusted.example"}});
  router.bind("all", []() { return std::string("all-ok"); },
              chupa::CommandOptions{{}, true});
  router.bind("bytes", []() { return chupa::Binary{{9, 8, 7}}; },
              chupa::CommandOptions{{"https://trusted.example"}});

  const auto default_denied =
      router.handle_http("POST", "chupa://__ipc/default", "[]", "https://evil.example");
  if (default_denied.status != 403) {
    std::fprintf(stderr, "FAIL: default command did not reject an untrusted origin\n");
    return false;
  }
  const auto default_allowed =
      router.handle_http("POST", "chupa://__ipc/default", "[]", "chupa://app");
  if (default_allowed.status != 200 ||
      std::string(default_allowed.body.begin(), default_allowed.body.end()) != "\"ok\"") {
    std::fprintf(stderr, "FAIL: default command did not allow chupa://app\n");
    return false;
  }

  router.allow_origin("https://dev.example");
  if (router.handle_http("POST", "chupa://__ipc/default", "[]", "https://dev.example").status !=
      200) {
    std::fprintf(stderr, "FAIL: allow_origin did not add a trusted dev origin\n");
    return false;
  }

  if (router.handle_http("POST", "chupa://__ipc/trusted", "[]", "chupa://app").status != 403 ||
      router.handle_http("POST", "chupa://__ipc/trusted", "[]", "https://trusted.example")
              .status != 200) {
    std::fprintf(stderr, "FAIL: per-command origin policy was not enforced\n");
    return false;
  }
  if (router.handle_http("POST", "chupa://__ipc/all", "[]", "https://evil.example").status !=
      200) {
    std::fprintf(stderr, "FAIL: allow_all_origins was not honored\n");
    return false;
  }

  const auto bytes =
      router.handle_http("POST", "chupa://__ipc/bytes", "[]", "https://trusted.example");
  const std::vector<std::uint8_t> expected{9, 8, 7};
  if (bytes.status != 200 || bytes.content_type != "application/octet-stream" ||
      bytes.body != expected) {
    std::fprintf(stderr, "FAIL: raw binary HTTP response was not returned intact\n");
    return false;
  }

  router.set_default_policy(chupa::CommandOptions{{"https://only.example"}});
  if (router.handle_http("POST", "chupa://__ipc/default", "[]", "chupa://app").status != 403 ||
      router.handle_http("POST", "chupa://__ipc/default", "[]", "https://only.example")
              .status != 200) {
    std::fprintf(stderr, "FAIL: default IPC policy replacement was not enforced\n");
    return false;
  }
  return true;
}

std::string file_url(const std::filesystem::path& path) {
  std::string generic = path.generic_string();
  if (!generic.empty() && generic.front() != '/') {
    generic.insert(generic.begin(), '/');
  }
  return "file://" + generic;
}

}  // namespace

int main() {
  if (!static_checks()) {
    return 1;
  }
  CHUPA_SET_ENV("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 0);
  CHUPA_SET_ENV("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
  CHUPA_SET_ENV("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 0);
  CHUPA_SET_ENV("LIBGL_ALWAYS_SOFTWARE", "1", 0);
  CHUPA_SET_ENV("GDK_BACKEND", "x11", 0);
  CHUPA_SET_ENV("NO_AT_BRIDGE", "1", 0);

  const std::filesystem::path file_path =
      std::filesystem::temp_directory_path() /
      ("chupa_ipc_v2_" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
       ".html");
  {
    std::ofstream output(file_path);
    output << kFileHtml;
  }

  try {
    chupa::AppConfig config;
    config.title = "Chupa IPC v2 test";
    config.width = 720;
    config.height = 520;

    chupa::App app(config);
    chupa::Window& window = app.window();

    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> blank_ok{false};
    std::atomic<bool> denied_ok{false};
    std::atomic<bool> file_allowed_ok{false};
    std::atomic<bool> fallback_bytes_ok{false};
    std::atomic<bool> bytes_ok{false};
    std::atomic<bool> channel_ok{false};

    auto fail = [&](const std::string& reason) {
      if (!failed.exchange(true)) {
        std::fprintf(stderr, "FAIL: %s\n", reason.c_str());
      }
      done.store(true);
      window.quit();
    };

    window.bind("acl_default", []() { return std::string("default-ok"); });
    window.bind("acl_file", []() { return std::string("file-ok"); },
                chupa::CommandOptions{{"file://"}});
    window.bind("get_bytes", []() {
      return chupa::Binary{{0, 1, 2, 3, 255, 42}};
    }, chupa::CommandOptions{{"file://", "chupa://app"}});
    window.bind("stream", [](chupa::Channel channel) {
      std::thread([channel]() mutable {
        for (int value = 1; value <= 3; ++value) {
          channel.send(value);
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        channel.close();
      }).detach();
      return true;
    });

    window.on_message([&](std::string_view message) {
      const std::string text(message);
      if (text == "blank_ok:default-ok") {
        blank_ok.store(true);
        window.navigate(file_url(file_path));
      } else if (text == "file_denied:permission denied") {
        denied_ok.store(true);
      } else if (text == "file_allowed:file-ok") {
        file_allowed_ok.store(true);
      } else if (text == "fallback_bytes:0,1,2,3,255,42") {
        fallback_bytes_ok.store(true);
        window.register_asset("index.html", std::string(kAppHtml), "text/html");
        window.navigate("chupa://app/index.html");
      } else if (text == "bytes:0,1,2,3,255,42") {
        bytes_ok.store(true);
      } else if (text == "channel_close:1,2,3") {
        channel_ok.store(true);
        done.store(true);
        window.quit();
      } else if (text.rfind("blank_fail:", 0) == 0 ||
                 text.rfind("file_default_unexpected", 0) == 0 ||
                 text.rfind("file_allowed_error:", 0) == 0 ||
                 text.rfind("fallback_bytes_error:", 0) == 0 ||
                 text.rfind("app_error:", 0) == 0) {
        fail(text);
      }
    });

    window.show();
    window.set_html(kBlankHtml);

    std::thread watchdog([&] {
      for (int i = 0; i < 400; ++i) {
        if (done.load()) {
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if (!done.load()) {
        fail("timed out waiting for ACL, binary fetch, or channel results");
      }
    });

    window.run();
    done.store(true);
    watchdog.join();

    std::error_code remove_error;
    std::filesystem::remove(file_path, remove_error);

    if (!blank_ok.load()) {
      std::fprintf(stderr, "FAIL: trusted about:blank origin was not allowed\n");
      return 1;
    }
    if (!denied_ok.load()) {
      std::fprintf(stderr, "FAIL: untrusted file:// origin was not rejected\n");
      return 1;
    }
    if (!file_allowed_ok.load()) {
      std::fprintf(stderr, "FAIL: explicitly allowed file:// origin was rejected\n");
      return 1;
    }
    if (!fallback_bytes_ok.load()) {
      std::fprintf(stderr, "FAIL: postMessage fallback binary bytes did not match\n");
      return 1;
    }
    if (!bytes_ok.load()) {
      std::fprintf(stderr, "FAIL: binary ArrayBuffer bytes did not match\n");
      return 1;
    }
    if (!channel_ok.load()) {
      std::fprintf(stderr, "FAIL: channel chunks/close were not received in order\n");
      return 1;
    }
    if (failed.load()) {
      return 1;
    }

    std::printf("PASS: ACL scoping, binary fetch ArrayBuffer, and streaming channel verified\n");
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
