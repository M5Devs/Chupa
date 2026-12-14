<p align="center">
  <img src="assets/chupa-logo.svg" alt="Chupa lollipop logo" width="220" />
</p>

<h1 align="center">Chupa</h1>

<p align="center"><strong><em>Sucks way less RAM than Electron!</em></strong></p>

<p align="center">
  <a href="https://github.com/M5Devs/Chupa/actions/workflows/ci.yml">
    <img src="https://github.com/M5Devs/Chupa/actions/workflows/ci.yml/badge.svg" alt="CI status" />
  </a>
  <a href="#license">
    <img src="https://img.shields.io/badge/license-Apache--2.0%20OR%20MIT-blue.svg" alt="License: Apache-2.0 OR MIT" />
  </a>
</p>

Chupa is a lightweight C++20 desktop framework in the spirit of Tauri, but
native C++20 with a small, stable public API and platform backends hidden
behind a Pimpl. It ships a GTK3 + WebKitGTK backend on Linux, Win32 + WebView2
on Windows, Cocoa + WKWebView on macOS, and an Android NDK JNI WebView backend.

Milestone 5 added the pure-C++20 `chupa` CLI, ready-to-build `vanilla`,
`svelte-ts`, and `astro` project templates, TypeScript `chupa.d.ts` bindings,
and the lollipop logo above. Milestone 6 adds the Android NDK backend, a
minimal Java Activity host, `chupa android init` scaffolding, and Android CI.
Milestone 7 upgrades IPC to Tauri v2 parity with origin/ACL scoping,
high-speed binary `chupa://__ipc/` fetch requests, and thread-safe streaming
channels. Milestone 8 adds an extensible `chupa::Plugin` architecture plus
native dialogs, clipboard access, and single-instance forwarding.

Dual-licensed under [Apache-2.0](LICENSE-APACHE) OR [MIT](LICENSE-MIT).

## Quickstart

### Use Chupa as a CMake library

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
  chupa
  GIT_REPOSITORY https://github.com/M5Devs/Chupa.git
  GIT_TAG main
)
FetchContent_MakeAvailable(chupa)

add_executable(my_app src/main.cpp)
target_link_libraries(my_app PRIVATE chupa::core)
chupa_embed_assets(TARGET my_app DIR dist NAMESPACE app_assets)
```

```cpp
#include <chupa/app.hpp>

#include "chupa_assets.hpp"

int main() {
  chupa::App app({.title = "My Chupa App", .width = 1000, .height = 700});
  app.set_assets(app_assets::make_assets());
  app.window().navigate("chupa://app/index.html");
  app.window().show();
  app.run();
  return 0;
}
```

### Create and run an app with the CLI

```sh
git clone https://github.com/M5Devs/Chupa.git
cmake -S Chupa -B Chupa/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build Chupa/build --target chupa

./Chupa/build/chupa init my-app --template svelte-ts
cd my-app
npm --prefix frontend install
../Chupa/build/chupa dev
../Chupa/build/chupa build
```

`chupa build` writes a standalone executable under `build/release/` with the
frontend embedded. `chupa dev` starts the Vite/Astro dev server, builds a
dev-only C++ binary, launches it with `--dev-url`, and stops the dev server
when the window closes.

Prefer no Node.js? The default template is plain HTML/CSS/JS:

```sh
chupa init my-vanilla-app
chupa dev --dir my-vanilla-app
chupa build --dir my-vanilla-app
```

On Windows, use the path to the built CLI (for example
`Chupa\build\Debug\chupa.exe`). The generated project works with the
default Visual Studio generator.

### TypeScript bindings

The `svelte-ts` and `astro` templates include `frontend/src/chupa.d.ts`:

```ts
const message = await window.chupa.invoke<string>("greet", ["Ada"]);

const unlisten = window.chupa.listen("tick", (payload) => {
  console.log("C++ event:", payload);
});

