#include <chupa/plugins.hpp>

#include <chupa/app.hpp>

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa::plugins {

SingleInstancePlugin::SingleInstancePlugin(std::string app_id,
                                           std::vector<std::string> args)
    : app_id_(std::move(app_id)), args_(std::move(args)) {}

SingleInstancePlugin::~SingleInstancePlugin() = default;

std::string_view SingleInstancePlugin::name() const { return "single-instance"; }

void SingleInstancePlugin::on_register(App& app) {
  guard_ = std::make_unique<SingleInstanceGuard>(app_id_, args_);
  if (!guard_->is_primary()) {
    return;
  }
  guard_->set_callback([&app](std::vector<std::string> forwarded) {
    nlohmann::json payload;
    payload["args"] = std::move(forwarded);
    app.emit("single-instance", payload);
  });
}

void SingleInstancePlugin::on_shutdown(App& app) {
  (void)app;
  guard_.reset();
}

bool SingleInstancePlugin::is_primary() const noexcept {
  return guard_ != nullptr && guard_->is_primary();
}

}  // namespace chupa::plugins
