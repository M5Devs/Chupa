#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace chupa {

// Raw binary payload returned by a command. Binary results bypass JSON and
// Base64 entirely on the chupa://__ipc/ fetch path.
struct Binary {
  std::vector<std::uint8_t> data;
};

// Per-command origin policy. An empty allowed_origins list uses the router's
// default policy (trusted local app origins). A non-empty list replaces that
// default for the command; allow_all_origins bypasses origin checks entirely.
struct CommandOptions {
  std::vector<std::string> allowed_origins;
  bool allow_all_origins = false;
};

using IpcPolicy = CommandOptions;

class IpcRouter;
namespace detail {
struct ChannelState;
}

// Move-only handle returned by IpcRouter::listen(). The listener stays active
// until unlisten() is called; the handle itself is not RAII-owning so that a
// discarded temporary does not silently remove the listener.
class ListenerHandle {
 public:
  ListenerHandle() = default;
  explicit ListenerHandle(std::function<void()> unlisten) : unlisten_(std::move(unlisten)) {}
  ~ListenerHandle() = default;

  ListenerHandle(ListenerHandle&&) noexcept = default;
  ListenerHandle& operator=(ListenerHandle&&) noexcept = default;
  ListenerHandle(const ListenerHandle&) = delete;
  ListenerHandle& operator=(const ListenerHandle&) = delete;

  void unlisten() {
    if (unlisten_) {
      auto fn = std::move(unlisten_);
      unlisten_ = nullptr;
      fn();
    }
  }

  bool active() const noexcept { return static_cast<bool>(unlisten_); }

 private:
  std::function<void()> unlisten_;
};

namespace detail {

template <typename T>
using wire_type_t = std::conditional_t<std::is_same_v<std::decay_t<T>, std::string_view>,
                                       std::string, std::decay_t<T>>;

template <typename T>
struct function_traits : function_traits<decltype(&T::operator())> {};

template <typename R, typename... Args>
struct function_traits<R(Args...)> {
  using return_type = R;
  using args_tuple = std::tuple<wire_type_t<Args>...>;
  static constexpr std::size_t arity = sizeof...(Args);
};

template <typename R, typename... Args>
struct function_traits<R(Args...) noexcept> : function_traits<R(Args...)> {};

template <typename R, typename... Args>
struct function_traits<R (*)(Args...)> : function_traits<R(Args...)> {};

template <typename R, typename... Args>
struct function_traits<R (*)(Args...) noexcept> : function_traits<R(Args...)> {};

template <typename R, typename... Args>
struct function_traits<R (&)(Args...)> : function_traits<R(Args...)> {};

template <typename R, typename... Args>
struct function_traits<std::function<R(Args...)>> : function_traits<R(Args...)> {};

template <typename C, typename R, typename... Args>
struct function_traits<R (C::*)(Args...)> : function_traits<R(Args...)> {};

template <typename C, typename R, typename... Args>
struct function_traits<R (C::*)(Args...) const> : function_traits<R(Args...)> {};

template <typename C, typename R, typename... Args>
struct function_traits<R (C::*)(Args...) noexcept> : function_traits<R(Args...)> {};

template <typename C, typename R, typename... Args>
struct function_traits<R (C::*)(Args...) const noexcept> : function_traits<R(Args...)> {};

// JSON is embedded directly into JavaScript source, so keep it ASCII-only:
// this escapes quotes, newlines, backslashes, U+2028/U+2029 and non-ASCII
// characters without relying on the WebView's source encoding.
inline std::string dump_json(const nlohmann::json& value) {
  return value.dump(-1, ' ', true, nlohmann::json::error_handler_t::replace);
}

template <typename T>
nlohmann::json to_json(T&& value) {
  using U = std::decay_t<T>;
  if constexpr (std::is_same_v<U, std::string_view>) {
    return nlohmann::json(std::string(value));
  } else if constexpr (std::is_same_v<U, const char*> || std::is_same_v<U, char*>) {
    return nlohmann::json(std::string(value));
  } else {
    return nlohmann::json(std::forward<T>(value));
  }
}

template <typename T>
T decode_arg(const nlohmann::json& value, const std::string& context, std::size_t index,
             IpcRouter* = nullptr) {
  try {
    return value.get<T>();
  } catch (const std::exception& error) {
    throw std::runtime_error(context + " argument " + std::to_string(index + 1) + ": " +
                             error.what());
  }
}

// The returned pointer is valid for the duration of the handler invocation,
// while the args JSON value is still alive.
template <>
inline const char* decode_arg<const char*>(const nlohmann::json& value,
                                           const std::string& context, std::size_t index,
                                           IpcRouter*) {
  if (!value.is_string()) {
    throw std::runtime_error(context + " argument " + std::to_string(index + 1) +
                             ": expected string");
  }
  return value.get_ref<const std::string&>().c_str();
}

template <>
inline char* decode_arg<char*>(const nlohmann::json& value, const std::string& context,
                               std::size_t index, IpcRouter* router) {
  return const_cast<char*>(decode_arg<const char*>(value, context, index, router));
}

template <typename Tuple, std::size_t... I>
Tuple decode_args_impl(const nlohmann::json& args, const std::string& context,
                       IpcRouter* router, std::index_sequence<I...>) {
  constexpr std::size_t count = sizeof...(I);

  if constexpr (count == 0) {
    if (!args.is_null() && !(args.is_array() && args.empty())) {
      throw std::runtime_error(context + " expects no arguments");
    }
    return Tuple{};
  } else if constexpr (count == 1) {
    using Arg0 = std::tuple_element_t<0, Tuple>;
    if (args.is_array() && args.size() == 1) {
      return Tuple{decode_arg<Arg0>(args[0], context, 0, router)};
    }
    try {
      return Tuple{decode_arg<Arg0>(args, context, 0, router)};
    } catch (const std::exception&) {
      if (args.is_array()) {
        throw std::runtime_error(context + " expects 1 argument, got " +
                                 std::to_string(args.size()));
      }
      throw;
    }
  } else {
    if (!args.is_array()) {
      throw std::runtime_error(context + " expects " + std::to_string(count) +
                               " arguments (JSON array)");
    }
    if (args.size() != count) {
      throw std::runtime_error(context + " expects " + std::to_string(count) +
                               " arguments, got " + std::to_string(args.size()));
    }
    return Tuple{decode_arg<std::tuple_element_t<I, Tuple>>(args[I], context, I, router)...};
  }
}

template <typename Tuple>
Tuple decode_args(const nlohmann::json& args, const std::string& context,
                  IpcRouter* router = nullptr) {
  return decode_args_impl<Tuple>(args, context, router,
                                 std::make_index_sequence<std::tuple_size_v<Tuple>>{});
}

template <typename Callable, typename Tuple, std::size_t... I>
decltype(auto) invoke_with_tuple(Callable& callable, Tuple& args, std::index_sequence<I...>) {
  return std::invoke(callable, std::get<I>(args)...);
}

}  // namespace detail

