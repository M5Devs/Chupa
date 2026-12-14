#include <chupa/app.hpp>
#include <chupa/assets.hpp>

#include <windows.h>

#include <objbase.h>
#include <shlwapi.h>
#include <wrl.h>

#include <WebView2.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kWindowClassName[] = L"ChupaWindowClass";
constexpr UINT kExecuteScriptMessage = WM_APP + 1;

std::wstring utf8_to_wide(std::string_view value) {
  if (value.empty()) {
    return {};
  }
  const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
  if (length <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), length);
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

IStream* create_memory_stream(const std::uint8_t* data, std::size_t size) {
  if (data == nullptr || size == 0) {
    return SHCreateMemStream(nullptr, 0);
  }

  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
  if (memory == nullptr) {
    return nullptr;
  }
  void* target = GlobalLock(memory);
  if (target == nullptr) {
    GlobalFree(memory);
    return nullptr;
  }
  std::memcpy(target, data, size);
  GlobalUnlock(memory);

  IStream* stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream))) {
    GlobalFree(memory);
    return nullptr;
  }
  return stream;
}

IStream* create_memory_stream(const Asset* asset) {
  if (asset == nullptr) {
    return SHCreateMemStream(nullptr, 0);
  }
  return create_memory_stream(asset->data.data(), asset->data.size());
}

IStream* create_memory_stream(const std::vector<std::uint8_t>& data) {
  return create_memory_stream(data.data(), data.size());
}

std::vector<std::uint8_t> read_stream(IStream* stream) {
  std::vector<std::uint8_t> result;
  if (stream == nullptr) {
    return result;
  }
  ULARGE_INTEGER start{};
  start.QuadPart = 0;
  stream->Seek(start, STREAM_SEEK_SET, nullptr);
  std::uint8_t buffer[4096];
  while (true) {
    ULONG read = 0;
    const HRESULT hr = stream->Read(buffer, static_cast<ULONG>(sizeof(buffer)), &read);
    if (FAILED(hr) || read == 0) {
      break;
    }
    result.insert(result.end(), buffer, buffer + read);
  }
  return result;
}

const wchar_t* status_reason(int status) {
  switch (status) {
    case 200:
      return L"OK";
    case 204:
      return L"No Content";
    case 403:
      return L"Forbidden";
    case 404:
      return L"Not Found";
    case 405:
      return L"Method Not Allowed";
    default:
      return L"Internal Server Error";
  }
}

}  // namespace

struct WindowsState : std::enable_shared_from_this<WindowsState> {
  HWND hwnd = nullptr;
  DWORD thread_id = 0;
  AppConfig config;
  std::shared_ptr<AssetBundle> assets = std::make_shared<AssetBundle>();
  IpcRouter ipc;
  std::function<void(std::string_view)> message_callback;

  ComPtr<ICoreWebView2Environment> environment;
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> webview;
  ComPtr<ICoreWebView2ExecuteScriptCompletedHandler> execute_handler;

  EventRegistrationToken web_message_token{};
  EventRegistrationToken web_resource_token{};
  EventRegistrationToken navigation_completed_token{};
  bool web_message_registered = false;
  bool web_resource_registered = false;
  bool navigation_registered = false;

  std::atomic<bool> quit_requested{false};
  std::atomic<bool> running{false};
  bool closing = false;
  bool resizable = true;
  bool decorations = true;
  bool devtools = false;
  bool devtools_requested = false;
  int min_width = 0;
  int min_height = 0;

  std::string pending_html;
  std::string pending_url;
  std::vector<std::string> pending_scripts;
  bool flush_scripts_after_navigation = false;