window.chupa.emit("ready", { at: Date.now() });
window.chupa.postMessage("raw message for on_message()");
```

`invoke` returns a `Promise`, `listen` returns an unsubscribe function, and
`emit`/`postMessage` are fire-and-forget.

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
  Linux runs all eight CTest tests under Xvfb; Windows and macOS build the CLI
  and run the header and CLI tests.

### CLI & templates (M5)

- `chupa` is a standalone C++20 executable (no framework link) built from
  `tools/chupa_cli.cpp` and `tools/process.cpp`.
- `tools/process.hpp` / `tools/process.cpp` provide a small cross-platform
  process API: POSIX `fork`/`execvp`/`waitpid`/`kill` with process groups, and
  Win32 `CreateProcessA`/`WaitForSingleObject`/`TerminateProcess`. Shell
  commands run through `/bin/sh -c` on POSIX and `cmd.exe /C` on Windows so
  `npm` scripts work on every platform.
- `chupa init <name>` generates `chupa.json`, `CMakeLists.txt`,
  `src/main.cpp`, `.gitignore`, and a template-specific `frontend/`.
  `--template` accepts `vanilla` (default), `svelte-ts`, or `astro`.
  `--dev-url <url>` bakes an initial development URL into `src/main.cpp`.
- Generated `CMakeLists.txt` supports
  `-DCHUPA_SOURCE_DIR=<path>` for local/offline builds, otherwise fetches
  Chupa from GitHub with `FetchContent`. It calls `chupa_embed_assets()` unless
  `-DCHUPA_DEV_ONLY=ON` is set.
- Generated `src/main.cpp` parses runtime `--dev-url` and `--smoke-test`,
  sets `config.devtools = true` when a dev URL is present, navigates to the dev
  server, or loads `chupa://app/index.html` from embedded assets. It registers
  an example `app.bind("greet", ...)` command.
- `chupa dev [--dir <path>]` reads `chupa.json`, starts `dev_cmd` in the
  background when present, builds a Debug app with `CHUPA_DEV_ONLY=ON`,
  launches it with `--dev-url`, and terminates the dev-server process group
  when the window closes. Vanilla projects build with embedded assets and do
  not need Node.js.
- `chupa build [--dir <path>]` runs `build_cmd` when present, then configures
  and builds the C++ project in Release mode with `CHUPA_DEV_ONLY=OFF`, so the
  chosen `dist_dir` is embedded into one standalone executable.
- `vanilla` ships `index.html`, `style.css`, and `app.js` using
  `window.chupa.invoke("greet", ...)`.
- `svelte-ts` ships Vite + Svelte + TypeScript configuration,
  `src/App.svelte`, `src/main.ts`, and a complete `src/chupa.d.ts`.
- `astro` ships Astro + TypeScript configuration,
  `src/pages/index.astro`, and the same `src/chupa.d.ts`.
- `tests/cli_test.cpp` checks `--help`, `--version`, all three templates,
  `chupa android init` output, and configures, builds, and runs a generated
  vanilla app against `-DCHUPA_SOURCE_DIR=<repo_root>`.

### Android NDK (M6)

- `src/platform/android/webview_android.cpp` implements the Android backend
  with JNI and `android/log.h`. The public `include/chupa/app.hpp` remains
  completely free of `<jni.h>` and NDK headers; `chupa_header_self_contained`
  still compiles it in isolation.
- Android builds link `log` and `android`, target API 24+, and use
  `arm64-v8a` by default. CMake skips the host-only `chupa` CLI,
  `chupa_packer`, and desktop tests when `CMAKE_CROSSCOMPILING` is true, so
  `-DCHUPA_WERROR=ON` works out of the box with the NDK toolchain.
- `android/java/dev/chupa/ChupaActivity.java` is the minimal host Activity. It
  creates the `WebView`, installs the `__chupaAndroid` `@JavascriptInterface`,
  calls `nativeInit`, and forwards `chupa://` requests to
  `nativeResolveAsset(url)`. The native side returns `{MIME type, byte[]}` and
  Java builds a `WebResourceResponse` with the exact MIME type, or a 404.
