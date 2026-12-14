#include <chupa/plugins.hpp>

#include <chupa/app.hpp>

#include "detail.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace chupa::plugins {
namespace {

const nlohmann::json* first_options(const nlohmann::json& args) {
  if (args.is_object()) {
    return &args;
  }
  if (args.is_array() && !args.empty() && args[0].is_object()) {
    return &args[0];
  }
  return nullptr;
}

std::string string_value(const nlohmann::json& object, const char* key) {
  const auto found = object.find(key);
  if (found == object.end() || !found->is_string()) {
    return {};
  }
  return found->get<std::string>();
}

std::string normalize_pattern(std::string pattern) {
  if (pattern.empty()) {
    return pattern;
  }
  if (pattern.front() == '*') {
    return pattern;
  }
  if (pattern.find('.') == std::string::npos) {
    return "*." + pattern;
  }
  return "*" + pattern;
}

std::string trim(std::string value) {
  const auto first = std::find_if(value.begin(), value.end(),
                                  [](unsigned char c) { return !std::isspace(c); });
  value.erase(value.begin(), first);
  const auto last = std::find_if(value.rbegin(), value.rend(),
                                 [](unsigned char c) { return !std::isspace(c); });
  value.erase(last.base(), value.end());
  return value;
}

void append_patterns(const nlohmann::json& value, std::vector<std::string>& patterns) {
  if (value.is_string()) {
    const std::string raw = value.get<std::string>();
    std::size_t start = 0;
    while (start <= raw.size()) {
      const std::size_t comma = raw.find(',', start);
      const std::size_t end = comma == std::string::npos ? raw.size() : comma;
      std::string item = trim(raw.substr(start, end - start));
      if (!item.empty()) {
        patterns.push_back(normalize_pattern(std::move(item)));
      }
      if (comma == std::string::npos) {
        break;
      }
      start = comma + 1;
    }
    return;
  }
  if (value.is_array()) {
    for (const auto& item : value) {
      append_patterns(item, patterns);
    }
  }
}

DialogOptions parse_options(const nlohmann::json& args) {
  DialogOptions options;
  const nlohmann::json* object = first_options(args);
  if (object == nullptr) {
    return options;
  }

  options.title = string_value(*object, "title");
  options.default_path = string_value(*object, "default_path");

  const auto filters = object->find("filters");
  if (filters == object->end() || !filters->is_array()) {
    return options;
  }

  for (const auto& filter : *filters) {
    if (filter.is_string()) {
      options.filters.push_back(DialogFilter{filter.get<std::string>(), {filter.get<std::string>()}});
      continue;
    }
    if (!filter.is_object()) {
      continue;
    }
    DialogFilter parsed;
    parsed.name = string_value(filter, "name");
    if (parsed.name.empty()) {
      parsed.name = "Files";
    }
    const auto patterns = filter.find("patterns");
    if (patterns != filter.end()) {
      append_patterns(*patterns, parsed.patterns);
    }
    const auto extensions = filter.find("extensions");
    if (extensions != filter.end()) {
      append_patterns(*extensions, parsed.patterns);
    }
    if (!parsed.patterns.empty()) {
      options.filters.push_back(std::move(parsed));
    }
  }
  return options;
}

nlohmann::json run_dialog(detail::DialogKind kind, const nlohmann::json& args) {
  const DialogOptions options = parse_options(args);
  const std::optional<std::string> result = detail::show_dialog(kind, options);
  return result ? nlohmann::json(*result) : nlohmann::json(nullptr);
}

}  // namespace

std::string_view DialogPlugin::name() const { return "dialog"; }

void DialogPlugin::on_register(App& app) {
  app.bind_raw(
      "plugin:dialog|open_file",
      [](const nlohmann::json& args) {
        return run_dialog(detail::DialogKind::open_file, args);
      },
      CommandOptions{});
  app.bind_raw(
      "plugin:dialog|save_file",
      [](const nlohmann::json& args) {
        return run_dialog(detail::DialogKind::save_file, args);
      },
      CommandOptions{});
  app.bind_raw(
      "plugin:dialog|open_folder",
      [](const nlohmann::json& args) {
        return run_dialog(detail::DialogKind::open_folder, args);
      },
      CommandOptions{});
}

}  // namespace chupa::plugins
