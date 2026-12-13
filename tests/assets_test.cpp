#include <chupa/app.hpp>
#include <chupa/assets.hpp>

#include "chupa_assets.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

bool expect_path(std::string_view input, std::string_view expected) {
  const std::string actual = chupa::AssetBundle::normalize_path(input);
  if (actual != expected) {
    std::fprintf(stderr, "FAIL: normalize_path(%.*s) = '%s', expected '%s'\n",
                 static_cast<int>(input.size()), input.data(), actual.c_str(),
                 std::string(expected).c_str());
    return false;
  }
  return true;
}

bool expect_mime(std::string_view path, std::string_view expected) {
  const std::string_view actual = chupa::AssetBundle::infer_mime_type(path);
  if (actual != expected) {
    std::fprintf(stderr, "FAIL: infer_mime_type(%.*s) = '%.*s', expected '%.*s'\n",
                 static_cast<int>(path.size()), path.data(),
                 static_cast<int>(actual.size()), actual.data(),
                 static_cast<int>(expected.size()), expected.data());
    return false;
  }
  return true;
}

bool static_checks() {
  bool ok = true;

  ok = expect_path("chupa://app/", "/index.html") && ok;
  ok = expect_path("chupa://app", "/index.html") && ok;
  ok = expect_path("/", "/index.html") && ok;
  ok = expect_path("", "/index.html") && ok;
  ok = expect_path("chupa://app/index.html", "/index.html") && ok;
  ok = expect_path("chupa://app/app.js?v=1#frag", "/app.js") && ok;
  ok = expect_path("/foo/", "/foo/index.html") && ok;
  ok = expect_path("/foo/../bar.js", "/bar.js") && ok;
  ok = expect_path("app.js", "/app.js") && ok;
  ok = expect_path("chupa://app/%69ndex.html", "/index.html") && ok;

  ok = expect_mime("index.html", "text/html") && ok;
  ok = expect_mime("index.htm", "text/html") && ok;
  ok = expect_mime("app.js", "text/javascript") && ok;
  ok = expect_mime("app.mjs", "text/javascript") && ok;
  ok = expect_mime("style.css", "text/css") && ok;
  ok = expect_mime("data.json", "application/json") && ok;
  ok = expect_mime("logo.svg", "image/svg+xml") && ok;
  ok = expect_mime("logo.png", "image/png") && ok;
  ok = expect_mime("photo.jpg", "image/jpeg") && ok;
  ok = expect_mime("photo.webp", "image/webp") && ok;
  ok = expect_mime("font.woff2", "font/woff2") && ok;
  ok = expect_mime("module.wasm", "application/wasm") && ok;
  ok = expect_mime("blob.bin", "application/octet-stream") && ok;

  chupa::AssetBundle bundle;
  bundle.add_text("/manual.txt", "manual-ok");
  const chupa::Asset* manual = bundle.find("chupa://app/manual.txt?cache=1");
  if (manual == nullptr) {
    std::fprintf(stderr, "FAIL: manual asset lookup failed\n");
    ok = false;
  } else {
    const std::string_view text(reinterpret_cast<const char*>(manual->data.data()),
                                manual->data.size());
    if (text != "manual-ok" || manual->mime_type != "text/plain") {
      std::fprintf(stderr, "FAIL: manual asset contents or MIME type mismatch\n");
      ok = false;
    }
  }
  if (bundle.find("/missing.txt") != nullptr) {
    std::fprintf(stderr, "FAIL: missing asset unexpectedly resolved\n");
    ok = false;
  }

  chupa::AssetBundle spa;
  spa.add_text("/index.html", "spa-index");
  spa.set_spa_fallback(true);
  const chupa::Asset* fallback = spa.find("/client/side/route");
  if (fallback == nullptr) {
    std::fprintf(stderr, "FAIL: SPA fallback did not resolve to index.html\n");
    ok = false;
  } else {
    const std::string_view text(reinterpret_cast<const char*>(fallback->data.data()),
                                fallback->data.size());
    if (text != "spa-index") {
      std::fprintf(stderr, "FAIL: SPA fallback returned the wrong asset\n");
      ok = false;
    }
  }

  chupa::AssetBundle binary;
  binary.add_bytes("/blob.bin", std::vector<std::uint8_t>{0, 1, 2, 255},
                   "application/octet-stream");
  const chupa::Asset* blob = binary.find("/blob.bin");
  if (blob == nullptr || blob->data.size() != 4 || blob->data[0] != 0 ||
      blob->data[3] != 255 || blob->mime_type != "application/octet-stream") {
    std::fprintf(stderr, "FAIL: owned binary asset did not round-trip\n");
    ok = false;
  }

  return ok;
}

