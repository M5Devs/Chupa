#include "process.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char* kVersion = "0.1.0";
constexpr const char* kDefaultRepo = "https://github.com/M5Devs/Chupa.git";

struct InitOptions {
  std::string name;
  std::string template_name = "vanilla";
  std::string dev_url;
  bool android = false;
};

struct ProjectConfig {
  std::string name;
  std::string title;
  std::string dev_url;
  std::string dev_cmd;
  std::string build_cmd;
  std::string dist_dir;
  int width = 1000;
  int height = 700;
};

void print_usage(std::ostream& out) {
  out << "Chupa CLI " << kVersion << "\n\n"
      << "Usage:\n"
      << "  chupa init <project_name> [--template vanilla|svelte-ts|astro]\n"
      << "                            [--dev-url <url>] [--android]\n"
      << "  chupa android init [--dir <path>]\n"
      << "  chupa dev [--dir <path>]\n"
      << "  chupa build [--dir <path>]\n"
      << "  chupa --help\n"
      << "  chupa --version\n\n"
      << "Templates:\n"
      << "  vanilla    Inline HTML/CSS/JS, no Node.js required (default)\n"
      << "  svelte-ts  Svelte + TypeScript + Vite\n"
      << "  astro      Astro + TypeScript\n";
}

void print_version(std::ostream& out) { out << "chupa " << kVersion << "\n"; }

std::string replace_all(std::string text, std::string_view needle,
                        std::string_view replacement) {
  if (needle.empty()) {
    return text;
  }
  std::size_t position = 0;
  while ((position = text.find(needle, position)) != std::string::npos) {
    text.replace(position, needle.size(), replacement);
    position += replacement.size();
  }
  return text;
}

std::string html_escape(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (const char c : value) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      default:
        out.push_back(c);
        break;
    }
  }
  return out;
}

std::string cpp_string_literal(std::string_view value) {
  std::string out;
  out.reserve(value.size() + 2);
  out.push_back('"');
  for (const unsigned char c : value) {
    switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c >= 0x20 && c < 0x7f) {
          out.push_back(static_cast<char>(c));
        } else {
          out.push_back('\\');
          out.push_back(static_cast<char>('0' + ((c >> 6) & 7)));
          out.push_back(static_cast<char>('0' + ((c >> 3) & 7)));
          out.push_back(static_cast<char>('0' + (c & 7)));
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

std::string sanitize_identifier(std::string_view value) {
  std::string out;
  out.reserve(value.size() + 4);
  for (const char c : value) {
    const bool valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                       c == '.';
    out.push_back(valid ? c : '_');
  }
  if (out.empty()) {
    out = "chupa_app";
  }
  if (out.front() >= '0' && out.front() <= '9') {
    out.insert(out.begin(), '_');
  }
  if (out == "chupa" || out == "chupa_core" || out == "chupa_packer" ||
      out == "chupa_cli_test" || out == "chupa_assets_test" ||
      out == "chupa_header_check") {
    out += "_app";
  }
  return out;
}

bool write_file(const fs::path& path, std::string_view content,
                std::string& error) {
  const fs::path parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec) {
      error = "cannot create " + parent.string() + ": " + ec.message();
      return false;
    }
  }

  std::ofstream out(path, std::ios::binary);
  if (!out) {
    error = "cannot open " + path.string() + " for writing";
    return false;
  }
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  if (!out) {
    error = "cannot write " + path.string();
    return false;
  }
  return true;
}

std::string join_argv(const std::vector<std::string>& argv) {
  std::string out;
  for (const std::string& arg : argv) {
    if (!out.empty()) {
      out.push_back(' ');
    }
    if (arg.find_first_of(" \t\"") == std::string::npos) {
      out += arg;
    } else {
      out.push_back('"');
      out += arg;
      out.push_back('"');
    }
  }
  return out;
}

bool run_command(const std::vector<std::string>& argv, const fs::path& cwd,
                 std::string& error) {
  std::cout << "> " << join_argv(argv) << "\n";
  const int code = chupa::process::run(argv, {cwd.string()}, error);
  if (code != 0) {
    if (error.empty()) {
      error = "command failed with exit code " + std::to_string(code);
    }
    return false;
  }
  return true;
}

bool run_shell_command(std::string_view command, const fs::path& cwd,
                       std::string& error) {
  std::cout << "> " << command << "\n";
  const int code = chupa::process::run_shell(command, {cwd.string()}, error);
  if (code != 0) {
    if (error.empty()) {
      error = "command failed with exit code " + std::to_string(code);
    }
    return false;
  }
  return true;
}

void stop_background(std::unique_ptr<chupa::process::ChildProcess>& child) {
  if (!child) {
    return;
  }
  child->terminate();
  int code = 0;
  if (!child->wait_for(3000, code)) {
    child->kill();
    (void)child->wait();
  }
  child.reset();
}

std::string environment_value(const char* name) {
#if defined(_MSC_VER)
  char* value = nullptr;
  std::size_t length = 0;
  if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
    return {};
  }
  std::string result(value);
  std::free(value);
  return result;
#else
  if (const char* value = std::getenv(name)) {
    return value;
  }
  return {};
#endif
}

fs::path find_source_dir(const char* argv0) {
  const std::string env_source = environment_value("CHUPA_SOURCE_DIR");
  if (!env_source.empty()) {
    const fs::path candidate(env_source);
    std::error_code ec;
    if (fs::exists(candidate / "CMakeLists.txt", ec) &&
        fs::exists(candidate / "include" / "chupa" / "app.hpp", ec)) {
      return fs::weakly_canonical(candidate, ec);
    }
  }

  std::error_code ec;
  const fs::path executable = fs::weakly_canonical(fs::absolute(argv0, ec), ec);
  if (!ec) {
    const fs::path candidate = executable.parent_path().parent_path();
    if (fs::exists(candidate / "CMakeLists.txt", ec) &&
        fs::exists(candidate / "include" / "chupa" / "app.hpp", ec)) {
      return candidate;
    }
  }
  return {};
}

bool find_executable(const fs::path& build_dir, const std::string& name,
                     fs::path& executable) {
  const std::vector<fs::path> candidates = {
      build_dir / name,
      build_dir / (name + ".exe"),
      build_dir / "Debug" / name,
      build_dir / "Debug" / (name + ".exe"),
      build_dir / "Release" / name,
      build_dir / "Release" / (name + ".exe"),
      build_dir / "RelWithDebInfo" / name,
      build_dir / "RelWithDebInfo" / (name + ".exe"),
  };
  for (const fs::path& candidate : candidates) {
    std::error_code ec;
    if (fs::is_regular_file(candidate, ec)) {
      executable = candidate;
      return true;
    }
  }
  return false;
}

bool load_config(const fs::path& directory, ProjectConfig& config,
                 std::string& error) {
  const fs::path path = directory / "chupa.json";
  std::ifstream in(path);
  if (!in) {
    error = "cannot open " + path.string() +
            " (run 'chupa init' first or pass --dir)";
    return false;
  }

  try {
    nlohmann::json json;
    in >> json;
    config.name = json.value("name", directory.filename().string());
    config.title = json.value("title", config.name);
    config.dev_url = json.value("dev_url", std::string{});
    config.dev_cmd = json.value("dev_cmd", std::string{});
    config.build_cmd = json.value("build_cmd", std::string{});
    config.dist_dir = json.value("dist_dir", std::string("dist"));
    config.width = json.value("width", 1000);
    config.height = json.value("height", 700);
  } catch (const std::exception& exception) {
    error = "invalid chupa.json: " + std::string(exception.what());
    return false;
  }

  if (config.dist_dir.empty()) {
    config.dist_dir = "dist";
  }
  if (config.name.empty()) {
    config.name = directory.filename().string();
  }
  if (config.title.empty()) {
    config.title = config.name;
  }
  return true;
}

