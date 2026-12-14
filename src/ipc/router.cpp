#include <chupa/ipc.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa {
namespace {

constexpr char kShim[] = R"JS((function () {
  var chupa = window.chupa = window.chupa || {};

  if (typeof chupa.postMessage !== "function") {
    chupa.postMessage = function (message) {
      var text = String(message);
      if (window.webkit && window.webkit.messageHandlers &&
          window.webkit.messageHandlers.chupa) {
        window.webkit.messageHandlers.chupa.postMessage(text);
      } else if (window.chrome && window.chrome.webview &&
                 typeof window.chrome.webview.postMessage === "function") {
        window.chrome.webview.postMessage(text);
      } else if (window.__chupaAndroid &&
                 typeof window.__chupaAndroid.postMessage === "function") {
        window.__chupaAndroid.postMessage(text);
      }
    };
  }

  function decodeBinary(value) {
    if (value && typeof value === "object" && typeof value.__chupa_binary === "string") {
      try {
        var raw = atob(value.__chupa_binary);
        var bytes = new Uint8Array(raw.length);
        for (var i = 0; i < raw.length; ++i) {
          bytes[i] = raw.charCodeAt(i);
        }
        return bytes.buffer;
      } catch (error) {
        return value;
      }
    }
    return value;
  }

  function canFetch() {
    return window.location.protocol === "chupa:" && !window.__chupaAndroid;
  }

  if (typeof chupa.invoke === "function" && typeof chupa.listen === "function" &&
      typeof chupa.emit === "function" && typeof chupa.__dispatchEvent === "function" &&
      typeof chupa.createChannel === "function") {
    return;
  }

  var nextId = 1;
  var pending = new Map();
  var listeners = new Map();
  var channels = new Map();
  var nextChannelId = 1;

  function postInvoke(cmd, args) {
    return new Promise(function (resolve, reject) {
      var id = nextId++;
      pending.set(id, { resolve: resolve, reject: reject });
      chupa.postMessage(JSON.stringify({
        __chupa_type: "invoke",
        id: id,
        cmd: String(cmd),
        args: args === undefined || args === null ? [] : args
      }));
    });
  }

  chupa.invoke = function (cmd, args) {
    var normalizedArgs = args === undefined || args === null ? [] : args;
    if (!canFetch()) {
      return postInvoke(cmd, normalizedArgs);
    }

    var url = "chupa://__ipc/" + encodeURIComponent(String(cmd));
    return fetch(url, {
      method: "POST",
      body: JSON.stringify(normalizedArgs)
    }).then(function (response) {
      if (!response.ok) {
        return response.text().then(function (text) {
          var message = "IPC " + response.status;
          try {
            var parsed = JSON.parse(text);
            if (parsed && parsed.error) {
              message = String(parsed.error);
            }
          } catch (ignored) {
          }
          throw new Error(message);
        });
      }
      var contentType = response.headers.get("content-type") || "";
      var binaryHeader = response.headers.get("x-chupa-binary") || "";
      if (binaryHeader === "1" || contentType.indexOf("application/octet-stream") !== -1) {
        return response.arrayBuffer();
      }
      return response.json();
    }, function () {
      return postInvoke(cmd, normalizedArgs);
    });
  };

  chupa.__onInvokeResult = function (id, ok, payload) {
    var entry = pending.get(id);
    if (!entry) {
      return;
    }
    pending.delete(id);
    if (ok) {
      entry.resolve(decodeBinary(payload));
    } else {
      entry.reject(new Error(String(payload)));
    }
  };

  chupa.createChannel = function (onData, onClose) {
    var id = nextChannelId++;
    channels.set(id, {
      onData: typeof onData === "function" ? onData : function () {},
      onClose: typeof onClose === "function" ? onClose : function () {}
    });
    chupa.postMessage(JSON.stringify({ __chupa_type: "channel_open", id: id }));
    return {
      id: id,
      close: function () {
        var entry = channels.get(id);
        if (!entry) {
          return;
        }
        channels.delete(id);
        chupa.postMessage(JSON.stringify({ __chupa_type: "channel_close", id: id }));
        entry.onClose();
      }
    };
  };