// Copyable/movable streaming handle. send() and close() are safe to call from
// any thread; the router marshals writes onto the WebView UI thread.
class Channel {
 public:
  Channel() = default;
  Channel(const Channel&) = default;
  Channel(Channel&&) noexcept = default;
  Channel& operator=(const Channel&) = default;
  Channel& operator=(Channel&&) noexcept = default;

  bool valid() const noexcept;
  std::uint64_t id() const noexcept;

  template <typename Payload>
  void send(Payload&& payload) {
    send_json(detail::to_json(std::forward<Payload>(payload)));
  }

  void send(Binary payload) { send_binary(std::move(payload)); }
  void close();

 private:
  explicit Channel(std::shared_ptr<detail::ChannelState> state) : state_(std::move(state)) {}

  void send_json(const nlohmann::json& payload);
  void send_binary(Binary payload);

  std::shared_ptr<detail::ChannelState> state_;
  friend class IpcRouter;
};

// Platform-agnostic IPC and event router. The platform backend only needs to
// feed raw postMessage payloads into handle_message() and provide a sender
// that evaluates JavaScript in the WebView.
class IpcRouter {
 public:
  using SendToJs = std::function<void(std::string_view)>;

  IpcRouter();
  explicit IpcRouter(SendToJs sender);
  ~IpcRouter();

  IpcRouter(const IpcRouter&) = delete;
  IpcRouter& operator=(const IpcRouter&) = delete;
  IpcRouter(IpcRouter&&) = delete;
  IpcRouter& operator=(IpcRouter&&) = delete;

  void set_sender(SendToJs sender);

  // JavaScript injected at document start: postMessage/fetch invoke,
  // Promise-based results, channels, and bidirectional events.
  static std::string_view shim_script() noexcept;

  // Canonical origin used for ACL checks. Strips paths, queries and fragments.
  static std::string normalize_origin(std::string_view origin);

  template <typename Callable>
  void bind(std::string name, Callable&& callable, CommandOptions options = {}) {
    using Traits = detail::function_traits<std::decay_t<Callable>>;
    using Return = typename Traits::return_type;
    using ArgsTuple = typename Traits::args_tuple;
    static constexpr std::size_t kArity = Traits::arity;

    auto stored = std::make_shared<std::decay_t<Callable>>(std::forward<Callable>(callable));
    const std::string command = name;
    if constexpr (std::is_same_v<std::decay_t<Return>, Binary>) {
      bind_binary(
          std::move(name),
          [this, stored, command](const nlohmann::json& args) -> Binary {
            ArgsTuple decoded =
                detail::decode_args<ArgsTuple>(args, "command '" + command + "'", this);
            return detail::invoke_with_tuple(*stored, decoded,
                                             std::make_index_sequence<kArity>{});
          },
          std::move(options));
    } else {
      bind_raw(
          std::move(name),
          [this, stored, command](const nlohmann::json& args) -> nlohmann::json {
            ArgsTuple decoded =
                detail::decode_args<ArgsTuple>(args, "command '" + command + "'", this);
            if constexpr (std::is_void_v<Return>) {
              detail::invoke_with_tuple(*stored, decoded, std::make_index_sequence<kArity>{});
              return nlohmann::json();
            } else {
              decltype(auto) result = detail::invoke_with_tuple(
                  *stored, decoded, std::make_index_sequence<kArity>{});
              return detail::to_json(std::forward<decltype(result)>(result));
            }
          },
          std::move(options));
    }
  }

