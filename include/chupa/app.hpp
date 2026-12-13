#pragma once

#include <chupa/ipc.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace chupa {

struct AppConfig {
  std::string title = "Chupa";
  int width = 800;
  int height = 600;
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

  // Registers a typed IPC command. Argument and return types are deduced from
  // the callable; JSON values are decoded positionally from the invoke args.
  template <typename Callable>
  void bind(std::string name, Callable&& callable) {
    router().bind(std::move(name), std::forward<Callable>(callable));
  }

  void bind_raw(std::string name,
                std::function<nlohmann::json(const nlohmann::json&)> handler) {
    router().bind_raw(std::move(name), std::move(handler));
  }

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

  template <typename Callable>
  void bind(std::string name, Callable&& callable) {
    window().bind(std::move(name), std::forward<Callable>(callable));
  }

  void bind_raw(std::string name,
                std::function<nlohmann::json(const nlohmann::json&)> handler) {
    window().bind_raw(std::move(name), std::move(handler));
  }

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
};

}  // namespace chupa