bool second_window_check() {
  std::atomic<bool> done{false};
  std::atomic<bool> received{false};

  try {
    chupa::App app({.title = "Chupa Assets Second", .width = 320, .height = 240});
    app.register_asset(
        "/index.html",
        std::string(R"HTML(<!doctype html>
<html><body>
<script>window.chupa.postMessage("second-ok");</script>
</body></html>)HTML"),
        "text/html");
    app.window().on_message([&](std::string_view message) {
      if (message == "second-ok") {
        received.store(true);
        done.store(true);
        app.quit();
      }
    });
    app.window().navigate("chupa://app/index.html");
    app.window().show();

    std::thread watchdog([&] {
      for (int i = 0; i < 100; ++i) {
        if (done.load()) {
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if (!done.load()) {
        std::fprintf(stderr, "FAIL: second window timed out\n");
        app.quit();
      }
    });

    app.run();
    done.store(true);
    watchdog.join();
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: second window: %s\n", error.what());
    return false;
  }

  if (!received.load()) {
    std::fprintf(stderr, "FAIL: second window did not receive its chupa:// message\n");
    return false;
  }
  return true;
}

}  // namespace

int main() {
  if (!static_checks()) {
    return 1;
  }

  std::atomic<bool> done{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> success{false};

  auto fail = [&](const std::string& reason) {
    if (!failed.exchange(true)) {
      std::fprintf(stderr, "FAIL: %s\n", reason.c_str());
    }
    done.store(true);
  };

  try {
    std::optional<chupa::App> app_holder;
    app_holder.emplace(chupa::AppConfig{.title = "Chupa Assets", .width = 800, .height = 600});
    chupa::App& app = *app_holder;
    app.set_assets(test_assets::make_assets());
    app.register_asset("/manual.txt", std::string("manual-ok"), "text/plain");
    app.bind("add", [](int a, int b) { return a + b; });

    app.bind("report", [&](const nlohmann::json& results) {
      if (!results.is_object()) {
        fail("JS report is not an object");
        app.quit();
        return;
      }
      if (results.contains("fatal")) {
        fail("JS fatal error: " + results["fatal"].get<std::string>());
        app.quit();
        return;
      }

      auto get_string = [&](const char* key) -> std::string {
        if (!results.contains(key) || !results[key].is_string()) {
          return {};
        }
        return results[key].get<std::string>();
      };
      auto get_int = [&](const char* key, int& value) -> bool {
        if (!results.contains(key) || !results[key].is_number_integer()) {
          return false;
        }
        value = results[key].get<int>();
        return true;
      };
      auto get_bool = [&](const char* key, bool& value) -> bool {
        if (!results.contains(key) || !results[key].is_boolean()) {
          return false;
        }
        value = results[key].get<bool>();
        return true;
      };

      if (get_string("protocol") != "chupa:") {
        fail("page is not running under the chupa: scheme");
        app.quit();
        return;
      }
      if (get_string("host") != "app") {
        fail("chupa:// host is not 'app'");
        app.quit();
        return;
      }
      if (get_string("href").rfind("chupa://app/", 0) != 0) {
        fail("page href is not under chupa://app/");
        app.quit();
        return;
      }
      if (get_string("color") != "rgb(10, 20, 30)" ||
          get_string("background") != "rgb(1, 2, 3)") {
        fail("style.css was not applied");
        app.quit();
        return;
      }

      bool data_ok = false;
      if (!get_bool("dataOk", data_ok) || !data_ok) {
        fail("fetch('chupa://app/data.json') did not succeed");
        app.quit();
        return;
      }
      int data_value = 0;
      if (get_string("dataGreeting") != "hello" || !get_int("dataValue", data_value) ||
          data_value != 42) {
        fail("data.json contents did not round-trip");
        app.quit();
        return;
      }

      bool root_ok = false;
      if (!get_bool("rootOk", root_ok) || !root_ok) {
        fail("fetch('chupa://app/') did not succeed");
        app.quit();
        return;
      }
      bool root_has_app = false;
      if (!get_bool("rootHasApp", root_has_app) || !root_has_app) {
        fail("chupa://app/ did not resolve to index.html");
        app.quit();
        return;
      }

      bool manual_ok = false;
      if (!get_bool("manualOk", manual_ok) || !manual_ok) {
        fail("registered manual asset fetch did not succeed");
        app.quit();
        return;
      }
      if (get_string("manual") != "manual-ok") {
        fail("registered manual asset contents mismatch");
        app.quit();
        return;
      }

      if (get_string("moduleValue") != "module-ok") {
        fail("ES module import from chupa:// failed");
        app.quit();
        return;
      }

      int add_value = 0;
      if (!get_int("add", add_value) || add_value != 42) {
        fail("window.chupa.invoke() from chupa:// did not return 42");
        app.quit();
        return;
      }

      const std::string missing = get_string("missing");
      bool missing_ok = missing.rfind("error:", 0) == 0;
      if (!missing_ok && missing.rfind("status:", 0) == 0) {
        try {
          const int status = std::stoi(missing.substr(7));
          missing_ok = status == 0 || status >= 400;
        } catch (const std::exception&) {
          missing_ok = false;
        }
      }
      if (!missing_ok) {
        fail("missing asset did not produce a clean error: " + missing);
        app.quit();
        return;
      }

      success.store(true);
      done.store(true);
      app.quit();
    });

    app.window().navigate("chupa://app/index.html");
    app.window().show();

    std::thread watchdog([&] {
      for (int i = 0; i < 300; ++i) {
        if (done.load()) {
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if (!done.load()) {
        fail("timed out waiting for the chupa:// asset test");
        app.quit();
      }
    });

    app.run();

    done.store(true);
    watchdog.join();

    if (failed.load() || !success.load()) {
      std::fprintf(stderr, "FAIL: chupa:// asset test did not complete successfully\n");
      return 1;
    }

    app_holder.reset();

    if (!second_window_check()) {
      return 1;
    }

    std::printf(
        "PASS: chupa:// assets, MIME types, ES modules, fetch, IPC, 404 handling, and "
        "sequential window contexts verified\n");
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
