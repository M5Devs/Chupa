#pragma once

#include <cstddef>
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

class IpcRouter;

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
T decode_arg(const nlohmann::json& value, const std::string& context, std::size_t index) {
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
                                           const std::string& context, std::size_t index) {
  if (!value.is_string()) {
    throw std::runtime_error(context + " argument " + std::to_string(index + 1) +
                             ": expected string");
  }
  return value.get_ref<const std::string&>().c_str();
}

template <>
inline char* decode_arg<char*>(const nlohmann::json& value, const std::string& context,
                               std::size_t index) {
  return const_cast<char*>(decode_arg<const char*>(value, context, index));
}

template <typename Tuple, std::size_t... I>
Tuple decode_args_impl(const nlohmann::json& args, const std::string& context,
                       std::index_sequence<I...>) {
  constexpr std::size_t count = sizeof...(I);

  if constexpr (count == 0) {
    if (!args.is_null() && !(args.is_array() && args.empty())) {
      throw std::runtime_error(context + " expects no arguments");
    }
    return Tuple{};
  } else if constexpr (count == 1) {
    using Arg0 = std::tuple_element_t<0, Tuple>;
    if (args.is_array() && args.size() == 1) {
      return Tuple{decode_arg<Arg0>(args[0], context, 0)};
    }
    try {
      return Tuple{decode_arg<Arg0>(args, context, 0)};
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
    return Tuple{decode_arg<std::tuple_element_t<I, Tuple>>(args[I], context, I)...};
  }
}

template <typename Tuple>
Tuple decode_args(const nlohmann::json& args, const std::string& context) {
  return decode_args_impl<Tuple>(args, context,
                                 std::make_index_sequence<std::tuple_size_v<Tuple>>{});
}

template <typename Callable, typename Tuple, std::size_t... I>
decltype(auto) invoke_with_tuple(Callable& callable, Tuple& args, std::index_sequence<I...>) {
  return std::invoke(callable, std::get<I>(args)...);
}

}  // namespace detail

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

  // JavaScript injected at document start: postMessage, Promise-based invoke,
  // pending-request tracking, and bidirectional events.
  static std::string_view shim_script() noexcept;

  template <typename Callable>
  void bind(std::string name, Callable&& callable) {
    using Traits = detail::function_traits<std::decay_t<Callable>>;
    using Return = typename Traits::return_type;
    using ArgsTuple = typename Traits::args_tuple;
    static constexpr std::size_t kArity = Traits::arity;

    auto stored = std::make_shared<std::decay_t<Callable>>(std::forward<Callable>(callable));
    const std::string command = name;
    bind_raw(std::move(name), [stored, command](const nlohmann::json& args) -> nlohmann::json {
      ArgsTuple decoded = detail::decode_args<ArgsTuple>(args, "command '" + command + "'");
      if constexpr (std::is_void_v<Return>) {
        detail::invoke_with_tuple(*stored, decoded, std::make_index_sequence<kArity>{});
        return nlohmann::json();
      } else {
        decltype(auto) result =
            detail::invoke_with_tuple(*stored, decoded, std::make_index_sequence<kArity>{});
        return detail::to_json(std::forward<decltype(result)>(result));
      }
    });
  }

  void bind_raw(std::string name,
                std::function<nlohmann::json(const nlohmann::json&)> handler);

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
  // such as "ping" are left untouched.
  bool handle_message(std::string_view message);

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  ListenerHandle listen_raw(std::string name,
                            std::function<void(const nlohmann::json&)> callback);
  void send_script(std::string_view script);
  void handle_invoke(const nlohmann::json& message);
  void handle_emit(const nlohmann::json& message);
  void respond_ok(const nlohmann::json& id, const nlohmann::json& payload);
  void respond_error(const nlohmann::json& id, std::string_view message);
};

}  // namespace chupa