bool valid_template(std::string_view value) {
  return value == "vanilla" || value == "svelte-ts" || value == "astro";
}

std::string chupa_json(const ProjectConfig& config) {
  nlohmann::ordered_json json;
  json["name"] = config.name;
  json["title"] = config.title;
  json["width"] = config.width;
  json["height"] = config.height;
  json["dev_url"] = config.dev_url;
  json["dev_cmd"] = config.dev_cmd;
  json["build_cmd"] = config.build_cmd;
  json["dist_dir"] = config.dist_dir;
  return json.dump(2) + "\n";
}

constexpr char kChupaDts[] = R"CHUPA(export {};

export type ChupaPayload = unknown;
export type ChupaListener = (payload: ChupaPayload) => void;

export interface DialogFilter {
  name?: string;
  patterns?: string[];
  extensions?: string[] | string;
}

export interface DialogOptions {
  title?: string;
  default_path?: string;
  filters?: Array<DialogFilter | string>;
}

export interface SingleInstanceEvent {
  args: string[];
}

export interface Chupa {
  /**
   * Invoke a command registered with app.bind() or window.bind().
   * Positional arguments are passed as an array.
   *
   * Built-in plugin commands:
   * - plugin:dialog|open_file(options?: DialogOptions): Promise<string | null>
   * - plugin:dialog|save_file(options?: DialogOptions): Promise<string | null>
   * - plugin:dialog|open_folder(options?: DialogOptions): Promise<string | null>
   * - plugin:clipboard|write_text(text: string): Promise<string>
   * - plugin:clipboard|read_text(): Promise<string>
   */
  invoke<T = unknown>(
    command: string,
    args?: ChupaPayload | ChupaPayload[],
  ): Promise<T>;

  /**
   * Listen for a C++ -> JS event. Returns an unsubscribe function.
   * SingleInstancePlugin emits "single-instance" with { args: string[] }.
   */
  listen(name: string, callback: ChupaListener): () => void;

  /** Emit a JS -> C++ event. */
  emit(name: string, payload?: ChupaPayload): void;

  /** Send a raw message to the native on_message() callback. */
  postMessage(message: ChupaPayload): void;
}

declare global {
  interface Window {
    chupa: Chupa;
  }
}
)CHUPA";

constexpr char kCmakeTemplate[] = R"CHUPA(cmake_minimum_required(VERSION 3.20)
project(@@TARGET@@ LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(CHUPA_DEV_ONLY "Build without embedded assets for a live dev server" OFF)
set(CHUPA_SOURCE_DIR "" CACHE PATH "Path to a local Chupa checkout")
set(CHUPA_PACKER_EXECUTABLE "" CACHE FILEPATH "Host chupa_packer for cross builds")
set(CHUPA_ASSETS_CPP "" CACHE FILEPATH "Pre-generated chupa_assets.cpp")
set(CHUPA_ASSETS_HPP "" CACHE FILEPATH "Pre-generated chupa_assets.hpp")

# The generated app does not need the framework's own tests.
set(BUILD_TESTING OFF CACHE BOOL "Disable dependency tests" FORCE)

if(CHUPA_SOURCE_DIR)
  if(NOT EXISTS "${CHUPA_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "CHUPA_SOURCE_DIR does not contain a Chupa checkout: ${CHUPA_SOURCE_DIR}")
  endif()
  add_subdirectory("${CHUPA_SOURCE_DIR}" chupa-build EXCLUDE_FROM_ALL)
  set(CHUPA_DEP_SOURCE_DIR "${CHUPA_SOURCE_DIR}")
else()
  include(FetchContent)
  FetchContent_Declare(
    chupa
    GIT_REPOSITORY "@@REPO@@"
    GIT_TAG main
  )
  FetchContent_MakeAvailable(chupa)
  set(CHUPA_DEP_SOURCE_DIR "${chupa_SOURCE_DIR}")
endif()

include("${CHUPA_DEP_SOURCE_DIR}/cmake/ChupaAssets.cmake")

if(ANDROID)
  # Gradle loads libchupa_app.so through System.loadLibrary("chupa_app").
  add_library(@@TARGET@@ SHARED src/main.cpp)
  set_target_properties(@@TARGET@@ PROPERTIES OUTPUT_NAME "chupa_app")
else()
  add_executable(@@TARGET@@ src/main.cpp)
endif()
target_link_libraries(@@TARGET@@ PRIVATE chupa::core)

if(CHUPA_DEV_ONLY)
  target_compile_definitions(@@TARGET@@ PRIVATE CHUPA_DEV_ONLY=1)
else()
  if(ANDROID AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp/chupa_assets.cpp")
    chupa_embed_assets(
      TARGET @@TARGET@@
      CPP "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp/chupa_assets.cpp"
      HPP "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp/chupa_assets.hpp"
      NAMESPACE app_assets
    )
  else()
    chupa_embed_assets(
      TARGET @@TARGET@@
      DIR "${CMAKE_CURRENT_SOURCE_DIR}/@@DIST_DIR@@"
      NAMESPACE app_assets
    )
  endif()
endif()
)CHUPA";

constexpr char kMainTemplate[] = R"CHUPA(#include <chupa/app.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <thread>

#if !defined(CHUPA_DEV_ONLY)
#include "chupa_assets.hpp"
#endif

namespace {

constexpr const char* kDefaultDevUrl = @@DEFAULT_DEV_URL@@;

int run_app(int argc, char** argv) {
  std::string dev_url = kDefaultDevUrl;
  bool smoke_test = false;

  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    if (argument == "--dev-url" && i + 1 < argc) {
      dev_url = argv[++i];
    } else if (argument == "--smoke-test") {
      smoke_test = true;
    }
  }

  chupa::AppConfig config;
  config.title = @@TITLE@@;
  config.width = @@WIDTH@@;
  config.height = @@HEIGHT@@;
  config.devtools = !dev_url.empty();

  chupa::App app(config);
  app.bind("greet", [](std::string name) {
    return "Hello, " + name + " from Chupa!";
  });

#if !defined(CHUPA_DEV_ONLY)
  app.set_assets(app_assets::make_assets());
#endif

  if (!dev_url.empty()) {
    app.window().navigate(dev_url);
  } else {
#if defined(CHUPA_DEV_ONLY)
    app.window().set_html(
        "<!doctype html><title>Chupa dev</title>"
        "<p>Run through <code>chupa dev</code> or pass <code>--dev-url</code>.</p>");
#else
    app.window().navigate("chupa://app/index.html");
#endif
  }

  app.window().show();

  std::thread smoke_thread;
  if (smoke_test) {
    smoke_thread = std::thread([&app]() {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      app.quit();
    });
  }

  app.run();
  if (smoke_thread.joinable()) {
    smoke_thread.join();
  }
  return 0;
}

}  // namespace

#if defined(__ANDROID__)
extern "C" __attribute__((visibility("default")))
int chupa_android_main(int argc, char** argv) {
  return run_app(argc, argv);
}
#else
int main(int argc, char** argv) { return run_app(argc, argv); }
#endif
)CHUPA";

constexpr char kGitignore[] = R"CHUPA(build/
dist/
frontend/node_modules/
frontend/dist/
frontend/.svelte-kit/
frontend/.astro/
android/.gradle/
android/.cxx/
android/app/build/
android/local.properties
)CHUPA";