  using RawHandler = std::function<nlohmann::json(const nlohmann::json&)>;
  using BinaryHandler = std::function<Binary(const nlohmann::json&)>;

  void bind_raw(std::string name, RawHandler handler, CommandOptions options = {});
  void bind_binary(std::string name, BinaryHandler handler, CommandOptions options = {});

  // Adds an origin to the default trusted set (for example a chupa dev server).
  void allow_origin(std::string origin);
  void set_default_policy(CommandOptions policy);

  Channel get_channel(std::uint64_t id);

  template <typename Payload = std::nullptr_t>
  void emit(std::string_view event_name, Payload&& payload = nullptr) {
    const nlohmann::json event_json = std::string(event_name);
    const nlohmann::json payload_json = detail::to_json(std::forward<Payload>(payload));
    std::string script =
        "if (window.chupa && window.chupa.__dispatchEvent) { window.chupa.__dispatchEvent(";
    script += detail::dump_json(event_json);
    script += ", ";
    script += detail::dump_json(payload_json);
    script += "); }";
    send_script(script);
  }

  template <typename Callback>
  ListenerHandle listen(std::string name, Callback&& callback) {
    using Traits = detail::function_traits<std::decay_t<Callback>>;
    using Return = typename Traits::return_type;
    static constexpr std::size_t kArity = Traits::arity;
    static_assert(std::is_void_v<Return>, "chupa::listen callbacks must return void");
    static_assert(kArity <= 1, "chupa::listen callbacks take zero or one argument");

    auto stored = std::make_shared<std::decay_t<Callback>>(std::forward<Callback>(callback));
    const std::string event = name;
    return listen_raw(std::move(name), [stored, event](const nlohmann::json& payload) {
      if constexpr (kArity == 0) {
        std::invoke(*stored);
      } else {
        using Arg0 = std::tuple_element_t<0, typename Traits::args_tuple>;
        Arg0 value = detail::decode_arg<Arg0>(payload, "event '" + event + "'", 0);
        std::invoke(*stored, value);
      }
    });
  }

  // Returns true when the message was a Chupa IPC envelope. Raw M1 messages
  // such as "ping" are left untouched. origin is the active page URL; the
  // router normalizes it before ACL checks.
  bool handle_message(std::string_view message,
                      std::string_view origin = "chupa://app");

  struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json";
    std::vector<std::uint8_t> body;
  };

  // Handles a chupa://__ipc/<cmd> request. Used by desktop scheme handlers.
  HttpResponse handle_http(std::string_view method, std::string_view uri,
                           std::string_view body, std::string_view origin);

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  struct CommandResult {
    bool binary = false;
    nlohmann::json json;
    Binary bytes;
  };

  ListenerHandle listen_raw(std::string name,
                            std::function<void(const nlohmann::json&)> callback);
  void send_script(std::string_view script);
  void handle_invoke(const nlohmann::json& message, std::string_view origin);
  void handle_emit(const nlohmann::json& message);
  void handle_channel_open(const nlohmann::json& message);
  void handle_channel_close(const nlohmann::json& message);
  std::shared_ptr<detail::ChannelState> make_channel_state(std::uint64_t id);
  CommandResult execute_command(std::string_view command, const nlohmann::json& args,
                                std::string_view origin, bool& found, bool& denied);
  void respond_ok(const nlohmann::json& id, const CommandResult& result);
  void respond_error(const nlohmann::json& id, std::string_view message);
};

namespace detail {
template <>
inline Channel decode_arg<Channel>(const nlohmann::json& value, const std::string& context,
                                   std::size_t index, IpcRouter* router) {
  if (router == nullptr) {
    throw std::runtime_error(context + " argument " + std::to_string(index + 1) +
                             ": channel is unavailable");
  }
  std::uint64_t id = 0;
  try {
    if (value.is_number_unsigned()) {
      id = value.get<std::uint64_t>();
    } else if (value.is_number_integer()) {
      const auto signed_id = value.get<std::int64_t>();
      if (signed_id < 0) {
        throw std::runtime_error("negative channel id");
      }
      id = static_cast<std::uint64_t>(signed_id);
    } else if (value.is_string()) {
      id = std::stoull(value.get<std::string>());
    } else {
      throw std::runtime_error("expected a channel id");
    }
  } catch (const std::exception& error) {
    throw std::runtime_error(context + " argument " + std::to_string(index + 1) +
                             ": invalid channel id: " + error.what());
  }
  return router->get_channel(id);
}
}  // namespace detail

}  // namespace chupa