  WindowsState() {
    ipc.set_sender([this](std::string_view script) { post_script(script); });
    execute_handler =
        Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; });
  }

  ~WindowsState() { shutdown(); }

  void shutdown() {
    closing = true;
    if (webview) {
      if (web_message_registered) {
        webview->remove_WebMessageReceived(web_message_token);
        web_message_registered = false;
      }
      if (web_resource_registered) {
        webview->remove_WebResourceRequested(web_resource_token);
        web_resource_registered = false;
      }
      if (navigation_registered) {
        webview->remove_NavigationCompleted(navigation_completed_token);
        navigation_registered = false;
      }
    }
    if (controller) {
      controller->Close();
      controller.Reset();
    }
    webview.Reset();
    environment.Reset();
    execute_handler.Reset();
  }

  void request_quit() {
    quit_requested.store(true, std::memory_order_release);
    if (hwnd != nullptr) {
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    } else if (thread_id != 0) {
      PostThreadMessageW(thread_id, WM_QUIT, 0, 0);
    }
  }

  void post_script(std::string_view script) {
    if (hwnd == nullptr) {
      return;
    }
    auto* copy = new std::string(script);
    if (PostMessageW(hwnd, kExecuteScriptMessage, 0,
                     reinterpret_cast<LPARAM>(copy)) == FALSE) {
      delete copy;
    }
  }

  void set_html(std::string_view html) {
    pending_html.assign(html);
    pending_url.clear();
    if (!webview) {
      return;
    }
    const std::wstring wide = utf8_to_wide(pending_html);
    pending_html.clear();
    flush_scripts_after_navigation = true;
    webview->NavigateToString(wide.c_str());
  }

  void navigate(std::string_view url) {
    pending_url.assign(url);
    pending_html.clear();
    if (!webview) {
      return;
    }
    const std::wstring wide = utf8_to_wide(pending_url);
    pending_url.clear();
    flush_scripts_after_navigation = true;
    webview->Navigate(wide.c_str());
  }

  void eval_js(std::string_view script) {
    if (!webview) {
      pending_scripts.emplace_back(script);
      return;
    }
    if (!execute_handler) {
      return;
    }
    const std::wstring wide = utf8_to_wide(script);
    webview->ExecuteScript(wide.c_str(), execute_handler.Get());
  }

  void flush_pending_scripts() {
    auto scripts = std::move(pending_scripts);
    pending_scripts.clear();
    for (const auto& script : scripts) {
      eval_js(script);
    }
  }

  void on_navigation_completed() {
    if (!flush_scripts_after_navigation) {
      return;
    }
    flush_scripts_after_navigation = false;
    flush_pending_scripts();
  }

  HRESULT on_environment_created(HRESULT result, ICoreWebView2Environment* env) {
    if (FAILED(result) || env == nullptr || closing || hwnd == nullptr) {
      return S_OK;
    }
    environment = env;

    auto weak = weak_from_this();
    auto handler =
        Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak](HRESULT controller_result,
                   ICoreWebView2Controller* ctrl) -> HRESULT {
              if (auto state = weak.lock()) {
                return state->on_controller_created(controller_result, ctrl);
              }
              return S_OK;
            });
    if (!handler) {
      return E_OUTOFMEMORY;
    }
    return environment->CreateCoreWebView2Controller(hwnd, handler.Get());
  }

  HRESULT on_controller_created(HRESULT result, ICoreWebView2Controller* ctrl) {
    if (FAILED(result) || ctrl == nullptr || closing) {
      return S_OK;
    }
    controller = ctrl;
    controller->put_IsVisible(TRUE);

    RECT bounds{};
    if (hwnd != nullptr) {
      GetClientRect(hwnd, &bounds);
      controller->put_Bounds(bounds);
    }

    if (FAILED(controller->get_CoreWebView2(&webview)) || !webview) {
      return S_OK;
    }
    configure_webview();
    return S_OK;
  }

  void configure_webview() {
    if (!webview) {
      return;
    }

    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(webview->get_Settings(&settings)) && settings) {
      settings->put_AreDevToolsEnabled((devtools || devtools_requested) ? TRUE : FALSE);
      settings->put_AreDefaultContextMenusEnabled(TRUE);
      settings->put_IsStatusBarEnabled(FALSE);
      settings->put_IsWebMessageEnabled(TRUE);
    }

    webview->AddWebResourceRequestedFilter(L"chupa://*",
                                           COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);

    auto weak = weak_from_this();

    auto resource_handler =
        Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [weak](ICoreWebView2*,
                   ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
              if (auto state = weak.lock()) {
                return state->on_web_resource_requested(args);
              }
              return S_OK;
            });
    if (resource_handler) {
      webview->add_WebResourceRequested(resource_handler.Get(), &web_resource_token);
      web_resource_registered = true;
    }

    auto message_handler =
        Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [weak](ICoreWebView2*,
                   ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
              if (auto state = weak.lock()) {
                return state->on_web_message(args);
              }
              return S_OK;
            });
    if (message_handler) {
      webview->add_WebMessageReceived(message_handler.Get(), &web_message_token);
      web_message_registered = true;
    }

    auto navigation_handler =
        Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [weak](ICoreWebView2*,
                   ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
              if (auto state = weak.lock()) {
                state->on_navigation_completed();
              }
              return S_OK;
            });
    if (navigation_handler) {
      webview->add_NavigationCompleted(navigation_handler.Get(),
                                       &navigation_completed_token);
      navigation_registered = true;
    }

    const std::wstring shim = utf8_to_wide(IpcRouter::shim_script());
    auto shim_handler = Microsoft::WRL::Callback<
        ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
        [](HRESULT, LPCWSTR) -> HRESULT { return S_OK; });
    if (shim_handler) {
      webview->AddScriptToExecuteOnDocumentCreated(shim.c_str(), shim_handler.Get());
    }

    if (!pending_html.empty()) {
      const std::wstring html = utf8_to_wide(pending_html);
      pending_html.clear();
      flush_scripts_after_navigation = true;
      webview->NavigateToString(html.c_str());
    } else if (!pending_url.empty()) {
      const std::wstring url = utf8_to_wide(pending_url);
      pending_url.clear();
      flush_scripts_after_navigation = true;
      webview->Navigate(url.c_str());
    } else {
      flush_pending_scripts();
    }

    if (devtools_requested) {
      webview->OpenDevToolsWindow();
    }
  }

  HRESULT on_web_resource_requested(ICoreWebView2WebResourceRequestedEventArgs* args) {
    if (args == nullptr || !environment) {
      return S_OK;
    }

    ComPtr<ICoreWebView2WebResourceRequest> request;
    if (FAILED(args->get_Request(&request)) || !request) {
      return S_OK;
    }

    LPWSTR uri_raw = nullptr;
    if (FAILED(request->get_Uri(&uri_raw)) || uri_raw == nullptr) {
      return S_OK;
    }
    const std::string uri = wide_to_utf8(uri_raw);
    CoTaskMemFree(uri_raw);

    if (uri.rfind("chupa://__ipc/", 0) == 0) {
      LPWSTR method_raw = nullptr;
      std::string method = "POST";
      if (SUCCEEDED(request->get_Method(&method_raw)) && method_raw != nullptr) {
        method = wide_to_utf8(method_raw);
        CoTaskMemFree(method_raw);
      }
      ComPtr<IStream> content;
      request->get_Content(&content);
      const std::vector<std::uint8_t> body_bytes = read_stream(content.Get());
      const std::string body(body_bytes.begin(), body_bytes.end());

      std::string origin = "about:blank";
      LPWSTR source_raw = nullptr;
      if (webview && SUCCEEDED(webview->get_Source(&source_raw)) && source_raw != nullptr) {
        origin = wide_to_utf8(source_raw);
        CoTaskMemFree(source_raw);
      }

      const IpcRouter::HttpResponse ipc_response =
          ipc.handle_http(method, uri, body, origin);
      ComPtr<IStream> ipc_stream;
      ipc_stream.Attach(create_memory_stream(ipc_response.body));
      std::wstring headers = L"Content-Type: ";
      headers += utf8_to_wide(ipc_response.content_type);
      headers += L"\r\nAccess-Control-Allow-Origin: *\r\n";
      headers += L"Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
      headers += L"Access-Control-Allow-Headers: Content-Type\r\n";
      headers += L"Access-Control-Expose-Headers: Content-Type, X-Chupa-Binary\r\n";
      if (ipc_response.content_type == "application/octet-stream") {
        headers += L"X-Chupa-Binary: 1\r\n";
      }

      ComPtr<ICoreWebView2WebResourceResponse> ipc_web_response;
      if (SUCCEEDED(environment->CreateWebResourceResponse(
              ipc_stream.Get(), ipc_response.status,
              status_reason(ipc_response.status), headers.c_str(), &ipc_web_response)) &&
          ipc_web_response) {
        args->put_Response(ipc_web_response.Get());
      }
      return S_OK;
    }

    const Asset* asset = assets ? assets->find(uri) : nullptr;
    ComPtr<IStream> stream;
    stream.Attach(create_memory_stream(asset));

    int status = 200;
    std::wstring reason = L"OK";
    std::wstring headers;
    if (asset == nullptr) {
      status = 404;
      reason = L"Not Found";
    } else if (!stream) {
      status = 500;
      reason = L"Internal Server Error";
    } else {
      const std::string mime = asset->mime_type.empty()
                                   ? std::string("application/octet-stream")
                                   : std::string(asset->mime_type);
      headers = L"Content-Type: ";
      headers += utf8_to_wide(mime);
      headers += L"\r\n";
    }

    ComPtr<ICoreWebView2WebResourceResponse> response;
    if (SUCCEEDED(environment->CreateWebResourceResponse(
            stream.Get(), status, reason.c_str(), headers.c_str(), &response)) &&
        response) {
      args->put_Response(response.Get());
    }
    return S_OK;
  }

  HRESULT on_web_message(ICoreWebView2WebMessageReceivedEventArgs* args) {
    if (args == nullptr) {
      return S_OK;
    }

    LPWSTR raw = nullptr;
    std::string message;
    const HRESULT string_result = args->TryGetWebMessageAsString(&raw);
    if (SUCCEEDED(string_result) && raw != nullptr) {
      message = wide_to_utf8(raw);
      CoTaskMemFree(raw);
    } else {
      if (raw != nullptr) {
        CoTaskMemFree(raw);
        raw = nullptr;
      }
      if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw != nullptr) {
        message = wide_to_utf8(raw);
        CoTaskMemFree(raw);
      }
    }

    std::string origin = "about:blank";
    LPWSTR source_raw = nullptr;
    if (SUCCEEDED(args->get_Source(&source_raw)) && source_raw != nullptr) {
      origin = wide_to_utf8(source_raw);
      CoTaskMemFree(source_raw);
    }
    auto callback = message_callback;
    ipc.handle_message(message, origin);
    if (callback) {
      callback(std::string_view(message));
    }
    return S_OK;
  }
};