constexpr char kAndroidSettingsGradle[] = R"CHUPA(import org.gradle.api.initialization.resolve.RepositoriesMode

pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "@@PROJECT@@"
include(":app")
)CHUPA";

constexpr char kAndroidBuildGradle[] = R"CHUPA(plugins {
    id("com.android.application") version "8.7.3" apply false
}
)CHUPA";

constexpr char kAndroidAppGradle[] = R"CHUPA(plugins {
    id("com.android.application")
}

android {
    namespace = "dev.chupa"
    compileSdk = 35

    defaultConfig {
        applicationId = "@@APP_ID@@"
        minSdk = 24
        targetSdk = 35
        versionCode = 1
        versionName = "1.0"

        ndk {
            abiFilters += "arm64-v8a"
        }

        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_PLATFORM=android-24",
                    "-DCHUPA_WERROR=ON"
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../CMakeLists.txt")
            version = "3.22.1"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
)CHUPA";

constexpr char kAndroidGradleProperties[] = R"CHUPA(org.gradle.jvmargs=-Xmx2048m -Dfile.encoding=UTF-8
android.useAndroidX=true
android.nonTransitiveRClass=true
)CHUPA";

constexpr char kAndroidManifest[] = R"CHUPA(<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android">
    <uses-permission android:name="android.permission.INTERNET" />

    <application
        android:allowBackup="false"
        android:label="@@TITLE@@"
        android:theme="@android:style/Theme.Material.Light.NoActionBar"
        android:usesCleartextTraffic="true">
        <activity
            android:name="dev.chupa.ChupaActivity"
            android:configChanges="orientation|screenSize|keyboardHidden"
            android:exported="true">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
)CHUPA";

constexpr char kAndroidReadme[] = R"CHUPA(# Android host

This Gradle project builds the Chupa app for Android using the project's root
`CMakeLists.txt` through `externalNativeBuild`.

```sh
cd android
gradle :app:assembleDebug
```

The native library is `libchupa_app.so`; `ChupaActivity` loads it and bridges
the WebView to the Chupa runtime. The app targets `arm64-v8a` and Android API
24+. The generated `chupa_assets.cpp` is pre-generated so the NDK build does
not need a host `chupa_packer`.
)CHUPA";

constexpr char kAndroidActivity[] = R"CHUPA(package dev.chupa;

import android.app.Activity;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Bundle;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.io.ByteArrayInputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * Minimal Android host for Chupa. The native side attaches this Activity and
 * its WebView, runs the generated app entry, and serves chupa:// assets.
 */
public class ChupaActivity extends Activity {
  private static final String BRIDGE_NAME = "__chupaAndroid";

  static {
    System.loadLibrary("chupa_app");
  }

  private WebView webView;
  private String shimScript = "";

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);

    WebView.setWebContentsDebuggingEnabled(
        (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0);

    webView = new WebView(this);
    WebSettings settings = webView.getSettings();
    settings.setJavaScriptEnabled(true);
    settings.setDomStorageEnabled(true);
    settings.setAllowFileAccess(false);
    settings.setAllowContentAccess(false);
    webView.addJavascriptInterface(new ChupaBridge(), BRIDGE_NAME);
    webView.setWebViewClient(new ChupaClient());
    setContentView(webView);

    nativeInit(this, webView);
  }

  @Override
  protected void onDestroy() {
    nativeDestroy();
    if (webView != null) {
      webView.removeJavascriptInterface(BRIDGE_NAME);
      webView.destroy();
      webView = null;
    }
    super.onDestroy();
  }

  @Override
  @SuppressWarnings("deprecation")
  public void onBackPressed() {
    if (webView != null && webView.canGoBack()) {
      webView.goBack();
    } else {
      super.onBackPressed();
    }
  }

  // Called by nativeInit before the app entry navigates.
  public void chupaSetShim(String script) {
    shimScript = script == null ? "" : script;
  }

  public void chupaLoadHtml(String html) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.loadDataWithBaseURL(
            "chupa://app/", injectShim(html), "text/html", "UTF-8", null);
      }
    });
  }

  public void chupaNavigate(String url) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.loadUrl(url);
      }
    });
  }

  public void chupaEval(String script) {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.evaluateJavascript(script, null);
      }
    });
  }

  public void chupaSetTitle(String title) {
    runOnUiThread(() -> setTitle(title));
  }

  public void chupaOpenDevTools(boolean enabled) {
    runOnUiThread(() -> WebView.setWebContentsDebuggingEnabled(enabled));
  }

  public void chupaShow() {
    runOnUiThread(() -> {
      if (webView != null) {
        webView.onResume();
      }
    });
  }

  public void chupaClose() {
    runOnUiThread(this::finish);
  }

  private String injectShim(String html) {
    if (html == null) {
      return "";
    }
    if (shimScript == null || shimScript.isEmpty()) {
      return html;
    }
    String tag = "<script>" + shimScript + "</script>";
    int head = html.indexOf("<head");
    if (head >= 0) {
      int end = html.indexOf('>', head);
      if (end >= 0) {
        return html.substring(0, end + 1) + tag + html.substring(end + 1);
      }
    }
    int htmlTag = html.indexOf("<html");
    if (htmlTag >= 0) {
      int end = html.indexOf('>', htmlTag);
      if (end >= 0) {
        return html.substring(0, end + 1) + tag + html.substring(end + 1);
      }
    }
    return tag + html;
  }

  private WebResourceResponse notFound() {
    return new WebResourceResponse(
        "text/plain",
        "utf-8",
        404,
        "Not Found",
        Collections.emptyMap(),
        new ByteArrayInputStream(new byte[0]));
  }

  private final class ChupaClient extends WebViewClient {
    @Override
    public void onPageStarted(WebView view, String url, Bitmap favicon) {
      super.onPageStarted(view, url, favicon);
      if (shimScript != null && !shimScript.isEmpty()) {
        view.evaluateJavascript(shimScript, null);
      }
    }

    @Override
    public WebResourceResponse shouldInterceptRequest(WebView view,
                                                      WebResourceRequest request) {
      if (request == null || request.getUrl() == null) {
        return null;
      }
      Uri uri = request.getUrl();
      if (!"chupa".equals(uri.getScheme())) {
        return null;
      }
      try {
        Object[] resolved = nativeResolveAsset(uri.toString());
        if (resolved == null || resolved.length < 2) {
          return notFound();
        }
        String mime = resolved[0] instanceof String
            ? (String) resolved[0]
            : "application/octet-stream";
        byte[] data = resolved[1] instanceof byte[] ? (byte[]) resolved[1] : new byte[0];
        if (mime.startsWith("text/html")) {
          data = injectShim(new String(data, StandardCharsets.UTF_8))
                     .getBytes(StandardCharsets.UTF_8);
        }
        Map<String, String> headers = new HashMap<>();
        headers.put("Access-Control-Allow-Origin", "*");
        return new WebResourceResponse(
            mime, "utf-8", 200, "OK", headers, new ByteArrayInputStream(data));
      } catch (RuntimeException error) {
        return notFound();
      }
    }
  }

  private final class ChupaBridge {
    @JavascriptInterface
    public void postMessage(String message) {
      nativeOnMessage(message, currentOrigin());
    }
  }

  private String currentOrigin() {
    String url = webView != null ? webView.getUrl() : null;
    return url != null ? url : "about:blank";
  }

  private native void nativeInit(Activity activity, WebView webView);

  private native void nativeOnMessage(String message, String origin);

  private native Object[] nativeResolveAsset(String url);

  private native void nativeDestroy();
}
)CHUPA";

