#include "process.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

class TempDir {
 public:
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = fs::temp_directory_path() /
            ("chupa_cli_test_" + std::to_string(stamp));
    std::error_code ec;
    fs::create_directories(path_, ec);
    if (ec) {
      throw std::runtime_error("cannot create temporary directory: " +
                               ec.message());
    }
  }

  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

[[noreturn]] void fail(std::string_view message) {
  std::cerr << "FAIL: " << message << "\n";
  std::exit(1);
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    fail(message);
  }
}

std::string shell_quote(std::string_view value) {
#ifdef _WIN32
  std::string quoted = "\"";
  for (const char c : value) {
    if (c == '"') {
      quoted += "\\\"";
    } else {
      quoted.push_back(c);
    }
  }
  quoted.push_back('"');
  return quoted;
#else
  std::string quoted = "'";
  for (const char c : value) {
    if (c == '\'') {
      quoted += "'\\''";
    } else {
      quoted.push_back(c);
    }
  }
  quoted.push_back('\'');
  return quoted;
#endif
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    fail("cannot read " + path.string());
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

void require_file(const fs::path& path) {
  std::error_code ec;
  require(fs::is_regular_file(path, ec), "missing file: " + path.string());
}

void require_contains(const fs::path& path, std::string_view needle) {
  const std::string content = read_file(path);
  require(content.find(needle) != std::string::npos,
          path.string() + " does not contain " + std::string(needle));
}

int run_cli(const fs::path& cli, const std::vector<std::string>& arguments,
            const fs::path& cwd) {
  std::vector<std::string> argv;
  argv.reserve(arguments.size() + 1);
  argv.push_back(cli.string());
  argv.insert(argv.end(), arguments.begin(), arguments.end());

  std::string error;
  const int code = chupa::process::run(argv, {cwd.string()}, error);
  if (code != 0 && !error.empty()) {
    std::cerr << "cli error: " << error << "\n";
  }
  return code;
}

std::string run_cli_capture(const fs::path& cli,
                            const std::vector<std::string>& arguments,
                            const fs::path& cwd, int& code) {
  const fs::path output_path = cwd / "capture.txt";
  std::string command;
  command += shell_quote(cli.string());
  for (const std::string& argument : arguments) {
    command.push_back(' ');
    command += shell_quote(argument);
  }
  command += " > ";
  command += shell_quote(output_path.string());
  command += " 2>&1";

  std::string error;
  code = chupa::process::run_shell(command, {cwd.string()}, error);
  if (!error.empty()) {
    std::cerr << "capture error: " << error << "\n";
  }
  if (!fs::exists(output_path)) {
    return {};
  }
  return read_file(output_path);
}

void test_help_and_version(const fs::path& cli, const fs::path& temp) {
  int code = 0;
  const std::string help = run_cli_capture(cli, {"--help"}, temp, code);
  require(code == 0, "--help exited with a non-zero code");
  require(help.find("Usage") != std::string::npos, "--help has no Usage");
  require(help.find("init") != std::string::npos, "--help has no init command");
  require(help.find("svelte-ts") != std::string::npos,
          "--help has no svelte-ts template");
  require(help.find("android") != std::string::npos,
          "--help has no android command");

  const std::string version = run_cli_capture(cli, {"--version"}, temp, code);
  require(code == 0, "--version exited with a non-zero code");
  require(version.find("chupa") != std::string::npos,
          "--version has no chupa name");
  require(version.find("0.1") != std::string::npos,
          "--version has no version number");
}

void test_template(const fs::path& cli, const fs::path& temp,
                   std::string_view project_name, std::string_view template_name) {
  const int code =
      run_cli(cli, {"init", std::string(project_name), "--template",
                    std::string(template_name)},
              temp);
  require(code == 0, "chupa init failed for " + std::string(template_name));

  const fs::path project = temp / project_name;
  require_file(project / "chupa.json");
  require_file(project / "CMakeLists.txt");
  require_file(project / "src" / "main.cpp");
  require_contains(project / "CMakeLists.txt", "CHUPA_SOURCE_DIR");
  require_contains(project / "CMakeLists.txt", "FetchContent");
  require_contains(project / "CMakeLists.txt", "chupa_embed_assets");
  require_contains(project / "src" / "main.cpp", "app.bind(\"greet\"");
  require_contains(project / "src" / "main.cpp", "chupa://app/index.html");

  std::ifstream config_in(project / "chupa.json");
  require(static_cast<bool>(config_in), "cannot open generated chupa.json");
  nlohmann::json config;
  config_in >> config;
  require(config.value("name", std::string{}) == std::string(project_name),
          "wrong chupa.json name");
  require(config.contains("title"), "chupa.json has no title");
  require(config.contains("dev_url"), "chupa.json has no dev_url");
  require(config.contains("dev_cmd"), "chupa.json has no dev_cmd");
  require(config.contains("build_cmd"), "chupa.json has no build_cmd");
  require(config.contains("dist_dir"), "chupa.json has no dist_dir");

  if (template_name == "vanilla") {
    require_file(project / "frontend" / "index.html");
    require_file(project / "frontend" / "style.css");
    require_file(project / "frontend" / "app.js");
    require_contains(project / "frontend" / "app.js", "window.chupa.invoke");
  } else if (template_name == "svelte-ts") {
    require_file(project / "frontend" / "package.json");
    require_file(project / "frontend" / "tsconfig.json");
    require_file(project / "frontend" / "vite.config.ts");
    require_file(project / "frontend" / "index.html");
    require_file(project / "frontend" / "src" / "App.svelte");
    require_file(project / "frontend" / "src" / "chupa.d.ts");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "invoke");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "listen");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "emit");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "postMessage");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "plugin:dialog|open_file");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "plugin:clipboard|read_text");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "single-instance");
  } else {
    require_file(project / "frontend" / "package.json");
    require_file(project / "frontend" / "astro.config.mjs");
    require_file(project / "frontend" / "src" / "chupa.d.ts");
    require_file(project / "frontend" / "src" / "pages" / "index.astro");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "invoke");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "listen");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "emit");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "postMessage");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "plugin:dialog|open_file");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "plugin:clipboard|read_text");
    require_contains(project / "frontend" / "src" / "chupa.d.ts", "single-instance");
  }
}

