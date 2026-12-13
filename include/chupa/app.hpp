#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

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
  void show();
  void close();
  void run();
  void quit();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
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
  void run();
  void quit();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace chupa