  chupa.__onChannelData = function (id, payload) {
    var entry = channels.get(Number(id));
    if (!entry) {
      return;
    }
    try {
      entry.onData(decodeBinary(payload));
    } catch (error) {
      if (window.console && window.console.error) {
        window.console.error(error);
      }
    }
  };

  chupa.__onChannelClose = function (id) {
    var key = Number(id);
    var entry = channels.get(key);
    if (!entry) {
      return;
    }
    channels.delete(key);
    entry.onClose();
  };

  chupa.listen = function (event, callback) {
    var name = String(event);
    if (typeof callback !== "function") {
      throw new TypeError("chupa.listen callback must be a function");
    }
    var bucket = listeners.get(name);
    if (!bucket) {
      bucket = new Set();
      listeners.set(name, bucket);
    }
    bucket.add(callback);
    var active = true;
    return function unlisten() {
      if (!active) {
        return;
      }
      active = false;
      var current = listeners.get(name);
      if (current) {
        current.delete(callback);
        if (current.size === 0) {
          listeners.delete(name);
        }
      }
    };
  };

  chupa.emit = function (event, payload) {
    chupa.postMessage(JSON.stringify({
      __chupa_type: "emit",
      event: String(event),
      payload: payload === undefined ? null : payload
    }));
  };

  chupa.__dispatchEvent = function (event, payload) {
    var bucket = listeners.get(String(event));
    if (!bucket) {
      return;
    }
    Array.from(bucket).forEach(function (callback) {
      try {
        callback(payload);
      } catch (error) {
        if (window.console && window.console.error) {
          window.console.error(error);
        }
      }
    });
  };
})();)JS";

std::string trim_copy(std::string_view value) {
  std::size_t begin = 0;
  std::size_t end = value.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
    ++begin;
  }
  while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
    --end;
  }
  return std::string(value.substr(begin, end - begin));
}

std::string lower_ascii(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

std::string upper_ascii(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    return static_cast<char>(std::toupper(c));
  });
  return value;
}

std::string base64_encode(const std::vector<std::uint8_t>& data) {
  static constexpr char kAlphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string output;
  output.reserve(((data.size() + 2) / 3) * 4);
  std::size_t index = 0;
  while (index + 2 < data.size()) {
    const std::uint32_t value = (static_cast<std::uint32_t>(data[index]) << 16) |
                                (static_cast<std::uint32_t>(data[index + 1]) << 8) |
                                static_cast<std::uint32_t>(data[index + 2]);
    output.push_back(kAlphabet[(value >> 18) & 0x3f]);
    output.push_back(kAlphabet[(value >> 12) & 0x3f]);
    output.push_back(kAlphabet[(value >> 6) & 0x3f]);
    output.push_back(kAlphabet[value & 0x3f]);
    index += 3;
  }
  const std::size_t remaining = data.size() - index;
  if (remaining == 1) {
    const std::uint32_t value = static_cast<std::uint32_t>(data[index]) << 16;
    output.push_back(kAlphabet[(value >> 18) & 0x3f]);
    output.push_back(kAlphabet[(value >> 12) & 0x3f]);
    output.push_back('=');
    output.push_back('=');
  } else if (remaining == 2) {
    const std::uint32_t value = (static_cast<std::uint32_t>(data[index]) << 16) |
                                (static_cast<std::uint32_t>(data[index + 1]) << 8);
    output.push_back(kAlphabet[(value >> 18) & 0x3f]);
    output.push_back(kAlphabet[(value >> 12) & 0x3f]);
    output.push_back(kAlphabet[(value >> 6) & 0x3f]);
    output.push_back('=');
  }
  return output;
}

