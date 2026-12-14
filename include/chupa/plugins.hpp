#pragma once

#include <chupa/plugin.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa::plugins {

struct DialogFilter {
  std::string name;
  std::vector<std::string> patterns;
};

struct DialogOptions {
  std::string title;
  std::string default_path;
  std::vector<DialogFilter> filters;
};

// Native open/save/folder dialogs exposed as plugin:dialog|* commands.
class DialogPlugin final : public Plugin {
 public:
  std::string_view name() const override;
  void on_register(App& app) override;
};

// Native text clipboard exposed as plugin:clipboard|* commands.
class ClipboardPlugin final : public Plugin {
 public:
  std::string_view name() const override;
  void on_register(App& app) override;
};

// Owns the platform single-instance lock and forwarding channel. The first
// guard for an app id is primary. Later guards forward their args to the
// primary callback and report is_primary() == false.
class SingleInstanceGuard {
 public:
  explicit SingleInstanceGuard(std::string app_id,
                               std::vector<std::string> args = {});
  ~SingleInstanceGuard();

  SingleInstanceGuard(const SingleInstanceGuard&) = delete;
  SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;
  SingleInstanceGuard(SingleInstanceGuard&&) = delete;
  SingleInstanceGuard& operator=(SingleInstanceGuard&&) = delete;

  bool is_primary() const noexcept;
  void set_callback(std::function<void(std::vector<std::string>)> callback);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Registers a single-instance guard and emits "single-instance" with
// {"args": [...]} whenever another process forwards arguments to the primary.
class SingleInstancePlugin final : public Plugin {
 public:
  explicit SingleInstancePlugin(std::string app_id,
                                std::vector<std::string> args = {});
  ~SingleInstancePlugin() override;

  std::string_view name() const override;
  void on_register(App& app) override;
  void on_shutdown(App& app) override;

  bool is_primary() const noexcept;
  const std::string& app_id() const noexcept { return app_id_; }

 private:
  std::string app_id_;
  std::vector<std::string> args_;
  std::unique_ptr<SingleInstanceGuard> guard_;
};

}  // namespace chupa::plugins