namespace {

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  WindowsState* self =
      reinterpret_cast<WindowsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<WindowsState*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self != nullptr) {
      self->hwnd = hwnd;
    }
  }

  switch (message) {
    case kExecuteScriptMessage:
      if (self != nullptr && lparam != 0) {
        std::unique_ptr<std::string> script(reinterpret_cast<std::string*>(lparam));
        self->eval_js(*script);
      }
      return 0;

    case WM_SIZE:
      if (self != nullptr && self->controller) {
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        self->controller->put_Bounds(bounds);
      }
      return 0;

    case WM_GETMINMAXINFO: {
      DefWindowProcW(hwnd, message, wparam, lparam);
      if (self != nullptr) {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        if (self->min_width > 0) {
          info->ptMinTrackSize.x = self->min_width;
        }
        if (self->min_height > 0) {
          info->ptMinTrackSize.y = self->min_height;
        }
      }
      return 0;
    }

    case WM_SETFOCUS:
      if (self != nullptr && self->controller) {
        self->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
      }
      return 0;

    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      if (self != nullptr) {
        self->hwnd = nullptr;
        self->quit_requested.store(true, std::memory_order_release);
      }
      PostQuitMessage(0);
      return 0;

    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

ATOM register_window_class() {
  WNDCLASSEXW window_class{};
  window_class.cbSize = static_cast<UINT>(sizeof(window_class));
  window_class.style = CS_HREDRAW | CS_VREDRAW;
  window_class.lpfnWndProc = window_proc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hbrBackground =
      reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_WINDOW + 1));
  window_class.lpszClassName = kWindowClassName;

  const ATOM atom = RegisterClassExW(&window_class);
  if (atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return 0;
  }
  return atom != 0 ? atom : static_cast<ATOM>(1);
}

}  // namespace

