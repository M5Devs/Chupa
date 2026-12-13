# Chupa

Chupa is a lightweight C++20 desktop framework in the spirit of Tauri, but
native C++20 with a small, stable public API and a platform backend hidden
behind a Pimpl. **Milestone 1** ships the core library and a Linux backend
built on GTK3 + WebKitGTK. **Milestone 2** adds a Tauri-inspired, type-safe IPC
and event system with Promise-based `invoke` and bidirectional `emit`/`listen`.
**Milestone 3** adds a `chupa://` custom protocol and a pure-C++ build-time
asset bundler, so a multi-file web frontend ships inside one executable.
**Milestone 4** adds professional window/DevTools controls, native Windows
(Win32 + WebView2) and macOS (Cocoa + WKWebView) backends that share the same
`IpcRouter` and `AssetBundle`, and a Linux/Windows/macOS CI workflow.

Dual-licensed under [Apache-2.0](LICENSE-APACHE) OR [MIT](LICENSE-MIT).

## Features

### Core (M1)

- `chupa::App` / `chupa::Window` with a GTK-free public header
  (`include/chupa/app.hpp`).
- Load inline HTML (`set_html`) or navigate to a URL (`navigate`).
- Evaluate JavaScript (`eval_js`) using the non-deprecated
  `webkit_web_view_evaluate_javascript` API when available.
- Two-way messaging: a shim injected at document start exposes
  `window.chupa.postMessage(msg)`, routed through the platform bridge
  (`webkit.messageHandlers.chupa.postMessage` on Linux/macOS and
  `window.chrome.webview.postMessage` on Windows) and delivered to C++ through
  `on_message`.
- Lifetime safety: GTK signal handlers are disconnected in the destructor,
  the `destroy` signal is handled defensively, message callbacks are copied
  before invocation so they may call `close()`/`quit()`, and `run()`/`quit()`
  share atomic state.
- CMake 3.20+, C++20, Ninja, `-Wall -Wextra` (or MSVC `/W4`), and CTest
  integration.
- Auto-detects `webkit2gtk-4.1` and falls back to `webkit2gtk-4.0`.

### IPC & events (M2)

- Platform-agnostic `chupa::IpcRouter` in `include/chupa/ipc.hpp` and
  `src/ipc/router.cpp`, wired to the WebView only through `eval_js` and the
  raw message hook.
- Typed `app.bind(name, callable)` / `window.bind(name, callable)` deduces
  argument and return types. Supports zero or more arguments of primitives,
  `std::string`, `std::string_view`, `const char*`, `std::vector`,
  `nlohmann::json`, etc., and returns a value or `void`.
- `bind_raw(name, std::function<nlohmann::json(const nlohmann::json&)>)` for
  direct JSON access.
- JavaScript `window.chupa.invoke(cmd, args)` returns a native `Promise`.
  Pending requests are tracked by monotonically increasing IDs; C++ resolves
  or rejects through `window.chupa.__onInvokeResult(id, ok, payload)`.
- Arguments may be positional (`[a, b]`) or a single non-array value. Wrong
  argument counts and JSON type mismatches produce clear rejection errors
  instead of crashes.
- Safe JSON escaping: payloads are embedded into `eval_js` as ASCII-only JSON,
  so quotes, backslashes, newlines, and Unicode cannot break the generated
  JavaScript.
- C++ -> JS events: `app.emit(name, payload)` reaches listeners registered
  with `const unlisten = window.chupa.listen(name, callback)`.
- JS -> C++ events: `window.chupa.emit(name, payload)` reaches C++ listeners
  registered with `app.listen(name, callback)`. The returned
  `chupa::ListenerHandle` stops callbacks when `unlisten()` is called.

### Assets & `chupa://` (M3)

- Toolkit-free `chupa::Asset` and `chupa::AssetBundle` in
  `include/chupa/assets.hpp` and `src/assets.cpp`.
- `Asset` is a non-owning `std::span<const std::uint8_t>` plus a
  `std::string_view` MIME type. `AssetBundle` owns text/binary assets added
  through `add_text()` / `add_bytes()`.
- `app.set_assets(bundle)` / `window.set_assets(bundle)` replace the in-memory
  bundle. `app.register_asset(...)` / `window.register_asset(...)` add a text
  asset, an owned `std::vector<std::uint8_t>`, or a non-owning byte span.