constexpr char kVanillaHtml[] = R"CHUPA(<!doctype html>
<html lang="en">
  <head>
    <meta charset="utf-8" />
    <meta name="viewport" content="width=device-width, initial-scale=1" />
    <title>@@TITLE@@</title>
    <link rel="stylesheet" href="style.css" />
  </head>
  <body>
    <main class="card">
      <span class="eyebrow">Chupa + vanilla JS</span>
      <h1>@@TITLE@@</h1>
      <p>This page is embedded in the C++ binary and served from <code>chupa://app</code>.</p>
      <label for="name">Your name</label>
      <div class="row">
        <input id="name" value="Chupa" autocomplete="off" />
        <button id="greet" type="button">Say hello</button>
      </div>
      <p id="out" class="output" role="status">Calling C++…</p>
    </main>
    <script src="app.js"></script>
  </body>
</html>
)CHUPA";

constexpr char kVanillaCss[] = R"CHUPA(:root {
  color-scheme: light dark;
  font-family: Inter, ui-sans-serif, system-ui, -apple-system, BlinkMacSystemFont,
    "Segoe UI", sans-serif;
  background: #0f172a;
  color: #e2e8f0;
}

* {
  box-sizing: border-box;
}

body {
  margin: 0;
  min-height: 100vh;
  display: grid;
  place-items: center;
  padding: 2rem;
  background:
    radial-gradient(circle at 20% 10%, rgba(236, 72, 153, 0.35), transparent 35%),
    radial-gradient(circle at 85% 85%, rgba(59, 130, 246, 0.4), transparent 40%),
    #0f172a;
}

.card {
  width: min(34rem, 100%);
  padding: 2.5rem;
  border: 1px solid rgba(148, 163, 184, 0.28);
  border-radius: 1.5rem;
  background: rgba(15, 23, 42, 0.82);
  box-shadow: 0 24px 80px rgba(0, 0, 0, 0.35);
  backdrop-filter: blur(18px);
}

.eyebrow {
  color: #f9a8d4;
  font-size: 0.78rem;
  font-weight: 700;
  letter-spacing: 0.12em;
  text-transform: uppercase;
}

h1 {
  margin: 0.55rem 0 0.75rem;
  font-size: clamp(2rem, 6vw, 3rem);
  line-height: 1;
}

p {
  color: #cbd5e1;
  line-height: 1.6;
}

code {
  color: #fbcfe8;
}

label {
  display: block;
  margin: 1.5rem 0 0.5rem;
  color: #94a3b8;
  font-size: 0.9rem;
  font-weight: 600;
}

.row {
  display: flex;
  gap: 0.75rem;
}

input,
button {
  border: 0;
  border-radius: 0.75rem;
  font: inherit;
}

input {
  flex: 1;
  min-width: 0;
  padding: 0.8rem 1rem;
  color: #f8fafc;
  background: rgba(30, 41, 59, 0.9);
  outline: 1px solid rgba(148, 163, 184, 0.28);
}

input:focus {
  outline: 2px solid #ec4899;
}

button {
  padding: 0.8rem 1.1rem;
  color: #fff;
  font-weight: 700;
  cursor: pointer;
  background: linear-gradient(135deg, #ec4899, #8b5cf6);
}

button:hover {
  filter: brightness(1.08);
}

.output {
  min-height: 1.6rem;
  margin-top: 1.25rem;
  color: #f8fafc;
  font-weight: 600;
}
)CHUPA";

constexpr char kVanillaJs[] = R"CHUPA(const nameInput = document.querySelector("#name");
const output = document.querySelector("#out");
const greetButton = document.querySelector("#greet");

async function greet() {
  const name = nameInput.value.trim() || "Chupa";
  output.textContent = "Calling C++…";
  try {
    output.textContent = await window.chupa.invoke("greet", [name]);
  } catch (error) {
    output.textContent = "Error: " + String(error);
  }
}

greetButton.addEventListener("click", greet);
greet();
)CHUPA";

constexpr char kSveltePackage[] = R"CHUPA({
  "name": "@@NAME@@",
  "private": true,
  "version": "0.0.0",
  "type": "module",
  "scripts": {
    "dev": "vite",
    "build": "vite build",
    "preview": "vite preview"
  },
  "devDependencies": {
    "@sveltejs/vite-plugin-svelte": "^3.1.2",
    "svelte": "^4.2.19",
    "typescript": "^5.6.3",
    "vite": "^5.4.11"
  }
}
)CHUPA";

constexpr char kSvelteTsconfig[] = R"CHUPA({
  "compilerOptions": {
    "target": "ES2022",
    "useDefineForClassFields": true,
    "module": "ESNext",
    "lib": ["ES2022", "DOM", "DOM.Iterable"],
    "skipLibCheck": true,
    "moduleResolution": "bundler",
    "allowImportingTsExtensions": true,
    "resolveJsonModule": true,
    "isolatedModules": true,
    "noEmit": true,
    "strict": true
  },
  "include": ["src/**/*.d.ts", "src/**/*.ts", "src/**/*.svelte"]
}
)CHUPA";

constexpr char kSvelteViteConfig[] = R"CHUPA(import { defineConfig } from "vite";
import { svelte } from "@sveltejs/vite-plugin-svelte";

export default defineConfig({
  plugins: [svelte()],
  server: {
    port: 5173,
    strictPort: true,
  },
});
)CHUPA";

constexpr char kSvelteConfig[] = R"CHUPA(import { vitePreprocess } from "@sveltejs/vite-plugin-svelte";

export default {
  preprocess: vitePreprocess(),
};
)CHUPA";

constexpr char kSvelteIndex[] = R"CHUPA(<!doctype html>
<html lang="en">
  <head>
    <meta charset="utf-8" />
    <meta name="viewport" content="width=device-width, initial-scale=1" />
    <title>@@TITLE@@</title>
  </head>
  <body>
    <div id="app"></div>
    <script type="module" src="/src/main.ts"></script>
  </body>
</html>
)CHUPA";

constexpr char kSvelteMain[] = R"CHUPA(import "./app.css";
import App from "./App.svelte";

const target = document.getElementById("app");
if (!target) {
  throw new Error("Missing #app element");
}

const app = new App({ target });
export default app;
)CHUPA";

constexpr char kSvelteEnv[] = R"CHUPA(/// <reference types="svelte" />
/// <reference types="vite/client" />
)CHUPA";

constexpr char kSvelteApp[] = R"CHUPA(<script lang="ts">
  let name = "Chupa";
  let message = "Calling C++…";
  let busy = false;

  async function greet() {
    busy = true;
    try {
      message = await window.chupa.invoke<string>("greet", [name]);
    } catch (error) {
      message = `Error: ${String(error)}`;
    } finally {
      busy = false;
    }
  }

  greet();
</script>

<main class="card">
  <span class="eyebrow">Chupa + Svelte + TypeScript</span>
  <h1>@@TITLE@@</h1>
  <p>
    Vite serves this page during <code>chupa dev</code>; <code>chupa build</code>
    embeds the compiled frontend in the C++ binary.
  </p>
  <label for="name">Your name</label>
  <div class="row">
    <input id="name" bind:value={name} autocomplete="off" />
    <button type="button" on:click={greet} disabled={busy}>Say hello</button>
  </div>
  <p class="output" role="status">{message}</p>
</main>
)CHUPA";

constexpr char kSvelteCss[] = R"CHUPA(:root {
  color-scheme: light dark;
  font-family: Inter, ui-sans-serif, system-ui, -apple-system, BlinkMacSystemFont,
    "Segoe UI", sans-serif;
  background: #0f172a;
  color: #e2e8f0;
}

