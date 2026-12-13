#include <chupa/app.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <stdexcept>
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

const std::string kSpecial = "quote \" backslash \\ newline\n unicode \xE2\x9C\x93";

int multiply(int a, int b) { return a * b; }

constexpr char kHtml[] = R"HTML(<!doctype html>
<html>
  <head>
    <meta charset="utf-8" />
    <title>Chupa IPC test</title>
  </head>
  <body>
    <div id="status">running</div>
    <script>
      (async function () {
        const special = "quote \" backslash \\ newline\n unicode \u2713";
        const results = {};
        try {
          results.add = await window.chupa.invoke("add", [20, 22]);
          results.noop = await window.chupa.invoke("noop", []);
          results.echo = await window.chupa.invoke("echo", [special]);
          results.single = await window.chupa.invoke("echo", "single-value");
          results.appEcho = await window.chupa.invoke("app_echo", ["from-app"]);
          results.raw = await window.chupa.invoke("raw_echo", { hello: "world", n: 7 });
          results.sum = await window.chupa.invoke("sum", [1, 2, 3, 4]);
          results.range = await window.chupa.invoke("range", [3]);
          results.answer = await window.chupa.invoke("answer", []);
          results.multiply = await window.chupa.invoke("multiply", [6, 7]);
          results.square = await window.chupa.invoke("square", [9]);
          results.view = await window.chupa.invoke("echo_view", ["view"]);
          results.json = await window.chupa.invoke("echo_json", [{ a: 1, b: [2, 3] }]);
          results.cstr = await window.chupa.invoke("echo_cstr", ["c-string"]);
          results.cstrReturn = await window.chupa.invoke("cstr_return", []);

          try {
            await window.chupa.invoke("missing", []);
            results.missingError = null;
          } catch (error) {
            results.missingError = String(error && error.message ? error.message : error);
          }

          try {
            await window.chupa.invoke("boom", []);
            results.boomError = null;
          } catch (error) {
            results.boomError = String(error && error.message ? error.message : error);
          }

          try {
            await window.chupa.invoke("throw_special", []);
            results.specialError = null;
          } catch (error) {
            results.specialError = String(error && error.message ? error.message : error);
          }

          try {
            await window.chupa.invoke("add", [1]);
            results.arityError = null;
          } catch (error) {
            results.arityError = String(error && error.message ? error.message : error);
          }

          try {
            await window.chupa.invoke("add", ["x", 2]);
            results.typeError = null;
          } catch (error) {
            results.typeError = String(error && error.message ? error.message : error);
          }

          window.chupa.emit("js-event", "from-js");
          window.chupa.emit("js-event", "from-js-2");
          window.chupa.emit("js-empty");

          let cppCount = 0;
          const unlisten = window.chupa.listen("cpp-event", function (payload) {
            cppCount += 1;
            if (cppCount === 1) {
              unlisten();
              window.chupa.invoke("cpp_first", [String(payload)]).catch(function (error) {
                window.chupa.invoke("fail", [String(error)]);
              });
            }
          });

          await window.chupa.invoke("report", [results]);

          setTimeout(function () {
            window.chupa.invoke("cpp_count", [cppCount]).catch(function (error) {
              window.chupa.invoke("fail", [String(error)]);
            });
          }, 250);
        } catch (error) {
          try {
            await window.chupa.invoke("fail", [String(error && error.stack ? error.stack : error)]);
          } catch (_) {
            // Nothing else we can do; the C++ watchdog will time out.
          }
        }
      })();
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
    config.title = "Chupa IPC test";
    config.width = 640;
    config.height = 480;

    chupa::App app(config);
    chupa::Window& window = app.window();

    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> success{false};
    std::atomic<bool> js_event_received{false};
    std::atomic<bool> js_empty_received{false};
    std::atomic<int> js_event_count{0};
    std::string js_event_payload;
    chupa::ListenerHandle js_event_handle;

    auto fail = [&](const std::string& reason) {
      if (!failed.exchange(true)) {
        std::fprintf(stderr, "FAIL: %s\n", reason.c_str());
      }
      done.store(true);
      window.quit();
    };

    window.bind("add", [](int a, int b) { return a + b; });
    window.bind("noop", []() {});
    window.bind("echo", [](std::string value) { return value; });
    window.bind("boom", []() { throw std::runtime_error("boom"); });
    window.bind("throw_special", []() { throw std::runtime_error(kSpecial); });
    window.bind_raw("raw_echo", [](const nlohmann::json& args) { return args; });
    window.bind("sum", [](std::vector<int> values) {
      int total = 0;
      for (int value : values) {
        total += value;
      }
      return total;
    });
    window.bind("range", [](int count) {
      std::vector<int> values;
      for (int i = 0; i < count; ++i) {
        values.push_back(i);
      }
      return values;
    });
    app.bind("app_echo", [](std::string value) { return value; });
    window.bind("answer", []() { return 42; });
    window.bind("multiply", multiply);
    std::function<int(int)> square = [](int value) { return value * value; };
    window.bind("square", square);
    window.bind("echo_view", [](std::string_view value) { return std::string(value); });
    window.bind("echo_json", [](nlohmann::json value) { return value; });
    window.bind("echo_cstr", [](const char* value) { return std::string(value); });
    window.bind("cstr_return", []() -> const char* { return "literal"; });

    js_event_handle = window.listen("js-event", [&](std::string payload) {
      js_event_count.fetch_add(1);
      js_event_payload = std::move(payload);
      js_event_received.store(true);
      js_event_handle.unlisten();
    });
    window.listen("js-empty", [&]() { js_empty_received.store(true); });

    window.bind("report", [&](const nlohmann::json& results) {
      if (!results.is_object()) {
        fail("JS report is not an object");
        return;
      }

      auto get_string = [&](const char* key, std::string& out) -> bool {
        if (!results.contains(key) || !results[key].is_string()) {
          return false;
        }
        out = results[key].get<std::string>();
        return true;
      };
      auto get_int = [&](const char* key, int& out) -> bool {
        if (!results.contains(key) || !results[key].is_number_integer()) {
          return false;
        }
        out = results[key].get<int>();
        return true;
      };

      int add_value = 0;
      if (!get_int("add", add_value) || add_value != 42) {
        fail("typed add command did not return 42");
        return;
      }
      if (!results.contains("noop") || !results["noop"].is_null()) {
        fail("void command did not resolve to null");
        return;
      }

      std::string echo_value;
      if (!get_string("echo", echo_value) || echo_value != kSpecial) {
        fail("string command did not round-trip quotes/newlines/unicode");
        return;
      }

      std::string single_value;
      if (!get_string("single", single_value) || single_value != "single-value") {
        fail("single non-array argument was not unpacked correctly");
        return;
      }

      std::string app_echo_value;
      if (!get_string("appEcho", app_echo_value) || app_echo_value != "from-app") {
        fail("App::bind command did not round-trip");
        return;
      }

      if (!results.contains("raw") || !results["raw"].is_object()) {
        fail("bind_raw command did not return the raw args object");
        return;
      }
      const auto& raw = results["raw"];
      if (!raw.contains("hello") || !raw["hello"].is_string() ||
          raw["hello"].get<std::string>() != "world" || !raw.contains("n") ||
          !raw["n"].is_number_integer() || raw["n"].get<int>() != 7) {
        fail("bind_raw result mismatch");
        return;
      }

      int sum_value = 0;
      if (!get_int("sum", sum_value) || sum_value != 10) {
        fail("std::vector<int> argument command did not return 10");
        return;
      }

      if (!results.contains("range") || !results["range"].is_array() ||
          results["range"].size() != 3 || results["range"][0] != 0 ||
          results["range"][1] != 1 || results["range"][2] != 2) {
        fail("std::vector<int> return value did not serialize as [0,1,2]");
        return;
      }

      int answer_value = 0;
      if (!get_int("answer", answer_value) || answer_value != 42) {
        fail("zero-argument value command did not return 42");
        return;
      }

      int multiply_value = 0;
      if (!get_int("multiply", multiply_value) || multiply_value != 42) {
        fail("free-function binding did not return 42");
        return;
      }

      int square_value = 0;
      if (!get_int("square", square_value) || square_value != 81) {
        fail("std::function binding did not return 81");
        return;
      }

      std::string view_value;
      if (!get_string("view", view_value) || view_value != "view") {
        fail("std::string_view argument did not round-trip");
        return;
      }

      if (!results.contains("json") || !results["json"].is_object() ||
          !results["json"].contains("a") || results["json"]["a"] != 1 ||
          !results["json"].contains("b") || !results["json"]["b"].is_array() ||
          results["json"]["b"].size() != 2 || results["json"]["b"][0] != 2 ||
          results["json"]["b"][1] != 3) {
        fail("nlohmann::json argument/return did not round-trip");
        return;
      }

      std::string cstr_value;
      if (!get_string("cstr", cstr_value) || cstr_value != "c-string") {
        fail("const char* argument did not round-trip");
        return;
      }

      std::string cstr_return;
      if (!get_string("cstrReturn", cstr_return) || cstr_return != "literal") {
        fail("const char* return value did not serialize");
        return;
      }

      std::string missing_error;
      if (!get_string("missingError", missing_error) ||
          missing_error.find("unknown command") == std::string::npos) {
        fail("unknown command did not reject with a clear error");
        return;
      }

      std::string boom_error;
      if (!get_string("boomError", boom_error) || boom_error != "boom") {
        fail("throwing command did not reject with 'boom'");
        return;
      }

      std::string special_error;
      if (!get_string("specialError", special_error) || special_error != kSpecial) {
        fail("error string with quotes/newlines/unicode was not escaped safely");
        return;
      }

      std::string arity_error;
      if (!get_string("arityError", arity_error) ||
          arity_error.find("expects 2 arguments") == std::string::npos) {
        fail("argument-count mismatch did not produce a clear error");
        return;
      }

      std::string type_error;
      if (!get_string("typeError", type_error) ||
          type_error.find("argument 1") == std::string::npos) {
        fail("argument-type mismatch did not produce a clear error");
        return;
      }

      if (!js_event_received.load()) {
        fail("JS -> C++ emit was not received");
        return;
      }
      if (js_event_count.load() != 1) {
        fail("C++ ListenerHandle::unlisten() did not stop further callbacks");
        return;
      }
      if (!js_empty_received.load()) {
        fail("zero-argument C++ event listener was not invoked");
        return;
      }
      if (js_event_payload != "from-js") {
        fail("JS -> C++ emit payload mismatch");
        return;
      }

      app.emit("cpp-event", "first");
    });

    window.bind("cpp_first", [&](std::string payload) {
      if (payload != "first") {
        fail("C++ -> JS emit payload mismatch");
        return;
      }
      window.emit("cpp-event", "second");
    });

    window.bind("cpp_count", [&](int count) {
      if (count != 1) {
        fail("unlisten() did not stop further C++ -> JS events");
        return;
      }
      success.store(true);
      done.store(true);
      window.quit();
    });

    window.bind("fail", [&](std::string message) { fail("JS reported: " + message); });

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
        std::fprintf(stderr, "FAIL: timed out waiting for the IPC test to finish\n");
        failed.store(true);
        done.store(true);
        window.quit();
      }
    });

    window.run();

    done.store(true);
    watchdog.join();

    if (failed.load() || !success.load()) {
      std::fprintf(stderr, "FAIL: IPC test did not complete successfully\n");
      return 1;
    }

    std::printf("PASS: typed invoke, error paths, safe escaping, and bidirectional events verified\n");
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