- The JS shim routes `window.chupa.postMessage(...)` to
  `__chupaAndroid.postMessage(...)`, then into `IpcRouter`. `eval_js` is
  marshalled through `Activity.runOnUiThread` and
  `WebView.evaluateJavascript`. `open_devtools` maps to
  `WebView.setWebContentsDebuggingEnabled`, `set_title` maps to
  `Activity.setTitle`, and desktop-only resize/frameless methods are clean
  no-ops.
- The JNI bridge attaches/detaches worker threads, holds global references to
  the Activity and WebView, copies message callbacks before invoking them, and
  releases global references in `nativeDestroy` and the native state
  destructor. The generated app entry is exported as `chupa_android_main` and
  started from `nativeInit`.
- `chupa android init [--dir <path>]` adds an `android/` Gradle project to an
  existing app: `settings.gradle.kts`, root `build.gradle.kts`,
  `app/build.gradle.kts` with `externalNativeBuild { cmake { ... } }`,
  `AndroidManifest.xml`, `ChupaActivity.java`, and pre-generated
  `chupa_assets.cpp`/`.hpp`. The Gradle CMake path points at the app's root
  `CMakeLists.txt`; the shared library is `libchupa_app.so`.
- `chupa init <name> --android` creates the app and the Android host in one
  step. Pre-generated assets avoid needing a host `chupa_packer` during the
  NDK build. For custom asset pipelines, `chupa_embed_assets` accepts
  `-DCHUPA_PACKER_EXECUTABLE=<host packer>` or explicit
  `CPP`/`HPP` files.

### IPC v2: ACL, binary fetch, and channels (M7)

- Commands are origin-scoped by default. Trusted local origins are
  `chupa://app`, `chupa://localhost`, and `null`/`about:blank` (used by
  `set_html`). Add a development origin with
  `app.allow_dev_origin("http://localhost:5173")`, or replace the default
  policy with `app.set_default_ipc_policy(...)`.
- Every command can use a per-command policy:
  ```cpp
  app.bind("admin", [] { return "ok"; },
           chupa::CommandOptions{{"https://trusted.example"}});
  app.bind("open", [] { return 42; },
           chupa::CommandOptions{{}, true});
  ```
  An untrusted origin receives a rejection with the exact message
  `"permission denied"`; the platform backends pass the active page URL into
  `IpcRouter`, which normalizes it to a scheme/host/port origin.
- On desktop `chupa://` pages, `window.chupa.invoke()` uses
  `fetch("chupa://__ipc/<cmd>", { method: "POST", body: JSON.stringify(args) })`.
  Linux reads the POST body with `webkit_uri_scheme_request_get_http_body()`,
  Windows reads the WebView2 request `IStream`, and macOS reads
  `NSURLRequest.HTTPBody`. Responses use `application/json` or
  `application/octet-stream` and return `403` for ACL failures.
- Commands may return raw `chupa::Binary` bytes:
  ```cpp
  window.bind("get_bytes", [] {
    return chupa::Binary{{0, 1, 2, 3, 255, 42}};
  });
  ```
  On the fetch path JavaScript receives a real `ArrayBuffer`. On the
  `postMessage` fallback (HTTP, file, about:blank, Android) the shim decodes a
  Base64 marker into an `ArrayBuffer` as well.
- Streaming channels are thread-safe:
  ```cpp
  window.bind("progress", [](chupa::Channel channel) {
    std::thread([channel]() mutable {
      for (int i = 1; i <= 3; ++i) {
        channel.send(i);  // JSON, string, or chupa::Binary chunks
      }
      channel.close();
    }).detach();
  });
  ```
  ```js
  const ch = window.chupa.createChannel(
    (data) => console.log("chunk", data),
    () => console.log("closed"));
  await window.chupa.invoke("progress", [ch.id]);
  ```
  `chupa::Channel` is copyable/movable and backed by `std::shared_ptr` state;
  sends from any thread are marshalled onto the WebView UI thread. Commands can
  accept a `chupa::Channel` argument directly, or use
  `app.get_channel(id)` / `window.get_channel(id)`.