* {
  box-sizing: border-box;
}

body {
  margin: 0;
  min-height: 100vh;
  display: grid;
  place-items: center;
  padding: 2rem;
  background:
    radial-gradient(circle at 20% 10%, rgba(236, 72, 153, 0.35), transparent 35%),
    radial-gradient(circle at 85% 85%, rgba(59, 130, 246, 0.4), transparent 40%),
    #0f172a;
}

.card {
  width: min(34rem, 100%);
  padding: 2.5rem;
  border: 1px solid rgba(148, 163, 184, 0.28);
  border-radius: 1.5rem;
  background: rgba(15, 23, 42, 0.82);
  box-shadow: 0 24px 80px rgba(0, 0, 0, 0.35);
  backdrop-filter: blur(18px);
}

.eyebrow {
  color: #f9a8d4;
  font-size: 0.78rem;
  font-weight: 700;
  letter-spacing: 0.12em;
  text-transform: uppercase;
}

h1 {
  margin: 0.55rem 0 0.75rem;
  font-size: clamp(2rem, 6vw, 3rem);
  line-height: 1;
}

p {
  color: #cbd5e1;
  line-height: 1.6;
}

code {
  color: #fbcfe8;
}

label {
  display: block;
  margin: 1.5rem 0 0.5rem;
  color: #94a3b8;
  font-size: 0.9rem;
  font-weight: 600;
}

.row {
  display: flex;
  gap: 0.75rem;
}

input,
button {
  border: 0;
  border-radius: 0.75rem;
  font: inherit;
}

input {
  flex: 1;
  min-width: 0;
  padding: 0.8rem 1rem;
  color: #f8fafc;
  background: rgba(30, 41, 59, 0.9);
  outline: 1px solid rgba(148, 163, 184, 0.28);
}

input:focus {
  outline: 2px solid #ec4899;
}

button {
  padding: 0.8rem 1.1rem;
  color: #fff;
  font-weight: 700;
  cursor: pointer;
  background: linear-gradient(135deg, #ec4899, #8b5cf6);
}

button:disabled {
  cursor: progress;
  opacity: 0.7;
}

.output {
  min-height: 1.6rem;
  margin-top: 1.25rem;
  color: #f8fafc;
  font-weight: 600;
}
)CHUPA";

constexpr char kAstroPackage[] = R"CHUPA({
  "name": "@@NAME@@",
  "private": true,
  "version": "0.0.0",
  "type": "module",
  "scripts": {
    "dev": "astro dev",
    "build": "astro build",
    "preview": "astro preview"
  },
  "dependencies": {
    "astro": "^4.16.18"
  },
  "devDependencies": {
    "typescript": "^5.6.3"
  }
}
)CHUPA";

constexpr char kAstroConfig[] = R"CHUPA(import { defineConfig } from "astro/config";

export default defineConfig({
  server: {
    port: 4321,
    host: true,
  },
  vite: {
    server: {
      strictPort: true,
    },
  },
});
)CHUPA";

constexpr char kAstroTsconfig[] = R"CHUPA({
  "extends": "astro/tsconfigs/strict",
  "include": [".astro/types.d.ts", "**/*"],
  "exclude": ["dist"]
}
)CHUPA";

constexpr char kAstroEnv[] = R"CHUPA(/// <reference types="astro/client" />
)CHUPA";

constexpr char kAstroPage[] = R"CHUPA(---
const title = "@@TITLE@@";
---

<!doctype html>
<html lang="en">
  <head>
    <meta charset="utf-8" />
    <meta name="viewport" content="width=device-width, initial-scale=1" />
    <title>{title}</title>
    <style>
      :root {
        color-scheme: light dark;
        font-family: Inter, ui-sans-serif, system-ui, -apple-system,
          BlinkMacSystemFont, "Segoe UI", sans-serif;
        background: #0f172a;
        color: #e2e8f0;
      }
      * {
        box-sizing: border-box;
      }
      body {
        margin: 0;
        min-height: 100vh;
        display: grid;
        place-items: center;
        padding: 2rem;
        background:
          radial-gradient(circle at 20% 10%, rgba(236, 72, 153, 0.35), transparent 35%),
          radial-gradient(circle at 85% 85%, rgba(59, 130, 246, 0.4), transparent 40%),
          #0f172a;
      }
      .card {
        width: min(34rem, 100%);
        padding: 2.5rem;
        border: 1px solid rgba(148, 163, 184, 0.28);
        border-radius: 1.5rem;
        background: rgba(15, 23, 42, 0.82);
        box-shadow: 0 24px 80px rgba(0, 0, 0, 0.35);
        backdrop-filter: blur(18px);
      }
      .eyebrow {
        color: #f9a8d4;
        font-size: 0.78rem;
        font-weight: 700;
        letter-spacing: 0.12em;
        text-transform: uppercase;
      }
      h1 {
        margin: 0.55rem 0 0.75rem;
        font-size: clamp(2rem, 6vw, 3rem);
        line-height: 1;
      }
      p {
        color: #cbd5e1;
        line-height: 1.6;
      }
      code {
        color: #fbcfe8;
      }
      label {
        display: block;
        margin: 1.5rem 0 0.5rem;
        color: #94a3b8;
        font-size: 0.9rem;
        font-weight: 600;
      }
      .row {
        display: flex;
        gap: 0.75rem;
      }
      input,
      button {
        border: 0;
        border-radius: 0.75rem;
        font: inherit;
      }
      input {
        flex: 1;
        min-width: 0;
        padding: 0.8rem 1rem;
        color: #f8fafc;
        background: rgba(30, 41, 59, 0.9);
        outline: 1px solid rgba(148, 163, 184, 0.28);
      }
      input:focus {
        outline: 2px solid #ec4899;
      }
      button {
        padding: 0.8rem 1.1rem;
        color: #fff;
        font-weight: 700;
        cursor: pointer;
        background: linear-gradient(135deg, #ec4899, #8b5cf6);
      }
      button:disabled {
        cursor: progress;
        opacity: 0.7;
      }
      .output {
        min-height: 1.6rem;
        margin-top: 1.25rem;
        color: #f8fafc;
        font-weight: 600;
      }
    </style>
  </head>
  <body>
    <main class="card">
      <span class="eyebrow">Chupa + Astro + TypeScript</span>
      <h1>{title}</h1>
      <p>
        Astro serves this page during <code>chupa dev</code>; <code>chupa build</code>
        embeds the static output in the C++ binary.
      </p>
      <label for="name">Your name</label>
      <div class="row">
        <input id="name" value="Chupa" autocomplete="off" />
        <button id="greet" type="button">Say hello</button>
      </div>
      <p id="out" class="output" role="status">Calling C++…</p>
    </main>

    <script>
      const nameInput = document.querySelector("#name");
      const output = document.querySelector("#out");
      const greetButton = document.querySelector("#greet");

      async function greet() {
        const name = nameInput.value.trim() || "Chupa";
        output.textContent = "Calling C++…";
        try {
          output.textContent = await window.chupa.invoke("greet", [name]);
        } catch (error) {
          output.textContent = "Error: " + String(error);
        }
      }

      greetButton.addEventListener("click", greet);
      greet();
    </script>
  </body>
</html>
)CHUPA";

std::string render(std::string text, std::string_view key,
                   std::string_view value) {
  return replace_all(std::move(text), key, value);
}

