#include "detail.hpp"

#include <gtk/gtk.h>

#include <optional>
#include <string>
#include <vector>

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

GtkFileChooserAction action_for(DialogKind kind) {
  switch (kind) {
    case DialogKind::save_file:
      return GTK_FILE_CHOOSER_ACTION_SAVE;
    case DialogKind::open_folder:
      return GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER;
    case DialogKind::open_file:
    default:
      return GTK_FILE_CHOOSER_ACTION_OPEN;
  }
}

const char* default_title(DialogKind kind) {
  switch (kind) {
    case DialogKind::save_file:
      return "Save File";
    case DialogKind::open_folder:
      return "Select Folder";
    case DialogKind::open_file:
    default:
      return "Open File";
  }
}

}  // namespace

std::optional<std::string> show_dialog(DialogKind kind,
                                       const DialogOptions& options) {
  if (!ensure_gtk()) {
    return std::nullopt;
  }

  const std::string title =
      options.title.empty() ? std::string(default_title(kind)) : options.title;
  const char* accept = kind == DialogKind::save_file ? "_Save" : "_Open";
  GtkFileChooserNative* native = gtk_file_chooser_native_new(
      title.c_str(), nullptr, action_for(kind), accept, "_Cancel");
  if (native == nullptr) {
    return std::nullopt;
  }

  GtkFileChooser* chooser = GTK_FILE_CHOOSER(native);
  if (!options.default_path.empty()) {
    if (kind == DialogKind::save_file) {
      gtk_file_chooser_set_current_name(chooser, options.default_path.c_str());
    } else if (!gtk_file_chooser_set_filename(chooser, options.default_path.c_str())) {
      gtk_file_chooser_set_current_folder(chooser, options.default_path.c_str());
    }
  }

  for (const DialogFilter& filter : options.filters) {
    GtkFileFilter* gtk_filter = gtk_file_filter_new();
    if (gtk_filter == nullptr) {
      continue;
    }
    if (!filter.name.empty()) {
      gtk_file_filter_set_name(gtk_filter, filter.name.c_str());
    }
    for (const std::string& pattern : filter.patterns) {
      gtk_file_filter_add_pattern(gtk_filter, pattern.c_str());
    }
    gtk_file_chooser_add_filter(chooser, gtk_filter);
  }

  std::optional<std::string> result;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(native)) == GTK_RESPONSE_ACCEPT) {
    gchar* filename = gtk_file_chooser_get_filename(chooser);
    if (filename != nullptr) {
      result = std::string(filename);
      g_free(filename);
    }
  }
  gtk_native_dialog_destroy(GTK_NATIVE_DIALOG(native));
  return result;
}

}  // namespace chupa::plugins::detail
