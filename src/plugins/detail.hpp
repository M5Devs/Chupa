#pragma once

#include <chupa/plugins.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace chupa::plugins::detail {

enum class DialogKind {
  open_file,
  save_file,
  open_folder,
};

std::optional<std::string> show_dialog(DialogKind kind,
                                       const DialogOptions& options);

// Returns an empty string on success, or a human-readable error. Android
// returns "unsupported on Android".
std::string clipboard_write_text(std::string_view text);

// Returns clipboard text, or "unsupported on Android" on Android.
std::string clipboard_read_text();

}  // namespace chupa::plugins::detail