bool write_common_project(const fs::path& directory, const InitOptions& options,
                          const ProjectConfig& config, std::string& error) {
  const std::string target = sanitize_identifier(options.name);
  const std::string dist_dir = config.dist_dir;

  std::string cmake = kCmakeTemplate;
  cmake = render(std::move(cmake), "@@TARGET@@", target);
  cmake = render(std::move(cmake), "@@REPO@@", kDefaultRepo);
  cmake = render(std::move(cmake), "@@DIST_DIR@@", dist_dir);
  if (!write_file(directory / "CMakeLists.txt", cmake, error)) {
    return false;
  }

  std::string main_cpp = kMainTemplate;
  main_cpp = render(std::move(main_cpp), "@@TITLE@@",
                    cpp_string_literal(config.title));
  main_cpp = render(std::move(main_cpp), "@@WIDTH@@",
                    std::to_string(config.width));
  main_cpp = render(std::move(main_cpp), "@@HEIGHT@@",
                    std::to_string(config.height));
  main_cpp = render(std::move(main_cpp), "@@DEFAULT_DEV_URL@@",
                    cpp_string_literal(options.dev_url));
  if (!write_file(directory / "src" / "main.cpp", main_cpp, error)) {
    return false;
  }

  if (!write_file(directory / "chupa.json", chupa_json(config), error)) {
    return false;
  }
  if (!write_file(directory / ".gitignore", kGitignore, error)) {
    return false;
  }

  std::string readme = "# " + config.title + "\n\n"
                       "Generated by [Chupa](https://github.com/M5Devs/Chupa).\n\n";
  if (config.dev_cmd.empty()) {
    readme += "## Develop\n\n```sh\nchupa dev\n```\n\n";
  } else {
    readme += "## Develop\n\n```sh\ncd frontend\nnpm install\ncd ..\nchupa dev\n```\n\n";
  }
  readme += "## Build\n\n```sh\nchupa build\n```\n\n"
            "The build embeds `" + dist_dir + "` into a standalone executable.\n";
  return write_file(directory / "README.md", readme, error);
}

bool write_vanilla_frontend(const fs::path& directory,
                            const ProjectConfig& config, std::string& error) {
  const fs::path frontend = directory / "frontend";
  std::string html = kVanillaHtml;
  html = render(std::move(html), "@@TITLE@@", html_escape(config.title));
  return write_file(frontend / "index.html", html, error) &&
         write_file(frontend / "style.css", kVanillaCss, error) &&
         write_file(frontend / "app.js", kVanillaJs, error);
}

bool write_svelte_frontend(const fs::path& directory,
                           const ProjectConfig& config, std::string& error) {
  const fs::path frontend = directory / "frontend";
  std::string package = kSveltePackage;
  package = render(std::move(package), "@@NAME@@", config.name);
  std::string index = kSvelteIndex;
  index = render(std::move(index), "@@TITLE@@", html_escape(config.title));
  std::string app = kSvelteApp;
  app = render(std::move(app), "@@TITLE@@", html_escape(config.title));

  return write_file(frontend / "package.json", package, error) &&
         write_file(frontend / "tsconfig.json", kSvelteTsconfig, error) &&
         write_file(frontend / "vite.config.ts", kSvelteViteConfig, error) &&
         write_file(frontend / "svelte.config.js", kSvelteConfig, error) &&
         write_file(frontend / "index.html", index, error) &&
         write_file(frontend / "src" / "main.ts", kSvelteMain, error) &&
         write_file(frontend / "src" / "app.css", kSvelteCss, error) &&
         write_file(frontend / "src" / "App.svelte", app, error) &&
         write_file(frontend / "src" / "chupa.d.ts", kChupaDts, error) &&
         write_file(frontend / "src" / "vite-env.d.ts", kSvelteEnv, error);
}

bool write_astro_frontend(const fs::path& directory,
                          const ProjectConfig& config, std::string& error) {
  const fs::path frontend = directory / "frontend";
  std::string package = kAstroPackage;
  package = render(std::move(package), "@@NAME@@", config.name);
  std::string page = kAstroPage;
  page = render(std::move(page), "@@TITLE@@", html_escape(config.title));

  return write_file(frontend / "package.json", package, error) &&
         write_file(frontend / "astro.config.mjs", kAstroConfig, error) &&
         write_file(frontend / "tsconfig.json", kAstroTsconfig, error) &&
         write_file(frontend / "src" / "env.d.ts", kAstroEnv, error) &&
         write_file(frontend / "src" / "chupa.d.ts", kChupaDts, error) &&
         write_file(frontend / "src" / "pages" / "index.astro", page, error);
}

bool write_project(const fs::path& directory, const InitOptions& options,
                   std::string& error) {
  ProjectConfig config;
  config.name = options.name;
  config.title = options.name;
  config.width = 1000;
  config.height = 700;

  if (options.template_name == "vanilla") {
    config.dev_url = options.dev_url;
    config.dev_cmd = "";
    config.build_cmd = "";
    config.dist_dir = "frontend";
  } else if (options.template_name == "svelte-ts") {
    config.dev_url = options.dev_url.empty() ? "http://localhost:5173"
                                             : options.dev_url;
    config.dev_cmd = "npm --prefix frontend run dev";
    config.build_cmd = "npm --prefix frontend run build";
    config.dist_dir = "frontend/dist";
  } else {
    config.dev_url = options.dev_url.empty() ? "http://localhost:4321"
                                             : options.dev_url;
    config.dev_cmd = "npm --prefix frontend run dev";
    config.build_cmd = "npm --prefix frontend run build";
    config.dist_dir = "frontend/dist";
  }

  if (!write_common_project(directory, options, config, error)) {
    return false;
  }
  if (options.template_name == "vanilla") {
    return write_vanilla_frontend(directory, config, error);
  }
  if (options.template_name == "svelte-ts") {
    return write_svelte_frontend(directory, config, error);
  }
  return write_astro_frontend(directory, config, error);
}