void test_android_init(const fs::path& cli, const fs::path& temp) {
  const fs::path project = temp / "android_app";
  require(run_cli(cli, {"init", "android_app", "--template", "vanilla"}, temp) == 0,
          "chupa init failed before android init");
  require(run_cli(cli, {"android", "init", "--dir", project.string()}, temp) == 0,
          "chupa android init failed");

  const fs::path android = project / "android";
  require_file(android / "settings.gradle.kts");
  require_file(android / "build.gradle.kts");
  require_file(android / "gradle.properties");
  require_file(android / "app" / "build.gradle.kts");
  require_file(android / "app" / "src" / "main" / "AndroidManifest.xml");
  require_file(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
               "ChupaActivity.java");
  require_file(android / "app" / "src" / "main" / "cpp" / "chupa_assets.cpp");
  require_file(android / "app" / "src" / "main" / "cpp" / "chupa_assets.hpp");

  require_contains(android / "app" / "build.gradle.kts", "externalNativeBuild");
  require_contains(android / "app" / "build.gradle.kts", "cmake");
  require_contains(android / "app" / "build.gradle.kts", "arm64-v8a");
  require_contains(android / "app" / "build.gradle.kts",
                   "path = file(\"../../CMakeLists.txt\")");
  require_contains(android / "app" / "src" / "main" / "AndroidManifest.xml",
                   "dev.chupa.ChupaActivity");
  require_contains(android / "app" / "src" / "main" / "AndroidManifest.xml",
                   "android.intent.category.LAUNCHER");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "@JavascriptInterface");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "shouldInterceptRequest");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "nativeResolveAsset");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "nativeInit");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "nativeOnMessage");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "nativeDestroy");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "evaluateJavascript");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "runOnUiThread");
  require_contains(android / "app" / "src" / "main" / "java" / "dev" / "chupa" /
                       "ChupaActivity.java",
                   "setWebContentsDebuggingEnabled");
  require_contains(android / "app" / "src" / "main" / "cpp" / "chupa_assets.cpp",
                   "chupa::AssetBundle make_assets()");

  const fs::path flag_project = temp / "android_flag_app";
  require(run_cli(cli, {"init", "android_flag_app", "--android"}, temp) == 0,
          "chupa init --android failed");
  require_file(flag_project / "android" / "settings.gradle.kts");
  require_file(flag_project / "android" / "app" / "src" / "main" / "cpp" /
               "chupa_assets.cpp");
}

