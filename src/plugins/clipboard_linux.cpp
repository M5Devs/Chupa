#include "detail.hpp"

#include <gtk/gtk.h>

#include <string>
#include <string_view>

namespace chupa::plugins::detail {
namespace {

bool ensure_gtk() {
  static const bool initialized = [] {
    int argc = 0;
    char** argv = nullptr;
    return gtk_init_check(&argc, &argv) != FALSE;
  }();
  return initialized;
}

}  // namespace

std::string clipboard_write_text(std::string_view text) {
  if (!ensure_gtk()) {
    return "clipboard unavailable";
  }
  GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  if (clipboard == nullptr) {
    return "clipboard unavailable";
  }
  gtk_clipboard_set_text(clipboard, text.data(), static_cast<int>(text.size()));
  return {};
}

std::string clipboard_read_text() {
  if (!ensure_gtk()) {
    return "clipboard unavailable";
  }
  GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  if (clipboard == nullptr) {
    return "clipboard unavailable";
  }
  gchar* text = gtk_clipboard_wait_for_text(clipboard);
  if (text == nullptr) {
    return {};
  }
  std::string result(text);
  g_free(text);
  return result;
}

}  // namespace chupa::plugins::detail