struct Window::Impl {
  std::shared_ptr<WindowsState> state;
  bool com_initialized = false;

  ~Impl() {
    if (state) {
      state->closing = true;
      if (state->hwnd != nullptr) {
        SetWindowLongPtrW(state->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(state->hwnd);
        state->hwnd = nullptr;
      }
      state->shutdown();
      state.reset();
    }
    if (com_initialized) {
      CoUninitialize();
    }
  }
};

Window::Window(AppConfig config) : impl_(std::make_unique<Impl>()) {
  const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
    throw std::runtime_error("chupa: CoInitializeEx failed");
  }
  impl_->com_initialized = SUCCEEDED(com_result);

  impl_->state = std::make_shared<WindowsState>();
  WindowsState& state = *impl_->state;
  state.config = std::move(config);
  state.ipc.set_sender([weak = std::weak_ptr<WindowsState>(impl_->state)](
                           std::string_view script) {
    if (auto locked = weak.lock()) {
      locked->post_script(script);
    }
  });
  state.min_width = std::max(0, state.config.min_width);
  state.min_height = std::max(0, state.config.min_height);
  state.resizable = state.config.resizable;
  state.decorations = state.config.decorations;
  state.devtools = state.config.devtools;

  if (register_window_class() == 0) {
    throw std::runtime_error("chupa: failed to register the Win32 window class");
  }

