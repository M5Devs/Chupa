#include "detail.hpp"

#include <windows.h>

#include <cstring>
#include <string>
#include <string_view>

namespace chupa::plugins::detail {
namespace {

std::wstring utf8_to_wide(std::string_view value) {
  if (value.empty()) {
    return {};
  }
  const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                      static_cast<int>(value.size()), result.data(), length);
  return result;
}

std::string wide_to_utf8(std::wstring_view value) {
  if (value.empty()) {
    return {};
  }
  const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0,
                                         nullptr, nullptr);
  if (length <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), length, nullptr, nullptr);
  return result;
}

}  // namespace

std::string clipboard_write_text(std::string_view text) {
  if (!OpenClipboard(nullptr)) {
    return "clipboard unavailable";
  }
  if (!EmptyClipboard()) {
    CloseClipboard();
    return "clipboard unavailable";
  }
  const std::wstring wide = utf8_to_wide(text);
  const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory == nullptr) {
    CloseClipboard();
    return "clipboard unavailable";
  }
  void* destination = GlobalLock(memory);
  if (destination == nullptr) {
    GlobalFree(memory);
    CloseClipboard();
    return "clipboard unavailable";
  }
  std::memcpy(destination, wide.c_str(), bytes);
  GlobalUnlock(memory);
  if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
    GlobalFree(memory);
    CloseClipboard();
    return "clipboard unavailable";
  }
  CloseClipboard();
  return {};
}

std::string clipboard_read_text() {
  if (!OpenClipboard(nullptr)) {
    return "clipboard unavailable";
  }
  HANDLE data = GetClipboardData(CF_UNICODETEXT);
  if (data == nullptr) {
    CloseClipboard();
    return {};
  }
  const auto* wide = static_cast<const wchar_t*>(GlobalLock(data));
  if (wide == nullptr) {
    CloseClipboard();
    return {};
  }
  std::string result = wide_to_utf8(wide);
  GlobalUnlock(data);
  CloseClipboard();
  return result;
}

}  // namespace chupa::plugins::detail
