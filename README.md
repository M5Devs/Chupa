# Chupa

Chupa is a lightweight C++20 desktop framework in the spirit of Tauri, but
native C++20 with a small, stable public API and a platform backend hidden
behind a Pimpl. **Milestone 1** ships the core library and a Linux backend
built on GTK3 + WebKitGTK.

Dual-licensed under [Apache-2.0](LICENSE-APACHE) OR [MIT](LICENSE-MIT).

## Features (M1)

- `chupa::App` / `chupa::Window` with a GTK-free public header
  (`include/chupa/app.hpp`).
- Load inline HTML (`set_html`) or navigate to a URL (`navigate`).
- Evaluate JavaScript (`eval_js`) using the non-deprecated
  `webkit_web_view_evaluate_javascript` API when available.
- Two-way messaging: a shim injected at document start exposes
  `window.chupa.postMessage(msg)`, routed to
  `webkit.messageHandlers.chupa.postMessage` and delivered to C++ through
  `on_message`.
- Lifetime safety: GTK signal handlers are disconnected in the destructor,
  the `destroy` signal is handled defensively, message callbacks are copied
  before invocation so they may call `close()`/`quit()`, and `run()`/`quit()`
  share atomic state.
- CMake 3.20+, C++20, Ninja, `-Wall -Wextra`, and CTest integration.
- Auto-detects `webkit2gtk-4.1` and falls back to `webkit2gtk-4.0`.

## Layout

```
include/chupa/app.hpp                  public API (no GTK/WebKit includes)
src/platform/linux/webview_linux.cpp   GTK3 + WebKitGTK backend
tests/smoke_test.cpp                   end-to-end ping/pong smoke test
tests/header_check.cpp                 proves the public header is standalone
CMakeLists.txt                         build + CTest
```

## Requirements

- CMake 3.20+, Ninja, a C++20 compiler
- `pkg-config`, GTK3 development files, WebKitGTK 4.1 (or 4.0) development files
- `xvfb` for headless test runs

On Debian/Ubuntu:

```sh
sudo apt-get install -y cmake ninja-build g++ pkg-config \
  libgtk-3-dev libwebkit2gtk-4.1-dev xvfb
```

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

For a warning-clean release build that treats warnings as errors:

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHUPA_WERROR=ON
cmake --build build-release
```

## Test

```sh
xvfb-run -a ctest --test-dir build --output-on-failure
```

The smoke test loads HTML that calls `window.chupa.postMessage("ping")`,
asserts that C++ receives `"ping"`, uses `eval_js` to update the DOM and post
`"pong"`, verifies the updated DOM, and then calls `quit()`; it exits with
code 0 only when the full round trip succeeds.

## API example

```cpp
#include <chupa/app.hpp>

int main() {
  chupa::App app({.title = "Hello Chupa", .width = 800, .height = 600});
  chupa::Window& window = app.window();

  window.on_message([&](std::string_view message) {
    if (message == "ready") {
      window.eval_js("document.body.dataset.state = 'ready'");
    }
  });

  window.set_html(R"(
    <!doctype html>
    <html><body>
      <h1>Hello from WebKitGTK</h1>
      <script>window.chupa.postMessage("ready");</script>
    </body></html>
  )");

  window.show();
  app.run();
  return 0;
}
```

## License

Licensed under either of

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))
- MIT license ([LICENSE-MIT](LICENSE-MIT))

at your option.
