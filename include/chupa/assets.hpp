#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace chupa {

// Non-owning view of an embedded asset. The data and MIME type must outlive
// the Asset. AssetBundle keeps ownership for assets added through its
// add_text()/add_bytes() helpers and for generated bundles.
struct Asset {
  std::span<const std::uint8_t> data;
  std::string_view mime_type;
};

// Toolkit-free in-memory asset registry used by the chupa:// scheme handler.
//
// Lookup paths are normalized to a leading slash, query strings and fragments
// are stripped, "." / ".." segments are resolved, and a trailing slash maps to
// index.html. Paths such as "chupa://app/" therefore resolve to "/index.html".
class AssetBundle {
 public:
  AssetBundle() = default;
  AssetBundle(AssetBundle&&) = default;
  AssetBundle& operator=(AssetBundle&&) = default;
  AssetBundle(const AssetBundle&) = delete;
  AssetBundle& operator=(const AssetBundle&) = delete;

  // Registers a non-owning byte range. The caller must keep the bytes alive
  // for as long as the bundle is used.
  void add(std::string path, std::span<const std::uint8_t> data,
           std::string_view mime_type = {});

  // Registers a text asset, taking ownership of the bytes.
  void add_text(std::string path, std::string text, std::string_view mime_type = {});

  // Registers a binary asset, taking ownership of the bytes.
  void add_bytes(std::string path, std::vector<std::uint8_t> data,
                 std::string_view mime_type = {});

  // Returns nullptr when the path is absent (unless SPA fallback is enabled).
  const Asset* find(std::string_view path) const;

  // Optional SPA behavior: unknown paths resolve to /index.html.
  void set_spa_fallback(bool enabled) { spa_fallback_ = enabled; }
  bool spa_fallback() const { return spa_fallback_; }

  bool empty() const { return assets_.empty(); }
  std::size_t size() const { return assets_.size(); }
  void clear();

  // Clean path normalization. Returns "/index.html" for empty/root paths and
  // for paths ending in a slash.
  static std::string normalize_path(std::string_view path);

  // Infers a web MIME type from the path's extension.
  static std::string_view infer_mime_type(std::string_view path);

 private:
  std::string_view own_mime(std::string_view mime_type);

  std::unordered_map<std::string, Asset> assets_;
  std::vector<std::unique_ptr<std::string>> owned_mime_;
  std::vector<std::unique_ptr<std::string>> owned_text_;
  std::vector<std::unique_ptr<std::vector<std::uint8_t>>> owned_bytes_;
  bool spa_fallback_ = false;
};

}  // namespace chupa