- Android keeps `window.__chupaAndroid.postMessage` as the primary request
  path because Android `WebResourceRequest` does not expose POST bodies. The
  Java host still passes `webView.getUrl()` into `nativeOnMessage`, so the same
  ACL checks apply.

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
src/platform/android/webview_android.cpp  Android NDK JNI WebView backend
android/java/dev/chupa/ChupaActivity.java Android Activity + chupa:// host
tools/chupa_packer.cpp                 zero-dependency build-time asset packer
tools/chupa_cli.cpp                    pure-C++20 init/dev/build CLI
tools/process.hpp / tools/process.cpp  cross-platform process execution
cmake/ChupaAssets.cmake                chupa_embed_assets() helper
assets/chupa-logo.svg                  lollipop + browser + C++ logo
tests/smoke_test.cpp                   M1 ping/pong smoke test
tests/ipc_test.cpp                     end-to-end invoke/error/event test
tests/ipc_v2_test.cpp                  ACL, binary fetch, and channel test
tests/assets_test.cpp                  end-to-end chupa:// + embedded assets test
tests/window_test.cpp                  window controls and DevTools test
tests/cli_test.cpp                     CLI help/version/templates/Android/generated-app test
tests/fixtures/web/                    multi-file HTML/CSS/JS/JSON fixture
tests/header_check.cpp                 proves the public header is standalone
.github/workflows/ci.yml               Linux/Android/Windows/macOS CI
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

- Visual Studio 2022+ (MSVC) and CMake 3.20+
- Windows 10/11 with the WebView2 Runtime for running apps
- No manual WebView2 SDK setup: CMake downloads the official
  `Microsoft.Web.WebView2` NuGet package and links
  `WebView2LoaderStatic.lib` automatically.

macOS:

- Xcode Command Line Tools (Clang, Objective-C++/ARC)
- Cocoa and WebKit frameworks (provided by the SDK)
- CMake 3.20+

Android:

- Android NDK r27+ and CMake 3.20+
- API 24+ and `arm64-v8a` for the default build
- Gradle/AGP only for assembling an APK; `chupa_core` can be built directly
  with the NDK toolchain

The asset packer and `chupa` CLI use only C++20 and `nlohmann_json`. Node.js
18+ and npm are needed only for the `svelte-ts` and `astro` templates. If
`nlohmann_json` is not installed, CMake falls back to `FetchContent` with
`v3.11.3`.

## Build

### Linux

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
# CLI only:
cmake --build build --target chupa
```

Warning-clean Release:

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHUPA_WERROR=ON
cmake --build build-release
```

### Windows

```powershell
cmake -S . -B build -A x64
cmake --build build --config Debug --parallel
```

### macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCHUPA_WERROR=ON
cmake --build build --parallel
```

The macOS build enables Objective-C++ and compiles the backend with
`-fobjc-arc`. The `chupa` CLI is built by default on all desktop platforms.

### Android

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk
cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24 \
  -DCMAKE_BUILD_TYPE=Release \
  -DCHUPA_WERROR=ON
cmake --build build-android --target chupa_core --parallel
```

For a generated app with an Android host:

```sh
chupa init my-mobile-app --android
cd my-mobile-app
chupa android init --dir .
cd android
gradle :app:assembleDebug
```

`chupa android init` is also available for an existing project. The generated
Gradle project uses the root `CMakeLists.txt` through `externalNativeBuild`
and packages the pre-generated assets without needing a host packer.

### CI

`.github/workflows/ci.yml` runs:

- Linux: Debug and Release (`-DCHUPA_WERROR=ON`) builds plus all six CTest
  tests under Xvfb, including the generated-app CLI test.
- Windows: full MSVC build with `-DCHUPA_WERROR=ON` of `chupa_core`,
  `chupa_packer`, `chupa`, and all tests, including the automatic WebView2
  NuGet download; runs the header and CLI tests.
- macOS: full Clang/ARC build with `-DCHUPA_WERROR=ON`; runs the header and CLI
  tests.
- Android: configures `chupa_core` for `arm64-v8a`, API 24, Release, and
  `-DCHUPA_WERROR=ON` with the NDK toolchain, then builds the core target.

