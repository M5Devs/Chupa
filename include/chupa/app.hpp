#pragma once

#include <chupa/assets.hpp>
#include <chupa/ipc.hpp>
#include <chupa/plugin.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace chupa {

struct AppConfig {
  std::string title = "Chupa";
  int width = 800;
  int height = 600;
  bool resizable = true;
  bool decorations = true;
  bool devtools = false;
  int min_width = 0;
  int min_height = 0;
};

class Window {
 public:
  explicit Window(AppConfig config = {});
  ~Window();

  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;
  Window(Window&&) = delete;
  Window& operator=(Window&&) = delete;

  void set_html(std::string_view html);
  void navigate(std::string_view url);
  void eval_js(std::string_view script);
  void on_message(std::function<void(std::string_view)> cb);

  void set_title(std::string_view title);
  void set_size(int width, int height);
  void set_min_size(int width, int height);
  void set_resizable(bool resizable);
  void set_decorations(bool decorated);
  void minimize();
  void maximize();
  void center();
  void open_devtools();

  // Replaces the in-memory chupa:// asset bundle.
  void set_assets(AssetBundle bundle);

  // Adds or replaces a text asset. The bundle takes ownership of the bytes.
  void register_asset(std::string path, std::string text,
                      std::string_view mime_type = {});

  // Adds or replaces a non-owning binary asset. The caller must keep the bytes
  // alive for as long as the window serves chupa:// requests.
  void register_asset(std::string path, std::span<const std::uint8_t> data,
                      std::string_view mime_type = {});

  // Adds or replaces a binary asset. The bundle takes ownership of the bytes.
  void register_asset(std::string path, std::vector<std::uint8_t> data,
                      std::string_view mime_type = {});

  // Registers a typed IPC command. Argument and return types are deduced from
  // the callable; JSON values are decoded positionally from the invoke args.
  template <typename Callable>
  void bind(std::string name, Callable&& callable, CommandOptions options = {}) {
    router().bind(std::move(name), std::forward<Callable>(callable), std::move(options));
  }

  void bind_raw(std::string name,
                std::function<nlohmann::json(const nlohmann::json&)> handler,
                CommandOptions options = {}) {
    router().bind_raw(std::move(name), std::move(handler), std::move(options));
  }

  void bind_binary(std::string name, IpcRouter::BinaryHandler handler,
                   CommandOptions options = {}) {
    router().bind_binary(std::move(name), std::move(handler), std::move(options));
  }

  void allow_dev_origin(std::string origin) { router().allow_origin(std::move(origin)); }
  void set_default_ipc_policy(CommandOptions policy) {
    router().set_default_policy(std::move(policy));
  }
  Channel get_channel(std::uint64_t id) { return router().get_channel(id); }

  // C++ -> JS event.
  template <typename Payload = std::nullptr_t>
  void emit(std::string_view event_name, Payload&& payload = nullptr) {
    router().emit(event_name, std::forward<Payload>(payload));
  }

  // JS -> C++ event. The returned handle stays active until unlisten().
  template <typename Callback>
  ListenerHandle listen(std::string name, Callback&& callback) {
    return router().listen(std::move(name), std::forward<Callback>(callback));
  }

  void show();
  void close();
  void run();
  void quit();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  IpcRouter& router();
};

class App {
 public:
  explicit App(AppConfig config = {});
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;
  App(App&&) = delete;
  App& operator=(App&&) = delete;

  Window& window();

  // Registers a plugin and immediately invokes Plugin::on_register(). The App
  // owns the plugin until shutdown, then calls Plugin::on_shutdown().
  void add_plugin(std::unique_ptr<Plugin> plugin) {
    plugins_->add(std::move(plugin));
  }

  template <typename T, typename... Args>
  T& add_plugin(Args&&... args) {
    static_assert(std::is_base_of_v<Plugin, T>, "add_plugin<T> requires a chupa::Plugin");
    auto plugin = std::make_unique<T>(std::forward<Args>(args)...);
    T& reference = *plugin;
    add_plugin(std::move(plugin));
    return reference;
  }

  void set_title(std::string_view title) { window().set_title(title); }
  void set_size(int width, int height) { window().set_size(width, height); }
  void set_min_size(int width, int height) { window().set_min_size(width, height); }
  void set_resizable(bool resizable) { window().set_resizable(resizable); }
  void set_decorations(bool decorated) { window().set_decorations(decorated); }
  void minimize() { window().minimize(); }
  void maximize() { window().maximize(); }
  void center() { window().center(); }
  void open_devtools() { window().open_devtools(); }

  void set_assets(AssetBundle bundle) { window().set_assets(std::move(bundle)); }

  void register_asset(std::string path, std::string text,
                      std::string_view mime_type = {}) {
    window().register_asset(std::move(path), std::move(text), mime_type);
  }

  void register_asset(std::string path, std::span<const std::uint8_t> data,
                      std::string_view mime_type = {}) {
    window().register_asset(std::move(path), data, mime_type);
  }

  void register_asset(std::string path, std::vector<std::uint8_t> data,
                      std::string_view mime_type = {}) {
    window().register_asset(std::move(path), std::move(data), mime_type);
  }

  template <typename Callable>
  void bind(std::string name, Callable&& callable, CommandOptions options = {}) {
    window().bind(std::move(name), std::forward<Callable>(callable), std::move(options));
  }

  void bind_raw(std::string name,
                std::function<nlohmann::json(const nlohmann::json&)> handler,
                CommandOptions options = {}) {
    window().bind_raw(std::move(name), std::move(handler), std::move(options));
  }

  void bind_binary(std::string name, IpcRouter::BinaryHandler handler,
                   CommandOptions options = {}) {
    window().bind_binary(std::move(name), std::move(handler), std::move(options));
  }

  void allow_dev_origin(std::string origin) { window().allow_dev_origin(std::move(origin)); }
  void set_default_ipc_policy(CommandOptions policy) {
    window().set_default_ipc_policy(std::move(policy));
  }
  Channel get_channel(std::uint64_t id) { return window().get_channel(id); }

  template <typename Payload = std::nullptr_t>
  void emit(std::string_view event_name, Payload&& payload = nullptr) {
    window().emit(event_name, std::forward<Payload>(payload));
  }

  template <typename Callback>
  ListenerHandle listen(std::string name, Callback&& callback) {
    return window().listen(std::move(name), std::forward<Callback>(callback));
  }

  void run();
  void quit();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  // Declared after impl_ so plugins shut down before the Window is destroyed.
  std::unique_ptr<detail::PluginRegistry> plugins_ =
      std::make_unique<detail::PluginRegistry>(this);
};

}  // namespace chupa