  DWORD style = WS_OVERLAPPEDWINDOW;
  if (!state.resizable) {
    style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
  }
  if (!state.decorations) {
    style &= ~(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
  }

  const std::wstring title = utf8_to_wide(state.config.title);
  HWND hwnd = CreateWindowExW(0, kWindowClassName, title.c_str(), style, CW_USEDEFAULT,
                              CW_USEDEFAULT, std::max(1, state.config.width),
                              std::max(1, state.config.height), nullptr, nullptr,
                              GetModuleHandleW(nullptr), impl_->state.get());
  if (hwnd == nullptr) {
    throw std::runtime_error("chupa: failed to create the Win32 window");
  }
  state.hwnd = hwnd;
  state.thread_id = GetCurrentThreadId();

  auto weak = std::weak_ptr<WindowsState>(impl_->state);
  auto handler =
      Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [weak](HRESULT env_result, ICoreWebView2Environment* env) -> HRESULT {
            if (auto state = weak.lock()) {
              return state->on_environment_created(env_result, env);
            }
            return S_OK;
          });
  if (!handler) {
    throw std::runtime_error("chupa: failed to allocate the WebView2 environment handler");
  }

  const HRESULT environment_result =
      CreateCoreWebView2EnvironmentWithOptions(nullptr, nullptr, nullptr, handler.Get());
  if (FAILED(environment_result)) {
    throw std::runtime_error("chupa: failed to create the WebView2 environment");
  }
}

Window::~Window() = default;

void Window::set_html(std::string_view html) {
  if (impl_->state) {
    impl_->state->set_html(html);
  }
}

void Window::navigate(std::string_view url) {
  if (impl_->state) {
    impl_->state->navigate(url);
  }
}

void Window::eval_js(std::string_view script) {
  if (impl_->state) {
    impl_->state->eval_js(script);
  }
}

void Window::on_message(std::function<void(std::string_view)> cb) {
  if (impl_->state) {
    impl_->state->message_callback = std::move(cb);
  }
}

void Window::set_title(std::string_view title) {
  if (!impl_->state || impl_->state->hwnd == nullptr) {
    return;
  }
  SetWindowTextW(impl_->state->hwnd, utf8_to_wide(title).c_str());
}

void Window::set_size(int width, int height) {
  if (!impl_->state || impl_->state->hwnd == nullptr) {
    return;
  }
  SetWindowPos(impl_->state->hwnd, nullptr, 0, 0, std::max(1, width),
               std::max(1, height), SWP_NOMOVE | SWP_NOZORDER);
}

void Window::set_min_size(int width, int height) {
  if (!impl_->state) {
    return;
  }
  impl_->state->min_width = std::max(0, width);
  impl_->state->min_height = std::max(0, height);
  if (impl_->state->hwnd == nullptr) {
    return;
  }

  RECT rect{};
  GetWindowRect(impl_->state->hwnd, &rect);
  const int current_width = rect.right - rect.left;
  const int current_height = rect.bottom - rect.top;
  const int target_width = std::max(current_width, impl_->state->min_width);
  const int target_height = std::max(current_height, impl_->state->min_height);
  if (target_width != current_width || target_height != current_height) {
    SetWindowPos(impl_->state->hwnd, nullptr, 0, 0, target_width, target_height,
                 SWP_NOMOVE | SWP_NOZORDER);
  }
}