- Built-in MIME inference for `.html`, `.htm`, `.js`, `.mjs`, `.css`, `.json`,
  `.svg`, `.png`, `.jpg`/`.jpeg`, `.webp`, `.woff2`, `.wasm`, and more, with an
  `application/octet-stream` fallback.
- Clean path normalization: `chupa://app/`, `chupa://app`, `/`, and empty
  paths resolve to `/index.html`; query strings and fragments are stripped;
  `.`/`..` segments and duplicate slashes are resolved; trailing slashes map to
  `index.html`.
- Unknown paths return a clean GIO/network error. `AssetBundle::set_spa_fallback(true)`
  optionally serves `/index.html` for client-side routes.
- `tools/chupa_packer.cpp` is a zero-dependency C++20 CLI that recursively
  embeds a directory as `uint8_t` arrays and generates a `make_assets()`
  bundle function.
- `cmake/ChupaAssets.cmake` provides:

  ```cmake
  chupa_embed_assets(TARGET <target> DIR <assets_dir> [NAMESPACE <ns>])
  ```

  It runs the packer at build time, compiles the generated `.cpp` into the
  target, and adds a target-private include directory containing the generated
  `chupa_assets.hpp`.
- Linux backend: a per-window `WebKitWebContext` registers `chupa` before the
  WebView is created, marks it **secure** and **CORS-enabled** through
  `WebKitSecurityManager`, and serves assets from memory with
  `g_memory_input_stream_new_from_data()`. This makes `<script type="module">`,
  `fetch()`, CSS, JSON, fonts, and `window.chupa.invoke()` work from
  `chupa://` pages. Each window has its own context and scheme registration,
  so sequential or concurrent windows do not collide.

### Window controls, DevTools & native backends (M4)

- `chupa::AppConfig` now supports `resizable`, `decorations`, `devtools`,
  `min_width`, and `min_height` in addition to `title`, `width`, and `height`.
- `chupa::Window` adds `set_title()`, `set_size()`, `set_min_size()`,
  `set_resizable()`, `set_decorations()`, `minimize()`, `maximize()`,
  `center()`, and `open_devtools()`. `chupa::App` exposes the same methods as
  convenience forwarders.
- `decorations = false` creates a frameless window. `devtools = true` enables
  the platform inspector/developer tools; `open_devtools()` opens them.
- Linux backend: GTK3 window controls, monitor-aware `center()`, and WebKit
  Inspector through `webkit_web_inspector_show()`.
- Windows backend: native Win32 `HWND` plus `ICoreWebView2`. CMake downloads
  the official `Microsoft.Web.WebView2` NuGet package automatically, links
  `WebView2LoaderStatic.lib`, and wires `user32`, `ole32`, and `shlwapi`.
  IPC uses `AddScriptToExecuteOnDocumentCreated`, `WebMessageReceived`, and
  `ExecuteScript`; `chupa://` uses `AddWebResourceRequestedFilter` and
  `WebResourceRequested` with in-memory streams and 200/404 responses.
- macOS backend: Objective-C++ with ARC, `NSApplication` / `NSWindow` and
  `WKWebView`. IPC uses `WKUserScript` at document start, a
  `WKScriptMessageHandler` named `chupa`, and `evaluateJavaScript`.
  `chupa://` is registered on `WKWebViewConfiguration` with a
  `WKURLSchemeHandler`; `developerExtrasEnabled` is enabled for DevTools.
- `.github/workflows/ci.yml` builds and tests Linux Debug + Release
  (`-DCHUPA_WERROR=ON`), builds the full Windows MSVC target set with WebView2,
  and builds the full macOS Clang/ARC target set with `-DCHUPA_WERROR=ON`.
  Linux runs all five CTest tests under Xvfb; Windows and macOS run the
  non-GUI header test.

## Layout

