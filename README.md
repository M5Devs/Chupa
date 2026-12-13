# Chupa

Chupa is a lightweight C++20 desktop framework in the spirit of Tauri, but
native C++20 with a small, stable public API and a platform backend hidden
behind a Pimpl. **Milestone 1** ships the core library and a Linux backend
built on GTK3 + WebKitGTK. **Milestone 2** adds a Tauri-inspired, type-safe IPC
and event system with Promise-based `invoke` and bidirectional `emit`/`listen`.
**Milestone 3** adds a `chupa://` custom protocol and a pure-C++ build-time
asset bundler, so a multi-file web frontend ships inside one executable.

Dual-licensed under [Apache-2.0](LICENSE-APACHE) OR [MIT](LICENSE-MIT).

## Features

### Core (M1)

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

## Layout

```
include/chupa/app.hpp                  public App/Window API (no GTK/WebKit)
include/chupa/assets.hpp               toolkit-free Asset/AssetBundle API
include/chupa/ipc.hpp                  platform-agnostic IpcRouter API
src/assets.cpp                         normalization, MIME inference, storage
src/ipc/router.cpp                     IPC command/event router and JS shim
src/platform/linux/webview_linux.cpp   GTK3 + WebKitGTK backend + chupa:// handler
tools/chupa_packer.cpp                 zero-dependency build-time asset packer
cmake/ChupaAssets.cmake                chupa_embed_assets() helper
tests/smoke_test.cpp                   M1 ping/pong smoke test
tests/ipc_test.cpp                     end-to-end invoke/error/event test
tests/assets_test.cpp                  end-to-end chupa:// + embedded assets test
tests/fixtures/web/                    multi-file HTML/CSS/JS/JSON fixture
tests/header_check.cpp                 proves the public header is standalone
CMakeLists.txt                         build + CTest
```

## Requirements

- CMake 3.20+, Ninja, a C++20 compiler
- `pkg-config`, GTK3 development files, WebKitGTK 4.1 (or 4.0) development files
- `nlohmann_json` 3.11+ (found with `find_package`, or fetched automatically)
- `xvfb` for headless test runs

The asset packer uses only the C++ standard library.

On Debian/Ubuntu:

```sh
sudo apt-get install -y cmake ninja-build g++ pkg-config \
  libgtk-3-dev libwebkit2gtk-4.1-dev nlohmann-json3-dev xvfb
```

If `nlohmann_json` is not installed, CMake falls back to `FetchContent` with
`v3.11.3`.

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

The test suite covers:

- `chupa_header_self_contained`: compiles the public header with no GTK/WebKit
  include paths.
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