## CLI reference

### `chupa init`

```sh
chupa init my-app
chupa init my-svelte-app --template svelte-ts
chupa init my-astro-app --template astro
chupa init my-live-app --dev-url http://localhost:5173
chupa init my-mobile-app --android
```

`init` creates a new directory and refuses to overwrite a non-empty one. The
default template is `vanilla`. `--dev-url` is optional and becomes the
generated app's initial dev URL (with DevTools enabled); `chupa dev` can also
pass a runtime `--dev-url` without regenerating the project. `--android` also
scaffolds the `android/` Gradle host.

### `chupa android init`

```sh
chupa android init
chupa android init --dir path/to/app
```

Adds or refreshes the `android/` Gradle host for an existing project. It reads
`chupa.json` when present, writes the Activity, manifest, Gradle files, and
pre-generated assets, and leaves the app's root `CMakeLists.txt` and
`src/main.cpp` as the build entry points.

### `chupa dev`

```sh
chupa dev
chupa dev --dir path/to/app
chupa dev --dir path/to/app --smoke-test
```

`dev` reads `chupa.json` from the project directory, starts `dev_cmd` in the
background when it is set, builds a Debug app, and launches it. For
`svelte-ts`/`astro` the app is built with `-DCHUPA_DEV_ONLY=ON` and navigated
to `dev_url`; for `vanilla` the frontend is embedded and no Node.js process is
needed. The dev server is terminated when the window closes. `--smoke-test` is
a convenience for automation: the generated app quits itself after two
seconds.

### `chupa build`

```sh
chupa build
chupa build --dir path/to/app
```

`build` runs `build_cmd` when present (for example
`npm --prefix frontend run build`), verifies `dist_dir` exists, then configures
and builds the C++ app in Release mode with `CHUPA_DEV_ONLY=OFF`. The resulting
executable under `build/release/` contains the frontend and needs no external
asset directory.

### `chupa.json`

```json
{
  "name": "my-app",
  "title": "My App",
  "width": 1000,
  "height": 700,
  "dev_url": "http://localhost:5173",
  "dev_cmd": "npm --prefix frontend run dev",
  "build_cmd": "npm --prefix frontend run build",
  "dist_dir": "frontend/dist"
}
```

For a vanilla project, `dev_cmd` and `build_cmd` are empty and `dist_dir` is
`frontend`. Generated projects support local/offline builds with
`-DCHUPA_SOURCE_DIR=/path/to/Chupa`; without it, CMake uses `FetchContent` from
`https://github.com/M5Devs/Chupa.git`.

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
- `chupa_ipc_v2_test`: verifies trusted `chupa://app` and about:blank
  commands, rejects an untrusted `file://` origin with `"permission denied"`,
  accepts an explicitly allowed `file://` origin, checks a binary
  `ArrayBuffer` against exact C++ bytes on both the fetch and postMessage
  fallback paths, and verifies three ordered channel chunks followed by
  `on_close`.
- `chupa_window_test`: exercises every M4 window control and `open_devtools()`
  without warnings or crashes.
- `chupa_cli_test`: checks `chupa --help` / `--version`, runs `chupa init` for
  `vanilla`, `svelte-ts`, and `astro`, verifies every expected file (including
  `chupa.d.ts`), then configures and builds a generated vanilla app with
  `-DCHUPA_SOURCE_DIR=<repo_root>` and runs it under Xvfb with `--smoke-test`.

On Windows and macOS, CI builds every target and runs the header and CLI
tests:

```powershell
ctest --test-dir build -C Debug -R "chupa_(header_self_contained|cli_test)" --output-on-failure
```

```sh
ctest --test-dir build -R "chupa_(header_self_contained|cli_test)" --output-on-failure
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

### Plugins: dialogs, clipboard & single instance (M8)

Chupa plugins are ordinary C++ classes with an optional lifecycle:

```cpp
#include <chupa/app.hpp>
#include <chupa/plugins.hpp>