```
include/chupa/app.hpp                  public App/Window API (no OS/toolkit headers)
include/chupa/assets.hpp               toolkit-free Asset/AssetBundle API
include/chupa/ipc.hpp                  platform-agnostic IpcRouter API
src/assets.cpp                         normalization, MIME inference, storage
src/ipc/router.cpp                     IPC command/event router and JS shim
src/platform/linux/webview_linux.cpp   GTK3 + WebKitGTK backend + chupa:// handler
src/platform/windows/webview_windows.cpp  Win32 + WebView2 backend + chupa:// handler
src/platform/macos/webview_macos.mm    Cocoa + WKWebView backend + chupa:// handler
tools/chupa_packer.cpp                 zero-dependency build-time asset packer
cmake/ChupaAssets.cmake                chupa_embed_assets() helper
tests/smoke_test.cpp                   M1 ping/pong smoke test
tests/ipc_test.cpp                     end-to-end invoke/error/event test
tests/assets_test.cpp                  end-to-end chupa:// + embedded assets test
tests/window_test.cpp                  window controls and DevTools test
tests/fixtures/web/                    multi-file HTML/CSS/JS/JSON fixture
tests/header_check.cpp                 proves the public header is standalone
.github/workflows/ci.yml               Linux/Windows/macOS CI
CMakeLists.txt                         build + CTest
```

## Requirements

Common:

- CMake 3.20+ and a C++20 compiler
- `nlohmann_json` 3.11+ (found with `find_package`, or fetched automatically)

Linux:

- `pkg-config`, GTK3 development files, WebKitGTK 4.1 (or 4.0) development files
- Ninja and `xvfb` for headless tests

```sh
sudo apt-get install -y cmake ninja-build g++ pkg-config \
  libgtk-3-dev libwebkit2gtk-4.1-dev nlohmann-json3-dev xvfb
```

Windows:

- Visual Studio 2022 (MSVC) and CMake 3.20+
- Windows 10/11 with the WebView2 Runtime for running apps
- No manual WebView2 SDK setup: CMake downloads the official
  `Microsoft.Web.WebView2` NuGet package and links
  `WebView2LoaderStatic.lib` automatically.

macOS:

- Xcode Command Line Tools (Clang, Objective-C++/ARC)
- Cocoa and WebKit frameworks (provided by the SDK)
- CMake 3.20+

The asset packer uses only the C++ standard library. If `nlohmann_json` is not
installed, CMake falls back to `FetchContent` with `v3.11.3`.

## Build

### Linux

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

Warning-clean Release:

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHUPA_WERROR=ON
cmake --build build-release
```

### Windows

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug --parallel
```

### macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCHUPA_WERROR=ON
cmake --build build --parallel
```

The macOS build enables Objective-C++ and compiles the backend with
`-fobjc-arc`.

### CI

`.github/workflows/ci.yml` runs:

- Linux: Debug and Release (`-DCHUPA_WERROR=ON`) builds plus all five CTest
  tests under Xvfb.
- Windows: full MSVC build of `chupa_core`, `chupa_packer`, and all tests,
  including the automatic WebView2 NuGet download; runs the header test.
- macOS: full Clang/ARC build with `-DCHUPA_WERROR=ON`; runs the header test.

## Test

```sh
xvfb-run -a ctest --test-dir build --output-on-failure
```

The test suite covers:

- `chupa_header_self_contained`: compiles the public header with no OS/toolkit
  include paths and checks the M4 API signatures.
- `chupa_smoke_test`: HTML posts `"ping"`, C++ updates the DOM with `eval_js`
  and receives `"pong"`, then quits cleanly.
- `chupa_ipc_test`: typed `add`, `void`, `std::string` (quotes/newlines/
  Unicode), `std::vector` arguments and returns, `bind_raw`, unknown-command
  and throwing-command rejections, argument-count/type errors, JS -> C++
  and C++ -> JS events, and `unlisten()`.
- `chupa_assets_test`: embeds `tests/fixtures/web/` with `chupa_embed_assets`,
  navigates to `chupa://app/index.html`, and verifies HTML loading, CSS
  computed style, an ES-module import, `fetch("chupa://app/data.json")`,
  root-path normalization, manually registered assets, `window.chupa.invoke()`,
  and clean missing-asset failure.
- `chupa_window_test`: exercises every M4 window control and `open_devtools()`
  without warnings or crashes.

On Windows and macOS, CI builds every target and runs the non-GUI
`chupa_header_self_contained` test:

```powershell
ctest --test-dir build -C Debug -R chupa_header_self_contained --output-on-failure
```

```sh
ctest --test-dir build -R chupa_header_self_contained --output-on-failure
```

## Window controls & DevTools