fs::path find_executable(const fs::path& build_dir, std::string_view name) {
  const std::string name_string(name);
  const std::vector<fs::path> candidates = {
      build_dir / name_string,
      build_dir / (name_string + ".exe"),
      build_dir / "Debug" / name_string,
      build_dir / "Debug" / (name_string + ".exe"),
      build_dir / "Release" / name_string,
      build_dir / "Release" / (name_string + ".exe"),
  };
  for (const fs::path& candidate : candidates) {
    std::error_code ec;
    if (fs::is_regular_file(candidate, ec)) {
      return candidate;
    }
  }
  return {};
}

void test_generated_vanilla(const fs::path& cli, const fs::path& repo_root,
                            const fs::path& temp) {
  (void)cli;
  const fs::path project = temp / "vanilla_app";
  const fs::path build = project / "build";

  std::vector<std::string> configure = {
      "cmake", "-S", project.string(), "-B", build.string(),
      "-DCHUPA_SOURCE_DIR=" + repo_root.string(), "-DCMAKE_BUILD_TYPE=Debug"};
  std::string error;
  const int configure_code =
      chupa::process::run(configure, {project.string()}, error);
  require(configure_code == 0,
          "generated vanilla configure failed: " + error);

  std::vector<std::string> build_command = {"cmake", "--build",
                                            build.string(), "--parallel"};
#ifdef _WIN32
  build_command.push_back("--config");
  build_command.push_back("Debug");
#endif
  const int build_code =
      chupa::process::run(build_command, {project.string()}, error);
  require(build_code == 0, "generated vanilla build failed: " + error);

  const fs::path executable = find_executable(build, "vanilla_app");
  require(!executable.empty(), "generated vanilla executable was not found");

#if defined(__linux__)
  if (std::getenv("DISPLAY") != nullptr) {
    const int run_code =
        chupa::process::run({executable.string(), "--smoke-test"},
                            {project.string()}, error);
    require(run_code == 0, "generated vanilla app failed: " + error);
    std::cout << "generated vanilla app ran successfully\n";
  } else {
    std::cout << "no DISPLAY; generated vanilla app was compile-checked\n";
  }
#else
  std::cout << "generated vanilla app was compile-checked\n";
#endif
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: chupa_cli_test <chupa-cli> <repo-root>\n";
    return 1;
  }

  const fs::path cli = fs::absolute(argv[1]);
  const fs::path repo_root = fs::absolute(argv[2]);
  TempDir temp;

  try {
    test_help_and_version(cli, temp.path());
    test_template(cli, temp.path(), "vanilla_app", "vanilla");
    test_template(cli, temp.path(), "svelte_app", "svelte-ts");
    test_template(cli, temp.path(), "astro_app", "astro");
    test_android_init(cli, temp.path());
    test_generated_vanilla(cli, repo_root, temp.path());
  } catch (const std::exception& exception) {
    std::cerr << "FAIL: " << exception.what() << "\n";
    return 1;
  }

  std::cout << "chupa CLI tests passed\n";
  return 0;
}
