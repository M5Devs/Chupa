#include <chupa/ipc.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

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

  if (typeof chupa.invoke === "function" && typeof chupa.listen === "function" &&
      typeof chupa.emit === "function" && typeof chupa.__dispatchEvent === "function") {
    return;
  }

  var nextId = 1;
  var pending = new Map();
  var listeners = new Map();

  chupa.invoke = function (cmd, args) {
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
  };

  chupa.__onInvokeResult = function (id, ok, payload) {
    var entry = pending.get(id);
    if (!entry) {
      return;
    }
    pending.delete(id);
    if (ok) {
      entry.resolve(payload);
    } else {
      entry.reject(new Error(String(payload)));
    }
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

}  // namespace

struct IpcRouter::Impl {
  SendToJs send;

  struct Listener {
    std::size_t id = 0;
    std::function<void(const nlohmann::json&)> callback;
  };

  std::unordered_map<std::string, std::function<nlohmann::json(const nlohmann::json&)>> commands;
  std::unordered_map<std::string, std::vector<Listener>> listeners;
  std::size_t next_listener_id = 1;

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
};

IpcRouter::IpcRouter() : impl_(std::make_shared<Impl>()) {}

IpcRouter::IpcRouter(SendToJs sender) : impl_(std::make_shared<Impl>()) {
  impl_->send = std::move(sender);
}

IpcRouter::~IpcRouter() = default;

void IpcRouter::set_sender(SendToJs sender) { impl_->send = std::move(sender); }

std::string_view IpcRouter::shim_script() noexcept { return kShim; }

void IpcRouter::bind_raw(std::string name,
                         std::function<nlohmann::json(const nlohmann::json&)> handler) {
  impl_->commands[std::move(name)] = std::move(handler);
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

bool IpcRouter::handle_message(std::string_view message) {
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
    handle_invoke(parsed);
    return true;
  }
  if (type == "emit") {
    handle_emit(parsed);
    return true;
  }
  return false;
}

void IpcRouter::handle_invoke(const nlohmann::json& message) {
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
  const auto it = impl_->commands.find(command);
  if (it == impl_->commands.end()) {
    respond_error(id, "unknown command: " + command);
    return;
  }

  // Copy the handler: it may register or replace commands, which can rehash
  // the map and invalidate the reference held by the iterator.
  const std::function<nlohmann::json(const nlohmann::json&)> handler = it->second;

  try {
    const nlohmann::json result = handler(args);
    respond_ok(id, result);
  } catch (const std::exception& error) {
    respond_error(id, error.what());
  } catch (...) {
    respond_error(id, "unknown error");
  }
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

  // Snapshot the callbacks: a listener may unlisten() itself or others while
  // it is being dispatched.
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

void IpcRouter::respond_ok(const nlohmann::json& id, const nlohmann::json& payload) {
  std::string script =
      "if (window.chupa && window.chupa.__onInvokeResult) { window.chupa.__onInvokeResult(";
  script += detail::dump_json(id);
  script += ", true, ";
  script += detail::dump_json(payload);
  script += "); }";
  send_script(script);
}

void IpcRouter::respond_error(const nlohmann::json& id, std::string_view message) {
  const nlohmann::json error_json = std::string(message);
  std::string script =
      "if (window.chupa && window.chupa.__onInvokeResult) { window.chupa.__onInvokeResult(";
  script += detail::dump_json(id);
  script += ", false, ";
  script += detail::dump_json(error_json);
  script += "); }";
  send_script(script);
}

void IpcRouter::send_script(std::string_view script) {
  if (impl_->send) {
    impl_->send(script);
  }
}

}  // namespace chupa
