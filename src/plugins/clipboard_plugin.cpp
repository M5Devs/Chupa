#include <chupa/plugins.hpp>

#include <chupa/app.hpp>

#include "detail.hpp"

#include <string>
#include <string_view>

namespace chupa::plugins {

std::string_view ClipboardPlugin::name() const { return "clipboard"; }

void ClipboardPlugin::on_register(App& app) {
  app.bind(
      "plugin:clipboard|write_text",
      [](std::string text) { return detail::clipboard_write_text(text); },
      CommandOptions{});
  app.bind(
      "plugin:clipboard|read_text",
      []() { return detail::clipboard_read_text(); },
      CommandOptions{});
}

}  // namespace chupa::plugins