class MyPlugin final : public chupa::Plugin {
 public:
  std::string_view name() const override { return "my-plugin"; }

  void on_register(chupa::App& app) override {
    app.bind("my-plugin|ping", [] { return std::string("pong"); });
  }

  void on_shutdown(chupa::App&) override {
    // Release resources while the Window is still alive.
  }
};

int main() {
  chupa::App app({.title = "Plugins", .width = 900, .height = 640});

  app.add_plugin<chupa::plugins::DialogPlugin>();
  app.add_plugin<chupa::plugins::ClipboardPlugin>();
  app.add_plugin<chupa::plugins::SingleInstancePlugin>(
      "com.example.my-app", std::vector<std::string>{"--opened"});
  app.add_plugin<MyPlugin>();

  app.window().set_html("<h1>Chupa plugins</h1>");
  app.window().show();
  app.run();
}
```

`add_plugin()` takes ownership and calls `on_register()` immediately. Plugins
shut down in reverse registration order from `App`'s destructor, before the
window is destroyed. `app.add_plugin<T>(args...)` is a convenience overload
that returns a `T&`.

All built-in commands use the M7 trusted-origin default ACL. They are available
to `chupa://app` and other trusted local origins, but not to arbitrary
`file://`, `http://`, or remote pages unless the application explicitly adds
that origin with `allow_dev_origin()`.

#### Dialogs

```js
const file = await window.chupa.invoke("plugin:dialog|open_file", [{
  title: "Choose a document",
  default_path: "/home/me/Documents",
  filters: [
    { name: "Text", patterns: ["*.txt", "*.md"] },
    { name: "Images", extensions: ["png", "jpg"] },
  ],
}]);

const destination = await window.chupa.invoke("plugin:dialog|save_file", [{
  title: "Export",
  default_path: "report.txt",
}]);

const folder = await window.chupa.invoke("plugin:dialog|open_folder", [{
  title: "Choose a folder",
}]);

if (file === null) {
  // The user cancelled.
}
```

Linux uses `GtkFileChooserNative` (falling back to the GTK file chooser
implementation), Windows uses `IFileOpenDialog` / `IFileSaveDialog`, macOS uses
`NSOpenPanel` / `NSSavePanel`, and Android returns `"unsupported on Android"`.

#### Clipboard

```js
await window.chupa.invoke("plugin:clipboard|write_text", ["hello chupa"]);
const text = await window.chupa.invoke("plugin:clipboard|read_text", []);
```

Linux uses the GTK `GDK_SELECTION_CLIPBOARD`, Windows uses
`CF_UNICODETEXT` with UTF-8/UTF-16 conversion, macOS uses
`NSPasteboard.generalPasteboard`, and Android returns
`"unsupported on Android"`.

#### Single instance

```cpp
auto& single = app.add_plugin<chupa::plugins::SingleInstancePlugin>(
    "com.example.my-app", std::vector<std::string>(argv + 1, argv + argc));
if (!single.is_primary()) {
  return 0;  // Another instance is running; args were forwarded to it.
}

// In the page:
// window.chupa.listen("single-instance", (payload) => {
//   console.log(payload.args);
// });
```

The primary process holds an OS lock and listens for forwarded arguments. On
POSIX this is `flock` plus an `AF_UNIX` socket in `$XDG_RUNTIME_DIR` (or the
temporary directory); on Windows it is `CreateMutexW` plus a named pipe.
Android uses a compile-safe no-op. The primary emits a `"single-instance"`
event with `{ args: string[] }` whenever a secondary instance starts. Secondary
instances can exit cleanly after checking `is_primary()`.

`chupa::SingleInstanceGuard` can be used directly without the plugin:

```cpp
chupa::plugins::SingleInstanceGuard guard("com.example.my-app",
                                          std::vector<std::string>{"--foo"});
if (guard.is_primary()) {
  guard.set_callback([](std::vector<std::string> args) {
    // args were forwarded by a secondary instance.
  });
}
```

## License

Licensed under either of

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))
- MIT license ([LICENSE-MIT](LICENSE-MIT))

at your option.