void Window::set_resizable(bool resizable) {
  if (!impl_->state) {
    return;
  }
  impl_->state->resizable = resizable;
  if (impl_->state->hwnd == nullptr) {
    return;
  }

  LONG_PTR style = GetWindowLongPtrW(impl_->state->hwnd, GWL_STYLE);
  const LONG_PTR resize_mask =
      static_cast<LONG_PTR>(WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (resizable) {
    style |= resize_mask;
  } else {
    style &= ~resize_mask;
  }
  SetWindowLongPtrW(impl_->state->hwnd, GWL_STYLE, style);
  SetWindowPos(impl_->state->hwnd, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

void Window::set_decorations(bool decorated) {
  if (!impl_->state) {
    return;
  }
  impl_->state->decorations = decorated;
  if (impl_->state->hwnd == nullptr) {
    return;
  }

  LONG_PTR style = GetWindowLongPtrW(impl_->state->hwnd, GWL_STYLE);
  const LONG_PTR decorations =
      static_cast<LONG_PTR>(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
  const LONG_PTR resize_mask =
      static_cast<LONG_PTR>(WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (decorated) {
    style |= decorations;
  } else {
    style &= ~decorations;
  }
  if (!impl_->state->resizable) {
    style &= ~resize_mask;
  }
  SetWindowLongPtrW(impl_->state->hwnd, GWL_STYLE, style);
  SetWindowPos(impl_->state->hwnd, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

void Window::minimize() {
  if (impl_->state && impl_->state->hwnd != nullptr) {
    ShowWindow(impl_->state->hwnd, SW_MINIMIZE);
  }
}

void Window::maximize() {
  if (impl_->state && impl_->state->hwnd != nullptr) {
    ShowWindow(impl_->state->hwnd, SW_MAXIMIZE);
  }
}

void Window::center() {
  if (!impl_->state || impl_->state->hwnd == nullptr) {
    return;
  }

  RECT rect{};
  GetWindowRect(impl_->state->hwnd, &rect);
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;

  HMONITOR monitor = MonitorFromWindow(impl_->state->hwnd, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = static_cast<DWORD>(sizeof(info));
  if (GetMonitorInfoW(monitor, &info)) {
    const int work_width = info.rcWork.right - info.rcWork.left;
    const int work_height = info.rcWork.bottom - info.rcWork.top;
    const int x = info.rcWork.left + std::max(0, (work_width - width) / 2);
    const int y = info.rcWork.top + std::max(0, (work_height - height) / 2);
    SetWindowPos(impl_->state->hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
  }
}

void Window::open_devtools() {
  if (!impl_->state) {
    return;
  }
  impl_->state->devtools_requested = true;
  if (!impl_->state->webview) {
    return;
  }

  ComPtr<ICoreWebView2Settings> settings;
  if (SUCCEEDED(impl_->state->webview->get_Settings(&settings)) && settings) {
    settings->put_AreDevToolsEnabled(TRUE);
  }
  impl_->state->webview->OpenDevToolsWindow();
}

void Window::set_assets(AssetBundle bundle) {
  if (impl_->state) {
    *impl_->state->assets = std::move(bundle);
  }
}

void Window::register_asset(std::string path, std::string text,
                            std::string_view mime_type) {
  if (impl_->state) {
    impl_->state->assets->add_text(std::move(path), std::move(text), mime_type);
  }
}

void Window::register_asset(std::string path, std::span<const std::uint8_t> data,
                            std::string_view mime_type) {
  if (impl_->state) {
    impl_->state->assets->add(std::move(path), data, mime_type);
  }
}

void Window::register_asset(std::string path, std::vector<std::uint8_t> data,
                            std::string_view mime_type) {
  if (impl_->state) {
    impl_->state->assets->add_bytes(std::move(path), std::move(data), mime_type);
  }
}

void Window::show() {
  if (impl_->state && impl_->state->hwnd != nullptr) {
    ShowWindow(impl_->state->hwnd, SW_SHOW);
    UpdateWindow(impl_->state->hwnd);
  }
}

void Window::close() {
  if (!impl_->state) {
    return;
  }
  if (impl_->state->hwnd != nullptr) {
    if (GetCurrentThreadId() == impl_->state->thread_id) {
      DestroyWindow(impl_->state->hwnd);
      impl_->state->quit_requested.store(true, std::memory_order_release);
    } else {
      PostMessageW(impl_->state->hwnd, WM_CLOSE, 0, 0);
    }
  } else {
    impl_->state->quit_requested.store(true, std::memory_order_release);
  }
}

void Window::run() {
  if (!impl_->state || impl_->state->quit_requested.load(std::memory_order_acquire)) {
    return;
  }

  impl_->state->running.store(true, std::memory_order_release);
  MSG message{};
  while (!impl_->state->quit_requested.load(std::memory_order_acquire) &&
         GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  impl_->state->running.store(false, std::memory_order_release);
}

void Window::quit() {
  if (impl_->state) {
    impl_->state->request_quit();
  }
}

IpcRouter& Window::router() { return impl_->state->ipc; }

struct App::Impl {
  std::unique_ptr<Window> window;
};

App::App(AppConfig config) : impl_(std::make_unique<Impl>()) {
  impl_->window = std::make_unique<Window>(std::move(config));
}

App::~App() = default;

Window& App::window() { return *impl_->window; }

void App::run() { impl_->window->run(); }

void App::quit() { impl_->window->quit(); }

}  // namespace chupa