int hex_value(char c) {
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

std::string url_decode(std::string_view value) {
  std::string output;
  output.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      const int high = hex_value(value[i + 1]);
      const int low = hex_value(value[i + 2]);
      if (high >= 0 && low >= 0) {
        output.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    output.push_back(value[i]);
  }
  return output;
}

std::string authority_from(std::string_view value, std::size_t start) {
  const std::size_t end = value.find_first_of("/?#", start);
  return lower_ascii(std::string(value.substr(
      start, end == std::string_view::npos ? value.size() - start : end - start)));
}

std::string command_from_uri(std::string_view uri) {
  constexpr std::string_view prefix = "chupa://__ipc/";
  std::size_t start = uri.find(prefix);
  if (start == std::string_view::npos) {
    constexpr std::string_view relative_prefix = "__ipc/";
    start = uri.find(relative_prefix);
    if (start == std::string_view::npos) {
      return {};
    }
    start += relative_prefix.size();
  } else {
    start += prefix.size();
  }
  const std::size_t end = uri.find_first_of("?#", start);
  return url_decode(uri.substr(start, end == std::string_view::npos ? uri.size() - start
                                                                    : end - start));
}

nlohmann::json error_json(std::string_view message) {
  nlohmann::json value;
  value["error"] = std::string(message);
  return value;
}

std::vector<std::uint8_t> json_bytes(const nlohmann::json& value) {
  const std::string text = detail::dump_json(value);
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

CommandOptions default_policy() {
  CommandOptions policy;
  policy.allowed_origins = {"chupa://app", "chupa://localhost", "null"};
  return policy;
}

bool origin_allowed(const CommandOptions& options, std::string_view origin,
                    const CommandOptions& fallback) {
  if (options.allow_all_origins) {
    return true;
  }
  const CommandOptions& effective = options.allowed_origins.empty() ? fallback : options;
  if (effective.allow_all_origins) {
    return true;
  }
  const std::string normalized = IpcRouter::normalize_origin(origin);
  for (const std::string& allowed : effective.allowed_origins) {
    if (IpcRouter::normalize_origin(allowed) == normalized) {
      return true;
    }
  }
  return false;
}

}  // namespace

namespace detail {
struct ChannelState {
  std::uint64_t id = 0;
  std::atomic<bool> closed{false};
  std::function<void(std::uint64_t, const nlohmann::json&)> send_json;
  std::function<void(std::uint64_t)> close_fn;
};
}  // namespace detail

struct IpcRouter::Impl {
  SendToJs send;

  struct Listener {
    std::size_t id = 0;
    std::function<void(const nlohmann::json&)> callback;
  };

  struct Command {
    RawHandler raw;
    BinaryHandler binary;
    bool is_binary = false;
    CommandOptions options;
  };

  std::unordered_map<std::string, Command> commands;
  std::unordered_map<std::string, std::vector<Listener>> listeners;
  std::size_t next_listener_id = 1;

  CommandOptions policy = default_policy();

  std::mutex channels_mutex;
  std::unordered_map<std::uint64_t, std::shared_ptr<detail::ChannelState>> channels;

  void remove_listener(const std::string& name, std::size_t id) {
    auto it = listeners.find(name);
    if (it == listeners.end()) {
      return;
    }
    auto& bucket = it->second;
    bucket.erase(std::remove_if(bucket.begin(), bucket.end(),
                                [id](const Listener& listener) { return listener.id == id; }),
                 bucket.end());
    if (bucket.empty()) {
      listeners.erase(it);
    }
  }

  void send_channel_data(std::uint64_t id, const nlohmann::json& payload) {
    std::shared_ptr<detail::ChannelState> state;
    {
      std::lock_guard<std::mutex> lock(channels_mutex);
      const auto it = channels.find(id);
      if (it == channels.end()) {
        return;
      }
      state = it->second;
    }
    if (!state || state->closed.load(std::memory_order_acquire)) {
      return;
    }
    std::string script =
        "if (window.chupa && window.chupa.__onChannelData) { window.chupa.__onChannelData(";
    script += std::to_string(id);
    script += ", ";
    script += detail::dump_json(payload);
    script += "); }";
    if (send) {
      send(script);
    }
  }

  void close_channel_from_cpp(std::uint64_t id) {
    std::shared_ptr<detail::ChannelState> state;
    {
      std::lock_guard<std::mutex> lock(channels_mutex);
      const auto it = channels.find(id);
      if (it == channels.end()) {
        return;
      }
      state = it->second;
      state->closed.store(true, std::memory_order_release);
      channels.erase(it);
    }
    std::string script =
        "if (window.chupa && window.chupa.__onChannelClose) { window.chupa.__onChannelClose(";
    script += std::to_string(id);
    script += "); }";
    if (send) {
      send(script);
    }
  }
};

IpcRouter::IpcRouter() : impl_(std::make_shared<Impl>()) {}

IpcRouter::IpcRouter(SendToJs sender) : impl_(std::make_shared<Impl>()) {
  impl_->send = std::move(sender);
}

IpcRouter::~IpcRouter() = default;

void IpcRouter::set_sender(SendToJs sender) { impl_->send = std::move(sender); }

std::string_view IpcRouter::shim_script() noexcept { return kShim; }

std::string IpcRouter::normalize_origin(std::string_view origin) {
  std::string value = trim_copy(origin);
  if (value.empty() || value == "null" || value == "about:blank" ||
      value.rfind("about:", 0) == 0 || value.rfind("data:", 0) == 0 ||
      value.rfind("blob:", 0) == 0) {
    return "null";
  }

  const std::size_t scheme_end = value.find("://");
  if (scheme_end == std::string::npos) {
    const std::size_t colon = value.find(':');
    if (colon != std::string::npos) {
      return lower_ascii(value.substr(0, colon + 1));
    }
    return lower_ascii(value);
  }

  const std::string scheme = lower_ascii(value.substr(0, scheme_end));
  if (scheme == "file") {
    return "file://";
  }
  std::string authority = authority_from(value, scheme_end + 3);
  if (authority.empty()) {
    return scheme + "://";
  }
  if ((scheme == "http" || scheme == "ws") &&
      authority.size() > 3 && authority.compare(authority.size() - 3, 3, ":80") == 0) {
    authority.resize(authority.size() - 3);
  } else if ((scheme == "https" || scheme == "wss") &&
             authority.size() > 4 &&
             authority.compare(authority.size() - 4, 4, ":443") == 0) {
    authority.resize(authority.size() - 4);
  }
  return scheme + "://" + authority;
}

void IpcRouter::bind_raw(std::string name, RawHandler handler, CommandOptions options) {
  Impl::Command command;
  command.raw = std::move(handler);
  command.options = std::move(options);
  impl_->commands[std::move(name)] = std::move(command);
}

void IpcRouter::bind_binary(std::string name, BinaryHandler handler,
                            CommandOptions options) {
  Impl::Command command;
  command.binary = std::move(handler);
  command.is_binary = true;
  command.options = std::move(options);
  impl_->commands[std::move(name)] = std::move(command);
}

void IpcRouter::allow_origin(std::string origin) {
  const std::string normalized = normalize_origin(origin);
  auto& origins = impl_->policy.allowed_origins;
  if (std::find(origins.begin(), origins.end(), normalized) == origins.end()) {
    origins.push_back(normalized);
  }
}

void IpcRouter::set_default_policy(CommandOptions policy) {
  impl_->policy = std::move(policy);
}

Channel IpcRouter::get_channel(std::uint64_t id) {
  std::lock_guard<std::mutex> lock(impl_->channels_mutex);
  const auto it = impl_->channels.find(id);
  if (it != impl_->channels.end()) {
    return Channel(it->second);
  }
  auto state = make_channel_state(id);
  impl_->channels.emplace(id, state);
  return Channel(std::move(state));
}

std::shared_ptr<detail::ChannelState> IpcRouter::make_channel_state(std::uint64_t id) {
  auto state = std::make_shared<detail::ChannelState>();
  state->id = id;
  std::weak_ptr<Impl> weak = impl_;
  state->send_json = [weak](std::uint64_t channel_id, const nlohmann::json& payload) {
    if (auto locked = weak.lock()) {
      locked->send_channel_data(channel_id, payload);
    }
  };
  state->close_fn = [weak](std::uint64_t channel_id) {
    if (auto locked = weak.lock()) {
      locked->close_channel_from_cpp(channel_id);
    }
  };
  return state;
}

bool Channel::valid() const noexcept {
  return state_ && !state_->closed.load(std::memory_order_acquire);
}

std::uint64_t Channel::id() const noexcept { return state_ ? state_->id : 0; }

void Channel::send_json(const nlohmann::json& payload) {
  if (!state_ || state_->closed.load(std::memory_order_acquire) || !state_->send_json) {
    return;
  }
  state_->send_json(state_->id, payload);
}

void Channel::send_binary(Binary payload) {
  nlohmann::json marker;
  marker["__chupa_binary"] = base64_encode(payload.data);
  send_json(marker);
}

void Channel::close() {
  if (!state_ || state_->closed.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  if (state_->close_fn) {
    state_->close_fn(state_->id);
  }
}

ListenerHandle IpcRouter::listen_raw(
    std::string name, std::function<void(const nlohmann::json&)> callback) {
  const std::size_t id = impl_->next_listener_id++;
  impl_->listeners[name].push_back(Impl::Listener{id, std::move(callback)});

  std::weak_ptr<Impl> weak = impl_;
  return ListenerHandle([weak, name = std::move(name), id]() {
    if (auto locked = weak.lock()) {
      locked->remove_listener(name, id);
    }
  });
}

bool IpcRouter::handle_message(std::string_view message, std::string_view origin) {
  const nlohmann::json parsed = nlohmann::json::parse(std::string(message), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return false;
  }

  const auto type_it = parsed.find("__chupa_type");
  if (type_it == parsed.end() || !type_it->is_string()) {
    return false;
  }

  const std::string type = type_it->get<std::string>();
  if (type == "invoke") {
    handle_invoke(parsed, origin);
    return true;
  }
  if (type == "emit") {
    handle_emit(parsed);
    return true;
  }
  if (type == "channel_open") {
    handle_channel_open(parsed);
    return true;
  }
  if (type == "channel_close") {
    handle_channel_close(parsed);
    return true;
  }
  return false;
}

IpcRouter::CommandResult IpcRouter::execute_command(std::string_view command,
                                                    const nlohmann::json& args,
                                                    std::string_view origin, bool& found,
                                                    bool& denied) {
  found = false;
  denied = false;
  const auto it = impl_->commands.find(std::string(command));
  if (it == impl_->commands.end()) {
    return {};
  }
  found = true;
  if (!origin_allowed(it->second.options, origin, impl_->policy)) {
    denied = true;
    return {};
  }

  CommandResult result;
  if (it->second.is_binary) {
    result.binary = true;
    result.bytes = it->second.binary(args);
  } else {
    result.json = it->second.raw(args);
  }
  return result;
}

void IpcRouter::handle_invoke(const nlohmann::json& message, std::string_view origin) {
  if (!message.contains("id")) {
    return;
  }
  const nlohmann::json id = message["id"];

  std::string command;
  if (message.contains("cmd") && message["cmd"].is_string()) {
    command = message["cmd"].get<std::string>();
  }
  if (command.empty()) {
    respond_error(id, "invalid invoke message: missing cmd");
    return;
  }

  const nlohmann::json args =
      message.contains("args") ? message["args"] : nlohmann::json::array();
  bool found = false;
  bool denied = false;
  try {
    const CommandResult result = execute_command(command, args, origin, found, denied);
    if (!found) {
      respond_error(id, "unknown command: " + command);
      return;
    }
    if (denied) {
      respond_error(id, "permission denied");
      return;
    }
    respond_ok(id, result);
  } catch (const std::exception& error) {
    respond_error(id, error.what());
  } catch (...) {
    respond_error(id, "unknown error");
  }
}

IpcRouter::HttpResponse IpcRouter::handle_http(std::string_view method,
                                               std::string_view uri,
                                               std::string_view body,
                                               std::string_view origin) {
  HttpResponse response;
  const std::string upper_method = upper_ascii(std::string(method));
  if (upper_method == "OPTIONS") {
    response.status = 204;
    response.content_type = "text/plain";
    return response;
  }
  if (upper_method != "POST" && upper_method != "GET") {
    response.status = 405;
    response.body = json_bytes(error_json("method not allowed"));
    return response;
  }

  const std::string command = command_from_uri(uri);
  if (command.empty()) {
    response.status = 404;
    response.body = json_bytes(error_json("missing command"));
    return response;
  }

  nlohmann::json args = nlohmann::json::array();
  try {
    if (!body.empty()) {
      args = nlohmann::json::parse(std::string(body));
    }
  } catch (const std::exception& error) {
    response.status = 500;
    response.body = json_bytes(error_json(std::string("invalid JSON: ") + error.what()));
    return response;
  }

  bool found = false;
  bool denied = false;
  try {
    const CommandResult result = execute_command(command, args, origin, found, denied);
    if (!found) {
      response.status = 404;
      response.body = json_bytes(error_json("unknown command: " + command));
    } else if (denied) {
      response.status = 403;
      response.body = json_bytes(error_json("permission denied"));
    } else if (result.binary) {
      response.status = 200;
      response.content_type = "application/octet-stream";
      response.body = result.bytes.data;
    } else {
      response.status = 200;
      response.body = json_bytes(result.json);
    }
  } catch (const std::exception& error) {
    response.status = 500;
    response.body = json_bytes(error_json(error.what()));
  } catch (...) {
    response.status = 500;
    response.body = json_bytes(error_json("unknown error"));
  }
  return response;
}

namespace {
bool parse_channel_id(const nlohmann::json& message, std::uint64_t& id) {
  if (!message.contains("id")) {
    return false;
  }
  const nlohmann::json& value = message["id"];
  try {
    if (value.is_number_unsigned()) {
      id = value.get<std::uint64_t>();
      return true;
    }
    if (value.is_number_integer()) {
      const auto signed_id = value.get<std::int64_t>();
      if (signed_id < 0) {
        return false;
      }
      id = static_cast<std::uint64_t>(signed_id);
      return true;
    }
    if (value.is_string()) {
      id = std::stoull(value.get<std::string>());
      return true;
    }
  } catch (const std::exception&) {
  }
  return false;
}
}  // namespace

void IpcRouter::handle_channel_open(const nlohmann::json& message) {
  std::uint64_t id = 0;
  if (!parse_channel_id(message, id)) {
    return;
  }
  std::lock_guard<std::mutex> lock(impl_->channels_mutex);
  if (impl_->channels.find(id) == impl_->channels.end()) {
    impl_->channels.emplace(id, make_channel_state(id));
  }
}

void IpcRouter::handle_channel_close(const nlohmann::json& message) {
  std::uint64_t id = 0;
  if (!parse_channel_id(message, id)) {
    return;
  }
  std::lock_guard<std::mutex> lock(impl_->channels_mutex);
  const auto it = impl_->channels.find(id);
  if (it == impl_->channels.end()) {
    return;
  }
  it->second->closed.store(true, std::memory_order_release);
  impl_->channels.erase(it);
}

void IpcRouter::handle_emit(const nlohmann::json& message) {
  if (!message.contains("event") || !message["event"].is_string()) {
    return;
  }
  const std::string event = message["event"].get<std::string>();
  const nlohmann::json payload =
      message.contains("payload") ? message["payload"] : nlohmann::json();

  const auto it = impl_->listeners.find(event);
  if (it == impl_->listeners.end()) {
    return;
  }

  std::vector<std::function<void(const nlohmann::json&)>> callbacks;
  callbacks.reserve(it->second.size());
  for (const auto& listener : it->second) {
    callbacks.push_back(listener.callback);
  }

  for (auto& callback : callbacks) {
    try {
      callback(payload);
    } catch (const std::exception& error) {
      std::fprintf(stderr, "chupa: event listener for '%s' failed: %s\n", event.c_str(),
                   error.what());
    } catch (...) {
      std::fprintf(stderr, "chupa: event listener for '%s' failed\n", event.c_str());
    }
  }
}

void IpcRouter::respond_ok(const nlohmann::json& id, const CommandResult& result) {
  nlohmann::json payload = result.json;
  if (result.binary) {
    payload = nlohmann::json();
    payload["__chupa_binary"] = base64_encode(result.bytes.data);
  }
  std::string script =
      "if (window.chupa && window.chupa.__onInvokeResult) { window.chupa.__onInvokeResult(";
  script += detail::dump_json(id);
  script += ", true, ";
  script += detail::dump_json(payload);
  script += "); }";
  send_script(script);
}

void IpcRouter::respond_error(const nlohmann::json& id, std::string_view message) {
  const nlohmann::json error_value = std::string(message);
  std::string script =
      "if (window.chupa && window.chupa.__onInvokeResult) { window.chupa.__onInvokeResult(";
  script += detail::dump_json(id);
  script += ", false, ";
  script += detail::dump_json(error_value);
  script += "); }";
  send_script(script);
}

void IpcRouter::send_script(std::string_view script) {
  if (impl_->send) {
    impl_->send(script);
  }
}

}  // namespace chupa
