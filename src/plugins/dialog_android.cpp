#include "detail.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace chupa::plugins::detail {

std::optional<std::string> show_dialog(DialogKind, const DialogOptions&) {
  return std::string("unsupported on Android");
}

}  // namespace chupa::plugins::detail