bool write_android_assets(const fs::path& directory, std::string& error) {
  struct EmbeddedFile {
    std::string path;
    std::vector<unsigned char> bytes;
  };

  std::vector<EmbeddedFile> files;
  const fs::path dist = directory / "frontend" / "dist";
  const fs::path source = fs::is_directory(dist) ? dist : directory / "frontend";

  std::error_code ec;
  if (fs::is_directory(source, ec)) {
    for (fs::recursive_directory_iterator it(
             source, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end; it.increment(ec)) {
      if (ec) {
        break;
      }
      if (it->is_directory(ec)) {
        const std::string name = it->path().filename().string();
        if (name == "node_modules" || name == ".git" || name == ".svelte-kit" ||
            name == ".astro") {
          it.disable_recursion_pending();
        }
        continue;
      }
      if (!it->is_regular_file(ec)) {
        continue;
      }
      std::ifstream in(it->path(), std::ios::binary);
      if (!in) {
        error = "cannot read Android asset: " + it->path().string();
        return false;
      }
      std::vector<unsigned char> bytes;
      char byte = 0;
      while (in.get(byte)) {
        bytes.push_back(static_cast<unsigned char>(byte));
      }
      std::error_code relative_error;
      const fs::path relative = fs::relative(it->path(), source, relative_error);
      if (relative_error) {
        error = "cannot relativize Android asset: " + it->path().string();
        return false;
      }
      files.push_back({"/" + relative.generic_string(), std::move(bytes)});
    }
  }

  bool has_index = false;
  for (const EmbeddedFile& file : files) {
    if (file.path == "/index.html") {
      has_index = true;
      break;
    }
  }
  if (!has_index) {
    const std::string fallback =
        "<!doctype html><html><head><meta charset=\"utf-8\"><title>Chupa</title>"
        "</head><body><main><h1>Chupa</h1><p>Add frontend/index.html or run "
        "<code>chupa build</code> before packaging Android.</p></main></body></html>";
    files.push_back({"/index.html",
                     std::vector<unsigned char>(fallback.begin(), fallback.end())});
  }

  std::sort(files.begin(), files.end(),
            [](const EmbeddedFile& a, const EmbeddedFile& b) {
              return a.path < b.path;
            });

  std::string header =
      "#pragma once\n\n#include <chupa/assets.hpp>\n\n"
      "namespace app_assets {\nchupa::AssetBundle make_assets();\n}\n";
  std::string source_code =
      "#include \"chupa_assets.hpp\"\n\n#include <cstdint>\n#include <span>\n"
      "#include <string>\n\nnamespace {\n";
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (files[i].bytes.empty()) {
      continue;
    }
    source_code += "const std::uint8_t asset_" + std::to_string(i) + "[] = {";
    for (std::size_t j = 0; j < files[i].bytes.size(); ++j) {
      if (j % 12 == 0) {
        source_code += "\n  ";
      }
      source_code += "0x";
      source_code += "0123456789abcdef"[files[i].bytes[j] >> 4];
      source_code += "0123456789abcdef"[files[i].bytes[j] & 0x0f];
      source_code += ", ";
    }
    source_code += "\n};\n";
  }
  source_code += "}  // namespace\n\nnamespace app_assets {\n"
                 "chupa::AssetBundle make_assets() {\n  chupa::AssetBundle bundle;\n";
  for (std::size_t i = 0; i < files.size(); ++i) {
    const std::string path = cpp_string_literal(files[i].path);
    if (files[i].bytes.empty()) {
      source_code += "  bundle.add_text(" + path + ", std::string());\n";
    } else {
      source_code += "  bundle.add(" + path +
                     ", std::span<const std::uint8_t>(asset_" +
                     std::to_string(i) + ", sizeof(asset_" + std::to_string(i) +
                     ")));\n";
    }
  }
  source_code += "  return bundle;\n}\n}  // namespace app_assets\n";

  const fs::path cpp_dir = directory / "android" / "app" / "src" / "main" / "cpp";
  return write_file(cpp_dir / "chupa_assets.hpp", header, error) &&
         write_file(cpp_dir / "chupa_assets.cpp", source_code, error);
}

std::string android_app_id(std::string_view project_name) {
  std::string component;
  component.reserve(project_name.size());
  for (const char c : project_name) {
    const bool valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_';
    component.push_back(valid ? c : '_');
  }
  if (component.empty()) {
    component = "chupa_app";
  }
  if (component.front() >= '0' && component.front() <= '9') {
    component.insert(component.begin(), 'a');
  }
  return "dev.chupa." + component;
}

bool write_android_scaffold(const fs::path& directory,
                            std::string_view project_name,
                            std::string_view title, std::string& error) {
  const fs::path android = directory / "android";
  const std::string target = sanitize_identifier(project_name);
  const std::string app_id = android_app_id(project_name);

  std::string settings = kAndroidSettingsGradle;
  settings = render(std::move(settings), "@@PROJECT@@", target);
  if (!write_file(android / "settings.gradle.kts", settings, error)) {
    return false;
  }
  if (!write_file(android / "build.gradle.kts", kAndroidBuildGradle, error)) {
    return false;
  }
  if (!write_file(android / "gradle.properties", kAndroidGradleProperties, error)) {
    return false;
  }

  std::string app_gradle = kAndroidAppGradle;
  app_gradle = render(std::move(app_gradle), "@@APP_ID@@", app_id);
  if (!write_file(android / "app" / "build.gradle.kts", app_gradle, error)) {
    return false;
  }

  std::string manifest = kAndroidManifest;
  manifest = render(std::move(manifest), "@@TITLE@@", html_escape(title));
  if (!write_file(android / "app" / "src" / "main" / "AndroidManifest.xml",
                  manifest, error)) {
    return false;
  }

  if (!write_file(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                      "ChupaActivity.java",
                  kAndroidActivity, error)) {
    return false;
  }
  if (!write_file(android / "README.md", kAndroidReadme, error)) {
    return false;
  }
  return write_android_assets(directory, error);
}

