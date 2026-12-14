#pragma once

#include <memory>
#include <string_view>
#include <vector>

namespace chupa {

class App;

// Base class for optional Chupa application extensions. Plugins are registered
// with App::add_plugin(), which calls on_register() immediately. on_shutdown()
// is called in reverse registration order while the App and its Window are
// still alive.
class Plugin {
 public:
  virtual ~Plugin() = default;

  virtual std::string_view name() const = 0;
  virtual void on_register(App& app) = 0;
  virtual void on_shutdown(App& app) { (void)app; }
};

namespace detail {

// Owns plugin instances and drives their lifecycle. Kept out of App's platform
// specific implementation so plugin storage is identical on every platform.
class PluginRegistry {
 public:
  explicit PluginRegistry(App* app) noexcept : app_(app) {}
  ~PluginRegistry();

  PluginRegistry(const PluginRegistry&) = delete;
  PluginRegistry& operator=(const PluginRegistry&) = delete;
  PluginRegistry(PluginRegistry&&) = delete;
  PluginRegistry& operator=(PluginRegistry&&) = delete;

  void add(std::unique_ptr<Plugin> plugin);
  void shutdown() noexcept;

 private:
  App* app_ = nullptr;
  std::vector<std::unique_ptr<Plugin>> plugins_;
};

}  // namespace detail
}  // namespace chupa
