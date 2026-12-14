#include "detail.hpp"

#import <Cocoa/Cocoa.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chupa::plugins::detail {
namespace {

NSString* to_nsstring(std::string_view value) {
  if (value.empty()) {
    return @"";
  }
  return [[NSString alloc] initWithBytes:value.data()
                                 length:value.size()
                               encoding:NSUTF8StringEncoding];
}

std::string from_nsstring(NSString* value) {
  if (value == nil) {
    return {};
  }
  const char* utf8 = value.UTF8String;
  return utf8 != nullptr ? std::string(utf8) : std::string();
}

NSArray<NSString*>* allowed_extensions(const std::vector<DialogFilter>& filters) {
  NSMutableArray<NSString*>* extensions = [NSMutableArray array];
  for (const DialogFilter& filter : filters) {
    for (const std::string& pattern : filter.patterns) {
      std::string extension = pattern;
      if (extension.rfind("*.", 0) == 0) {
        extension.erase(0, 2);
      } else if (!extension.empty() && extension.front() == '*') {
        extension.erase(extension.begin());
      }
      if (!extension.empty()) {
        [extensions addObject:to_nsstring(extension)];
      }
    }
  }
  return extensions;
}

}  // namespace

std::optional<std::string> show_dialog(DialogKind kind,
                                       const DialogOptions& options) {
  @autoreleasepool {
    NSSavePanel* panel = nil;
    if (kind == DialogKind::save_file) {
      panel = [NSSavePanel savePanel];
    } else {
      NSOpenPanel* open_panel = [NSOpenPanel openPanel];
      open_panel.canChooseFiles = kind == DialogKind::open_file;
      open_panel.canChooseDirectories = kind == DialogKind::open_folder;
      open_panel.allowsMultipleSelection = NO;
      open_panel.resolvesAliases = YES;
      panel = open_panel;
    }
    if (panel == nil) {
      return std::nullopt;
    }

    if (!options.title.empty()) {
      panel.title = to_nsstring(options.title);
    }

    if (!options.default_path.empty()) {
      NSURL* url = [NSURL fileURLWithPath:to_nsstring(options.default_path)];
      if (url != nil) {
        panel.directoryURL = url;
        if (kind == DialogKind::save_file) {
          panel.nameFieldStringValue = url.lastPathComponent;
        }
      }
    }

    NSArray<NSString*>* extensions = allowed_extensions(options.filters);
    if (extensions.count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      panel.allowedFileTypes = extensions;
#pragma clang diagnostic pop
    }

    if ([panel runModal] != NSModalResponseOK || panel.URL == nil) {
      return std::nullopt;
    }
    return from_nsstring(panel.URL.path);
  }
}

}  // namespace chupa::plugins::detail
