#include "detail.hpp"

#include <string>
#include <string_view>

namespace chupa::plugins::detail {

std::string clipboard_write_text(std::string_view) {
  return "unsupported on Android";
}

std::string clipboard_read_text() { return "unsupported on Android"; }

}  // namespace chupa::plugins::detail