int run_android_init(const fs::path& directory) {
  const fs::path project = fs::absolute(directory);
  ProjectConfig config;
  std::string error;
  if (fs::exists(project / "chupa.json")) {
    if (!load_config(project, config, error)) {
      std::cerr << "error: " << error << "\n";
      return 1;
    }
  } else {
    config.name = project.filename().string();
    config.title = config.name.empty() ? "Chupa" : config.name;
  }

  if (!write_android_scaffold(project, config.name, config.title, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }
  std::cout << "Created Android host in " << project / "android" << "\n";
  return 0;
}

int run_init(const InitOptions& options) {
  if (options.name.empty()) {
    std::cerr << "error: project name is required\n";
    return 1;
  }
  const fs::path relative(options.name);
  if (options.name == "." || options.name == ".." || relative.has_parent_path() ||
      relative.is_absolute()) {
    std::cerr << "error: project name must be a simple directory name\n";
    return 1;
  }
  if (!valid_template(options.template_name)) {
    std::cerr << "error: unknown template '" << options.template_name
              << "' (expected vanilla, svelte-ts, or astro)\n";
    return 1;
  }

  const fs::path directory = fs::current_path() / relative;
  std::error_code ec;
  if (fs::exists(directory, ec) && !fs::is_empty(directory, ec)) {
    std::cerr << "error: " << directory
              << " already exists and is not empty\n";
    return 1;
  }
  fs::create_directories(directory, ec);
  if (ec) {
    std::cerr << "error: cannot create " << directory << ": " << ec.message()
              << "\n";
    return 1;
  }

  std::string error;
  if (!write_project(directory, options, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }
  if (options.android) {
    ProjectConfig config;
    if (!load_config(directory, config, error) ||
        !write_android_scaffold(directory, config.name, config.title, error)) {
      std::cerr << "error: " << error << "\n";
      return 1;
    }
  }

  std::cout << "Created " << options.template_name << " project in "
            << directory << "\n";
  if (options.android) {
    std::cout << "Created Android host in " << directory / "android" << "\n";
  }
  if (options.template_name == "vanilla") {
    std::cout << "Next: cd " << options.name << " && chupa dev\n";
  } else {
    std::cout << "Next: cd " << options.name
              << " && (cd frontend && npm install) && chupa dev\n";
  }
  return 0;
}

int run_dev(const fs::path& directory, const char* argv0, bool smoke_test) {
  ProjectConfig config;
  std::string error;
  if (!load_config(directory, config, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }

  const fs::path project = fs::absolute(directory);
  std::unique_ptr<chupa::process::ChildProcess> dev_server;
  if (!config.dev_cmd.empty()) {
    std::cout << "Starting frontend dev server: " << config.dev_cmd << "\n";
    dev_server = chupa::process::ChildProcess::spawn(
        chupa::process::shell_argv(config.dev_cmd), {project.string()}, error);
    if (!dev_server) {
      std::cerr << "error: " << error << "\n";
      return 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    if (!dev_server->running()) {
      std::cerr << "error: frontend dev server exited during startup\n";
      stop_background(dev_server);
      return 1;
    }
  }

  const bool dev_only = !config.dev_cmd.empty();
  const fs::path build_dir = project / "build" / "dev";
  std::vector<std::string> configure = {
      "cmake", "-S", project.string(), "-B", build_dir.string(),
      "-DCMAKE_BUILD_TYPE=Debug",
      dev_only ? "-DCHUPA_DEV_ONLY=ON" : "-DCHUPA_DEV_ONLY=OFF"};
  const fs::path source_dir = find_source_dir(argv0);
  if (!source_dir.empty()) {
    configure.push_back("-DCHUPA_SOURCE_DIR=" + source_dir.string());
  }
  if (!run_command(configure, project, error)) {
    std::cerr << "error: " << error << "\n";
    stop_background(dev_server);
    return 1;
  }

  std::vector<std::string> build = {"cmake", "--build", build_dir.string(),
                                    "--parallel"};
#ifdef _WIN32
  build.push_back("--config");
  build.push_back("Debug");
#endif
  if (!run_command(build, project, error)) {
    std::cerr << "error: " << error << "\n";
    stop_background(dev_server);
    return 1;
  }

  fs::path executable;
  if (!find_executable(build_dir, sanitize_identifier(config.name), executable)) {
    std::cerr << "error: could not find the built executable under "
              << build_dir << "\n";
    stop_background(dev_server);
    return 1;
  }

  std::vector<std::string> app_argv = {executable.string()};
  if (!config.dev_url.empty()) {
    app_argv.push_back("--dev-url");
    app_argv.push_back(config.dev_url);
  }
  if (smoke_test) {
    app_argv.push_back("--smoke-test");
  }

  std::cout << "Launching " << executable << "\n";
  const int code = chupa::process::run(app_argv, {project.string()}, error);
  stop_background(dev_server);
  if (code != 0) {
    std::cerr << "error: application exited with code " << code;
    if (!error.empty()) {
      std::cerr << " (" << error << ")";
    }
    std::cerr << "\n";
    return code > 0 ? code : 1;
  }
  return 0;
}

int run_build(const fs::path& directory, const char* argv0) {
  ProjectConfig config;
  std::string error;
  if (!load_config(directory, config, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }

  const fs::path project = fs::absolute(directory);
  if (!config.build_cmd.empty()) {
    std::cout << "Building frontend: " << config.build_cmd << "\n";
    if (!run_shell_command(config.build_cmd, project, error)) {
      std::cerr << "error: " << error << "\n";
      return 1;
    }
  }

  const fs::path assets_dir = project / config.dist_dir;
  std::error_code ec;
  if (!fs::is_directory(assets_dir, ec)) {
    std::cerr << "error: asset directory not found: " << assets_dir
              << " (did the frontend build produce " << config.dist_dir
              << "?)\n";
    return 1;
  }

  const fs::path build_dir = project / "build" / "release";
  std::vector<std::string> configure = {
      "cmake", "-S", project.string(), "-B", build_dir.string(),
      "-DCMAKE_BUILD_TYPE=Release", "-DCHUPA_DEV_ONLY=OFF"};
  const fs::path source_dir = find_source_dir(argv0);
  if (!source_dir.empty()) {
    configure.push_back("-DCHUPA_SOURCE_DIR=" + source_dir.string());
  }
  if (!run_command(configure, project, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }

  std::vector<std::string> build = {"cmake", "--build", build_dir.string(),
                                    "--parallel"};
#ifdef _WIN32
  build.push_back("--config");
  build.push_back("Release");
#endif
  if (!run_command(build, project, error)) {
    std::cerr << "error: " << error << "\n";
    return 1;
  }

  fs::path executable;
  if (!find_executable(build_dir, sanitize_identifier(config.name), executable)) {
    std::cerr << "error: could not find the built executable under "
              << build_dir << "\n";
    return 1;
  }
  std::cout << "Built standalone executable: " << executable << "\n";
  return 0;
}

bool option_value(const std::vector<std::string>& args, std::size_t& index,
                  std::string_view option, std::string& value,
                  std::string& error) {
  const std::string& argument = args[index];
  const std::string prefix = std::string(option) + "=";
  if (argument == option) {
    if (index + 1 >= args.size()) {
      error = "missing value for " + std::string(option);
      return false;
    }
    value = args[++index];
    return true;
  }
  if (argument.rfind(prefix, 0) == 0) {
    value = argument.substr(prefix.size());
    return true;
  }
  return false;
}

int run_init_command(const std::vector<std::string>& args) {
  InitOptions options;
  std::string error;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& argument = args[i];
    if (argument == "--help" || argument == "-h") {
      print_usage(std::cout);
      return 0;
    }
    if (argument == "--template" ||
        argument.rfind("--template=", 0) == 0) {
      if (!option_value(args, i, "--template", options.template_name, error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
      }
      continue;
    }
    if (argument == "--dev-url" || argument.rfind("--dev-url=", 0) == 0) {
      if (!option_value(args, i, "--dev-url", options.dev_url, error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
      }
      continue;
    }
    if (argument == "--android") {
      options.android = true;
      continue;
    }
    if (!argument.empty() && argument.front() == '-') {
      std::cerr << "error: unknown option '" << argument << "'\n";
      return 1;
    }
    if (!options.name.empty()) {
      std::cerr << "error: unexpected argument '" << argument << "'\n";
      return 1;
    }
    options.name = argument;
  }
  return run_init(options);
}

int run_dir_command(const std::vector<std::string>& args, bool build,
                     const char* argv0) {
  fs::path directory = ".";
  bool smoke_test = false;
  std::string error;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& argument = args[i];
    if (argument == "--help" || argument == "-h") {
      print_usage(std::cout);
      return 0;
    }
    if (argument == "--dir" || argument.rfind("--dir=", 0) == 0) {
      std::string value;
      if (!option_value(args, i, "--dir", value, error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
      }
      directory = value;
      continue;
    }
    if (!build && argument == "--smoke-test") {
      smoke_test = true;
      continue;
    }
    std::cerr << "error: unknown option '" << argument << "'\n";
    return 1;
  }
  return build ? run_build(directory, argv0)
               : run_dev(directory, argv0, smoke_test);
}

}  // namespace

int run_android_command(const std::vector<std::string>& args) {
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    print_usage(std::cout);
    return 0;
  }
  if (args[0] != "init") {
    std::cerr << "error: expected 'chupa android init'\n";
    return 1;
  }
  fs::path directory = ".";
  std::string error;
  for (std::size_t i = 1; i < args.size(); ++i) {
    const std::string& argument = args[i];
    if (argument == "--help" || argument == "-h") {
      print_usage(std::cout);
      return 0;
    }
    if (argument == "--dir" || argument.rfind("--dir=", 0) == 0) {
      std::string value;
      if (!option_value(args, i, "--dir", value, error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
      }
      directory = value;
      continue;
    }
    std::cerr << "error: unknown option '" << argument << "'\n";
    return 1;
  }
  return run_android_init(directory);
}

int main(int argc, char** argv) {
  std::vector<std::string> args;
  args.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }

  if (args.empty()) {
    print_usage(std::cout);
    return 0;
  }

  const std::string& command = args.front();
  if (command == "--help" || command == "-h" || command == "help") {
    print_usage(std::cout);
    return 0;
  }
  if (command == "--version" || command == "-V" || command == "version") {
    print_version(std::cout);
    return 0;
  }

  std::vector<std::string> rest(args.begin() + 1, args.end());
  try {
    if (command == "init") {
      return run_init_command(rest);
    }
    if (command == "dev") {
      return run_dir_command(rest, false, argv[0]);
    }
    if (command == "build") {
      return run_dir_command(rest, true, argv[0]);
    }
    if (command == "android") {
      return run_android_command(rest);
    }
  } catch (const std::exception& exception) {
    std::cerr << "error: " << exception.what() << "\n";
    return 1;
  }

  std::cerr << "error: unknown command '" << command << "'\n\n";
  print_usage(std::cerr);
  return 1;
}