```cpp
#include <chupa/app.hpp>

int main() {
  chupa::AppConfig config;
  config.title = "Chupa Pro";
  config.width = 1100;
  config.height = 720;
  config.resizable = true;
  config.decorations = true;  // false for a frameless window
  config.devtools = true;     // enable the platform inspector
  config.min_width = 480;
  config.min_height = 320;

  chupa::App app(config);
  chupa::Window& window = app.window();

  window.set_title("Chupa Pro - Dashboard");
  window.set_size(1200, 800);
  window.set_min_size(480, 320);
  window.set_resizable(true);
  window.set_decorations(true);

  window.show();
  window.center();
  window.open_devtools();

  app.run();
  return 0;
}
```

`minimize()`, `maximize()`, and `center()` are also available on both
`chupa::Window` and `chupa::App`. On Linux the inspector is the WebKit
Inspector; on Windows it is the WebView2 DevTools window; on macOS the
`WKWebView` developer extras are enabled and `open_devtools()` makes a
best-effort attempt to show the inspector.

## Embedding a web frontend

Add the asset helper after creating your executable:

```cmake
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE chupa::core)

chupa_embed_assets(TARGET my_app DIR dist)
# or: chupa_embed_assets(TARGET my_app DIR dist NAMESPACE my_assets)
```

The generated header is `chupa_assets.hpp`. Its default namespace is
`chupa_assets`, and it declares `chupa::AssetBundle make_assets();`:

```cpp
#include <chupa/app.hpp>

#include "chupa_assets.hpp"

int main() {
  chupa::App app({.title = "My Chupa App", .width = 1000, .height = 700});
  app.set_assets(chupa_assets::make_assets());

  app.window().navigate("chupa://app/index.html");
  app.window().show();
  app.run();
  return 0;
}
```

Inside `dist/`, normal web URLs work:

```html
<link rel="stylesheet" href="chupa://app/style.css">
<script type="module" src="chupa://app/app.js"></script>
```

```js
const response = await fetch("chupa://app/data.json");
const data = await response.json();

const answer = await window.chupa.invoke("add", [20, 22]);
```

`chupa://app/` and `chupa://app` resolve to `/index.html`. Query strings and
fragments are ignored during lookup, and missing assets fail cleanly. To serve
a single-page app, enable the optional fallback:

```cpp
chupa::AssetBundle bundle = chupa_assets::make_assets();
bundle.set_spa_fallback(true);
app.set_assets(std::move(bundle));
```

Manual assets are useful for tests and small inline resources:

```cpp
app.register_asset("/hello.txt", std::string("hello"), "text/plain");

const std::vector<std::uint8_t> bytes = {0x89, 0x50, 0x4e, 0x47};
app.register_asset("/logo.png", bytes, "image/png");
```

The packer can also be run directly:

```sh
chupa_packer --input dist \
  --output-cpp build/assets.cpp \
  --output-hpp build/assets.hpp \
  --namespace my_assets
```

## IPC example

```cpp
#include <chupa/app.hpp>

#include <string>

int main() {
  chupa::App app({.title = "Chupa IPC", .width = 800, .height = 600});
  chupa::Window& window = app.window();

  window.bind("add", [](int a, int b) { return a + b; });
  window.bind("greet", [](std::string name) { return "Hello, " + name; });

  auto handle = app.listen("from-js", [&](std::string payload) {
    app.emit("to-js", "C++ received: " + payload);
  });

  window.set_html(R"(
    <!doctype html>
    <html><body>
      <div id="out"></div>
      <script>
        (async () => {
          document.getElementById("out").textContent =
            await window.chupa.invoke("add", [20, 22]);

          const unlisten = window.chupa.listen("to-js", (payload) => {
            console.log(payload);
            unlisten();
          });

          window.chupa.emit("from-js", "hello");
        })();
      </script>
    </body></html>
  )");

  window.show();
  app.run();
  return 0;
}
```

JavaScript argument conventions:

```js
await window.chupa.invoke("add", [20, 22]);       // positional arguments
await window.chupa.invoke("greet", "Ada");        // one non-array argument
await window.chupa.invoke("sum", [1, 2, 3, 4]);   // one array argument
await window.chupa.invoke("sum", [[1, 2, 3, 4]]); // also one array argument
```

## License

Licensed under either of

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))
- MIT license ([LICENSE-MIT](LICENSE-MIT))

at your option.
