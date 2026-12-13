#include <chupa/assets.hpp>

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa {
namespace {

int hex_digit(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

std::string percent_decode(std::string_view input) {
  std::string output;
  output.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%' && i + 2 < input.size()) {
      const int high = hex_digit(input[i + 1]);
      const int low = hex_digit(input[i + 2]);
      if (high >= 0 && low >= 0) {
        output.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    output.push_back(input[i]);
  }
  return output;
}

std::string lowercase_extension(std::string_view path) {
  const auto slash = path.find_last_of('/');
  const auto dot = path.find_last_of('.');
  if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
    return {};
  }
  std::string extension(path.substr(dot));
  for (char& c : extension) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return extension;
}

}  // namespace

std::string AssetBundle::normalize_path(std::string_view path) {
  const auto suffix = path.find_first_of("?#");
  if (suffix != std::string_view::npos) {
    path = path.substr(0, suffix);
  }

  constexpr std::string_view kScheme = "chupa://";
  if (path.size() >= kScheme.size() && path.substr(0, kScheme.size()) == kScheme) {
    path.remove_prefix(kScheme.size());
    const auto slash = path.find('/');
    path = slash == std::string_view::npos ? std::string_view("/") : path.substr(slash);
  }

  const std::string decoded = percent_decode(path);
  const bool trailing_slash = !decoded.empty() && decoded.back() == '/';

  std::vector<std::string> segments;
  std::size_t start = 0;
  while (start <= decoded.size()) {
    const std::size_t slash = decoded.find('/', start);
    const std::string_view segment =
        slash == std::string::npos
            ? std::string_view(decoded).substr(start)
            : std::string_view(decoded).substr(start, slash - start);
    if (!segment.empty() && segment != ".") {
      if (segment == "..") {
        if (!segments.empty()) {
          segments.pop_back();
        }
      } else {
        segments.emplace_back(segment);
      }
    }
    if (slash == std::string::npos) {
      break;
    }
    start = slash + 1;
  }

  std::string result;
  for (const auto& segment : segments) {
    result.push_back('/');
    result += segment;
  }
  if (result.empty()) {
    result = "/";
  }
  if (trailing_slash) {
    if (result.back() != '/') {
      result.push_back('/');
    }
    result += "index.html";
  }
  if (result == "/") {
    result = "/index.html";
  }
  return result;
}

std::string_view AssetBundle::infer_mime_type(std::string_view path) {
  const auto suffix = path.find_first_of("?#");
  if (suffix != std::string_view::npos) {
    path = path.substr(0, suffix);
  }

  const std::string extension = lowercase_extension(path);
  if (extension == ".html" || extension == ".htm") {
    return "text/html";
  }
  if (extension == ".js" || extension == ".mjs") {
    return "text/javascript";
  }
  if (extension == ".css") {
    return "text/css";
  }
  if (extension == ".json" || extension == ".map") {
    return "application/json";
  }
  if (extension == ".svg") {
    return "image/svg+xml";
  }
  if (extension == ".png") {
    return "image/png";
  }
  if (extension == ".jpg" || extension == ".jpeg") {
    return "image/jpeg";
  }
  if (extension == ".webp") {
    return "image/webp";
  }
  if (extension == ".woff2") {
    return "font/woff2";
  }
  if (extension == ".woff") {
    return "font/woff";
  }
  if (extension == ".ttf") {
    return "font/ttf";
  }
  if (extension == ".wasm") {
    return "application/wasm";
  }
  if (extension == ".txt") {
    return "text/plain";
  }
  if (extension == ".xml") {
    return "application/xml";
  }
  if (extension == ".ico") {
    return "image/x-icon";
  }
  if (extension == ".gif") {
    return "image/gif";
  }
  if (extension == ".pdf") {
    return "application/pdf";
  }
  return "application/octet-stream";
}

std::string_view AssetBundle::own_mime(std::string_view mime_type) {
  owned_mime_.push_back(std::make_unique<std::string>(mime_type));
  return *owned_mime_.back();
}

void AssetBundle::add(std::string path, std::span<const std::uint8_t> data,
                      std::string_view mime_type) {
  std::string normalized = normalize_path(path);
  const std::string_view mime =
      mime_type.empty() ? infer_mime_type(normalized) : own_mime(mime_type);
  assets_.insert_or_assign(std::move(normalized), Asset{data, mime});
}

void AssetBundle::add_text(std::string path, std::string text, std::string_view mime_type) {
  auto owned = std::make_unique<std::string>(std::move(text));
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(owned->data());
  const std::span<const std::uint8_t> data(bytes, owned->size());
  owned_text_.push_back(std::move(owned));
  add(std::move(path), data, mime_type);
}

void AssetBundle::add_bytes(std::string path, std::vector<std::uint8_t> data,
                            std::string_view mime_type) {
  auto owned = std::make_unique<std::vector<std::uint8_t>>(std::move(data));
  const std::span<const std::uint8_t> view(owned->data(), owned->size());
  owned_bytes_.push_back(std::move(owned));
  add(std::move(path), view, mime_type);
}

const Asset* AssetBundle::find(std::string_view path) const {
  const std::string normalized = normalize_path(path);
  const auto it = assets_.find(normalized);
  if (it != assets_.end()) {
    return &it->second;
  }
  if (spa_fallback_ && normalized != "/index.html") {
    const auto fallback = assets_.find("/index.html");
    if (fallback != assets_.end()) {
      return &fallback->second;
    }
  }
  return nullptr;
}

void AssetBundle::clear() {
  assets_.clear();
  owned_mime_.clear();
  owned_text_.clear();
  owned_bytes_.clear();
  spa_fallback_ = false;
}

}  // namespace chupa
