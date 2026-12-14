#include "detail.hpp"

#import <Cocoa/Cocoa.h>

#include <string>
#include <string_view>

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

}  // namespace

std::string clipboard_write_text(std::string_view text) {
  NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
  if (pasteboard == nil) {
    return "clipboard unavailable";
  }
  [pasteboard clearContents];
  if (![pasteboard setString:to_nsstring(text) forType:NSPasteboardTypeString]) {
    return "clipboard unavailable";
  }
  return {};
}

std::string clipboard_read_text() {
  NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
  if (pasteboard == nil) {
    return "clipboard unavailable";
  }
  return from_nsstring([pasteboard stringForType:NSPasteboardTypeString]);
}

}  // namespace chupa::plugins::detail
