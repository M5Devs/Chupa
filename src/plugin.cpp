#include <chupa/plugin.hpp>

#include <chupa/app.hpp>

#include <exception>
#include <utility>

namespace chupa::detail {

PluginRegistry::~PluginRegistry() { shutdown(); }

void PluginRegistry::add(std::unique_ptr<Plugin> plugin) {
  if (!plugin) {
    return;
  }

  Plugin* raw = plugin.get();
  plugins_.push_back(std::move(plugin));
  try {
    raw->on_register(*app_);
  } catch (...) {
    plugins_.pop_back();
    throw;
  }
}

void PluginRegistry::shutdown() noexcept {
  while (!plugins_.empty()) {
    std::unique_ptr<Plugin> plugin = std::move(plugins_.back());
    plugins_.pop_back();
    try {
      plugin->on_shutdown(*app_);
    } catch (...) {
      // Shutdown must not throw out of App's destructor.
    }
  }
}

}  // namespace chupa::detail
