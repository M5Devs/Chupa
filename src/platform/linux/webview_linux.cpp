#include <chupa/app.hpp>
#include <chupa/assets.hpp>

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <libsoup/soup.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace chupa {
namespace {

bool ensure_gtk_initialized() {
  static const bool ok = [] {
    int argc = 0;
    char** argv = nullptr;
    return gtk_init_check(&argc, &argv) != FALSE;
  }();
  return ok;
}

std::string to_string(std::string_view value) { return std::string(value); }

#if defined(WEBKIT_CHECK_VERSION) && WEBKIT_CHECK_VERSION(2, 40, 0)
void on_evaluate_javascript_finished(GObject* source, GAsyncResult* result, gpointer) {
  GError* error = nullptr;
  JSCValue* value =
      webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(source), result, &error);
  if (value != nullptr) {
    g_object_unref(value);
  }
  if (error != nullptr) {
    g_error_free(error);
  }
}
#else
void on_evaluate_javascript_finished(GObject* source, GAsyncResult* result, gpointer) {
  GError* error = nullptr;
  WebKitJavascriptResult* value =
      webkit_web_view_run_javascript_finish(WEBKIT_WEB_VIEW(source), result, &error);
  if (value != nullptr) {
    webkit_javascript_result_unref(value);
  }
  if (error != nullptr) {
    g_error_free(error);
  }
}
#endif

struct ChupaSchemeHandler {
  std::shared_ptr<AssetBundle> assets;
  IpcRouter* ipc = nullptr;
};

std::string scheme_origin(WebKitURISchemeRequest* request) {
  WebKitWebView* webview = webkit_uri_scheme_request_get_web_view(request);
  const gchar* uri = webview != nullptr ? webkit_web_view_get_uri(webview) : nullptr;
  return uri != nullptr ? std::string(uri) : std::string("about:blank");
}

std::string read_request_body(WebKitURISchemeRequest* request) {
#if defined(WEBKIT_CHECK_VERSION) && WEBKIT_CHECK_VERSION(2, 40, 0)
  GInputStream* body = webkit_uri_scheme_request_get_http_body(request);
  if (body == nullptr) {
    return {};
  }
  std::string result;
  char buffer[4096];
  while (true) {
    const gssize read = g_input_stream_read(body, buffer, sizeof(buffer), nullptr, nullptr);
    if (read <= 0) {
      break;
    }
    result.append(buffer, static_cast<std::size_t>(read));
  }
  g_object_unref(body);
  return result;
#else
  (void)request;
  return {};
#endif
}

const char* status_reason(int status) {
  switch (status) {
    case 200:
      return "OK";
    case 204:
      return "No Content";
    case 403:
      return "Forbidden";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    default:
      return "Internal Server Error";
  }
}

void finish_not_found(WebKitURISchemeRequest* request);

void finish_http_response(WebKitURISchemeRequest* request,
                          const IpcRouter::HttpResponse& response) {
#if defined(WEBKIT_CHECK_VERSION) && WEBKIT_CHECK_VERSION(2, 40, 0)
  const gsize size = static_cast<gsize>(response.body.size());
  GInputStream* stream = nullptr;
  if (size == 0) {
    stream = g_memory_input_stream_new();
  } else {
    gpointer data = g_malloc(size);
    std::memcpy(data, response.body.data(), size);
    stream = g_memory_input_stream_new_from_data(data, static_cast<gssize>(size), g_free);
    if (stream == nullptr) {
      g_free(data);
      finish_not_found(request);
      return;
    }
  }

  WebKitURISchemeResponse* scheme_response =
      webkit_uri_scheme_response_new(stream, static_cast<gint64>(size));
  webkit_uri_scheme_response_set_status(scheme_response,
                                        static_cast<guint>(response.status),
                                        status_reason(response.status));
  webkit_uri_scheme_response_set_content_type(scheme_response,
                                               response.content_type.c_str());

  SoupMessageHeaders* headers = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
  soup_message_headers_append(headers, "Content-Type", response.content_type.c_str());
  soup_message_headers_append(headers, "Access-Control-Allow-Origin", "*");
  soup_message_headers_append(headers, "Access-Control-Allow-Methods",
                              "GET, POST, OPTIONS");
  soup_message_headers_append(headers, "Access-Control-Allow-Headers", "Content-Type");
  soup_message_headers_append(headers, "Access-Control-Expose-Headers",
                              "Content-Type, X-Chupa-Binary");
  if (response.content_type == "application/octet-stream") {
    soup_message_headers_append(headers, "X-Chupa-Binary", "1");
  }
  webkit_uri_scheme_response_set_http_headers(scheme_response, headers);

  webkit_uri_scheme_request_finish_with_response(request, scheme_response);
  g_object_unref(scheme_response);
  g_object_unref(stream);
#else
  (void)response;
  finish_not_found(request);
#endif
}

void finish_not_found(WebKitURISchemeRequest* request) {
  GError* error = g_error_new_literal(WEBKIT_NETWORK_ERROR,
                                      WEBKIT_NETWORK_ERROR_FILE_DOES_NOT_EXIST,
                                      "Chupa asset not found");
  webkit_uri_scheme_request_finish_error(request, error);
  g_error_free(error);
}

void on_chupa_scheme_request(WebKitURISchemeRequest* request, gpointer user_data) {
  auto* handler = static_cast<ChupaSchemeHandler*>(user_data);
  if (handler == nullptr || !handler->assets) {
    finish_not_found(request);
    return;
  }

  const gchar* request_uri = webkit_uri_scheme_request_get_uri(request);
  const std::string uri = request_uri != nullptr ? std::string(request_uri) : std::string();
  if (handler->ipc != nullptr && uri.rfind("chupa://__ipc/", 0) == 0) {
#if defined(WEBKIT_CHECK_VERSION) && WEBKIT_CHECK_VERSION(2, 40, 0)
    const gchar* raw_method = webkit_uri_scheme_request_get_http_method(request);
    const std::string method = raw_method != nullptr ? std::string(raw_method) : "POST";
#else
    const std::string method = "POST";
#endif
    const std::string body = read_request_body(request);
    const IpcRouter::HttpResponse response =
        handler->ipc->handle_http(method, uri, body, scheme_origin(request));
    finish_http_response(request, response);
    return;
  }

  const gchar* request_path = webkit_uri_scheme_request_get_path(request);
  if (request_path == nullptr) {
    finish_not_found(request);
    return;
  }

  const Asset* asset = handler->assets->find(std::string_view(request_path));
  if (asset == nullptr) {
    finish_not_found(request);
    return;
  }

  GInputStream* stream = nullptr;
  if (asset->data.empty()) {
    stream = g_memory_input_stream_new();
  } else {
    // The stream owns a copy so WebKit can consume it independently of the
    // bundle's lifetime, even if set_assets() replaces the registry later.
    const gsize size = static_cast<gsize>(asset->data.size());
    gpointer data = g_malloc(size);
    std::memcpy(data, asset->data.data(), size);
    stream = g_memory_input_stream_new_from_data(data, static_cast<gssize>(size), g_free);
    if (stream == nullptr) {
      g_free(data);
      finish_not_found(request);
      return;
    }
  }
  if (stream == nullptr) {
    finish_not_found(request);
    return;
  }

  const std::string mime_type =
      asset->mime_type.empty() ? std::string("application/octet-stream")
                               : std::string(asset->mime_type);
  webkit_uri_scheme_request_finish(request, stream,
                                   static_cast<gint64>(asset->data.size()), mime_type.c_str());
  g_object_unref(stream);
}

void destroy_chupa_scheme_handler(gpointer data) {
  delete static_cast<ChupaSchemeHandler*>(data);
}

void evaluate_js_on_webview(GtkWidget* webview, const std::string& script) {
  if (webview == nullptr) {
    return;
  }
#if defined(WEBKIT_CHECK_VERSION) && WEBKIT_CHECK_VERSION(2, 40, 0)
  webkit_web_view_evaluate_javascript(WEBKIT_WEB_VIEW(webview), script.c_str(), -1,
                                      nullptr, nullptr, nullptr,
                                      on_evaluate_javascript_finished, nullptr);
#else
  webkit_web_view_run_javascript(WEBKIT_WEB_VIEW(webview), script.c_str(), nullptr,
                                 on_evaluate_javascript_finished, nullptr);
#endif
}

struct ScriptDispatch {
  GWeakRef weak{};
  std::string script;
};

gboolean run_script_dispatch(gpointer data) {
  auto* dispatch = static_cast<ScriptDispatch*>(data);
  GtkWidget* webview = GTK_WIDGET(g_weak_ref_get(&dispatch->weak));
  if (webview != nullptr) {
    evaluate_js_on_webview(webview, dispatch->script);
    g_object_unref(webview);
  }
  g_weak_ref_clear(&dispatch->weak);
  delete dispatch;
  return G_SOURCE_REMOVE;
}

}  // namespace

struct Window::Impl {
  AppConfig config;
  GtkWidget* window = nullptr;
  GtkWidget* webview = nullptr;
  WebKitUserContentManager* content_manager = nullptr;
  std::shared_ptr<AssetBundle> assets = std::make_shared<AssetBundle>();
  IpcRouter ipc;
  std::atomic<GMainLoop*> loop{nullptr};
  std::function<void(std::string_view)> message_callback;
  std::atomic<bool> running{false};
  std::atomic<bool> quit_requested{false};
  gulong destroy_handler = 0;
  gulong webview_destroy_handler = 0;
  gulong message_handler = 0;

  void request_quit() {
    quit_requested.store(true, std::memory_order_release);
    if (GMainLoop* active_loop = loop.load(std::memory_order_acquire)) {
      g_main_loop_quit(active_loop);
    }
  }

  void post_script(std::string_view script) {
    if (webview == nullptr) {
      return;
    }
    auto* dispatch = new ScriptDispatch();
    g_weak_ref_init(&dispatch->weak, webview);
    dispatch->script.assign(script);
    if (g_idle_add(run_script_dispatch, dispatch) == 0) {
      g_weak_ref_clear(&dispatch->weak);
      delete dispatch;
    }
  }

  static void on_window_destroy(GtkWidget*, gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    self->window = nullptr;
    self->webview = nullptr;
    self->content_manager = nullptr;
    self->request_quit();
  }

  static void on_webview_destroy(GtkWidget*, gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    self->webview = nullptr;
    self->content_manager = nullptr;
  }

  static void on_script_message(WebKitUserContentManager* manager,
                                WebKitJavascriptResult* result, gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    // Keep the manager alive for the whole emission: the callback may close
    // the window, which destroys the web view that owns this manager.
    g_object_ref(manager);

    JSCValue* value = webkit_javascript_result_get_js_value(result);
    gchar* text = value != nullptr ? jsc_value_to_string(value) : nullptr;
    std::string message = text != nullptr ? std::string(text) : std::string();
    g_free(text);

    // Copy before invoking: the callback is allowed to call close()/quit(),
    // which may mutate or release state owned by this Impl.
    auto callback = self->message_callback;

    // Route IPC envelopes first, then preserve M1 on_message semantics by
    // delivering every raw message to the user callback.
    std::string origin = "about:blank";
    if (self->webview != nullptr) {
      const gchar* uri = webkit_web_view_get_uri(WEBKIT_WEB_VIEW(self->webview));
      if (uri != nullptr) {
        origin = uri;
      }
    }
    self->ipc.handle_message(message, origin);

    if (callback) {
      callback(std::string_view(message));
    }

    g_object_unref(manager);
  }

  void disconnect_signals() {
    if (window != nullptr && destroy_handler != 0) {
      g_signal_handler_disconnect(window, destroy_handler);
      destroy_handler = 0;
    }
    if (webview != nullptr && webview_destroy_handler != 0) {
      g_signal_handler_disconnect(webview, webview_destroy_handler);
      webview_destroy_handler = 0;
    }
    if (content_manager != nullptr && message_handler != 0) {
      g_signal_handler_disconnect(content_manager, message_handler);
      message_handler = 0;
    }
  }
};

Window::Window(AppConfig config) : impl_(std::make_unique<Impl>()) {
  impl_->config = std::move(config);
  impl_->ipc.set_sender([this](std::string_view script) { impl_->post_script(script); });

  if (!ensure_gtk_initialized()) {
    throw std::runtime_error(
        "chupa: failed to initialize GTK; is a display available? (try xvfb-run)");
  }

  impl_->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(impl_->window), impl_->config.title.c_str());
  gtk_window_set_default_size(GTK_WINDOW(impl_->window), impl_->config.width,
                              impl_->config.height);
  gtk_window_set_resizable(GTK_WINDOW(impl_->window),
                           impl_->config.resizable ? TRUE : FALSE);
  gtk_window_set_decorated(GTK_WINDOW(impl_->window),
                           impl_->config.decorations ? TRUE : FALSE);
  if (impl_->config.min_width > 0 || impl_->config.min_height > 0) {
    GdkGeometry geometry{};
    geometry.min_width = std::max(0, impl_->config.min_width);
    geometry.min_height = std::max(0, impl_->config.min_height);
    gtk_window_set_geometry_hints(GTK_WINDOW(impl_->window), nullptr, &geometry,
                                  GDK_HINT_MIN_SIZE);
  }

  auto scheme_handler = std::make_unique<ChupaSchemeHandler>();
  scheme_handler->assets = impl_->assets;
  scheme_handler->ipc = &impl_->ipc;

  WebKitWebContext* context = webkit_web_context_new();
  if (context == nullptr) {
    gtk_widget_destroy(impl_->window);
    impl_->window = nullptr;
    throw std::runtime_error("chupa: failed to create a WebKit web context");
  }

  if (WebKitSecurityManager* security = webkit_web_context_get_security_manager(context)) {
    webkit_security_manager_register_uri_scheme_as_secure(security, "chupa");
    webkit_security_manager_register_uri_scheme_as_cors_enabled(security, "chupa");
  }

  webkit_web_context_register_uri_scheme(context, "chupa", on_chupa_scheme_request,
                                         scheme_handler.release(),
                                         destroy_chupa_scheme_handler);

  impl_->webview = webkit_web_view_new_with_context(context);
  g_object_unref(context);
  if (impl_->webview == nullptr) {
    gtk_widget_destroy(impl_->window);
    impl_->window = nullptr;
    throw std::runtime_error("chupa: failed to create the WebKit web view");
  }

  impl_->content_manager =
      webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(impl_->webview));

  if (WebKitSettings* settings =
          webkit_web_view_get_settings(WEBKIT_WEB_VIEW(impl_->webview))) {
    webkit_settings_set_enable_developer_extras(settings,
                                                impl_->config.devtools ? TRUE : FALSE);
  }

  if (!webkit_user_content_manager_register_script_message_handler(impl_->content_manager,
                                                                    "chupa")) {
    impl_->disconnect_signals();
    gtk_widget_destroy(impl_->webview);
    gtk_widget_destroy(impl_->window);
    impl_->webview = nullptr;
    impl_->window = nullptr;
    impl_->content_manager = nullptr;
    throw std::runtime_error("chupa: failed to register the 'chupa' script message handler");
  }

  const std::string shim_source(IpcRouter::shim_script());
  WebKitUserScript* shim = webkit_user_script_new(
      shim_source.c_str(), WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
      WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, nullptr, nullptr);
  webkit_user_content_manager_add_script(impl_->content_manager, shim);
  webkit_user_script_unref(shim);

  impl_->message_handler = g_signal_connect(
      impl_->content_manager, "script-message-received::chupa",
      G_CALLBACK(Impl::on_script_message), impl_.get());
  impl_->webview_destroy_handler = g_signal_connect(
      impl_->webview, "destroy", G_CALLBACK(Impl::on_webview_destroy), impl_.get());
  impl_->destroy_handler = g_signal_connect(
      impl_->window, "destroy", G_CALLBACK(Impl::on_window_destroy), impl_.get());

  gtk_container_add(GTK_CONTAINER(impl_->window), impl_->webview);
}

Window::~Window() {
  if (!impl_) {
    return;
  }

  impl_->quit_requested.store(true, std::memory_order_release);
  if (GMainLoop* active_loop = impl_->loop.exchange(nullptr, std::memory_order_acq_rel)) {
    g_main_loop_quit(active_loop);
    g_main_loop_unref(active_loop);
  }

  impl_->disconnect_signals();

  if (impl_->webview != nullptr) {
    gtk_widget_destroy(impl_->webview);
    impl_->webview = nullptr;
    impl_->content_manager = nullptr;
  }
  if (impl_->window != nullptr) {
    gtk_widget_destroy(impl_->window);
    impl_->window = nullptr;
  }
}

void Window::set_html(std::string_view html) {
  if (impl_->webview == nullptr) {
    return;
  }
  const std::string owned = to_string(html);
  webkit_web_view_load_html(WEBKIT_WEB_VIEW(impl_->webview), owned.c_str(), nullptr);
}

void Window::navigate(std::string_view url) {
  if (impl_->webview == nullptr) {
    return;
  }
  const std::string owned = to_string(url);
  webkit_web_view_load_uri(WEBKIT_WEB_VIEW(impl_->webview), owned.c_str());
}

void Window::eval_js(std::string_view script) {
  if (impl_->webview == nullptr) {
    return;
  }
  const std::string owned = to_string(script);
  evaluate_js_on_webview(impl_->webview, owned);
}

void Window::on_message(std::function<void(std::string_view)> cb) {
  impl_->message_callback = std::move(cb);
}

void Window::set_title(std::string_view title) {
  if (impl_->window == nullptr) {
    return;
  }
  const std::string owned = to_string(title);
  gtk_window_set_title(GTK_WINDOW(impl_->window), owned.c_str());
}

void Window::set_size(int width, int height) {
  if (impl_->window == nullptr) {
    return;
  }
  gtk_window_resize(GTK_WINDOW(impl_->window), std::max(1, width), std::max(1, height));
}

void Window::set_min_size(int width, int height) {
  if (impl_->window == nullptr) {
    return;
  }
  GdkGeometry geometry{};
  geometry.min_width = std::max(0, width);
  geometry.min_height = std::max(0, height);
  gtk_window_set_geometry_hints(GTK_WINDOW(impl_->window), nullptr, &geometry,
                                GDK_HINT_MIN_SIZE);
}

void Window::set_resizable(bool resizable) {
  if (impl_->window != nullptr) {
    gtk_window_set_resizable(GTK_WINDOW(impl_->window), resizable ? TRUE : FALSE);
  }
}

void Window::set_decorations(bool decorated) {
  if (impl_->window != nullptr) {
    gtk_window_set_decorated(GTK_WINDOW(impl_->window), decorated ? TRUE : FALSE);
  }
}

void Window::minimize() {
  if (impl_->window != nullptr) {
    gtk_window_iconify(GTK_WINDOW(impl_->window));
  }
}

void Window::maximize() {
  if (impl_->window != nullptr) {
    gtk_window_maximize(GTK_WINDOW(impl_->window));
  }
}

void Window::center() {
  if (impl_->window == nullptr) {
    return;
  }

  GtkWindow* window = GTK_WINDOW(impl_->window);
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  GdkDisplay* display = gdk_window != nullptr
                            ? gdk_window_get_display(gdk_window)
                            : gtk_widget_get_display(impl_->window);
  GdkMonitor* monitor =
      gdk_window != nullptr ? gdk_display_get_monitor_at_window(display, gdk_window) : nullptr;
  if (monitor == nullptr && display != nullptr && gdk_display_get_n_monitors(display) > 0) {
    monitor = gdk_display_get_monitor(display, 0);
  }

  if (monitor == nullptr) {
    gtk_window_set_position(window, GTK_WIN_POS_CENTER);
    return;
  }

  GdkRectangle workarea{};
  gdk_monitor_get_workarea(monitor, &workarea);
  gint width = 0;
  gint height = 0;
  gtk_window_get_size(window, &width, &height);
  const gint x = workarea.x + std::max(0, (workarea.width - width) / 2);
  const gint y = workarea.y + std::max(0, (workarea.height - height) / 2);
  gtk_window_move(window, x, y);
}

void Window::open_devtools() {
  if (impl_->webview == nullptr) {
    return;
  }
  if (WebKitSettings* settings =
          webkit_web_view_get_settings(WEBKIT_WEB_VIEW(impl_->webview))) {
    webkit_settings_set_enable_developer_extras(settings, TRUE);
  }
  if (WebKitWebInspector* inspector =
          webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(impl_->webview))) {
    webkit_web_inspector_show(inspector);
  }
}

void Window::set_assets(AssetBundle bundle) { *impl_->assets = std::move(bundle); }

void Window::register_asset(std::string path, std::string text,
                            std::string_view mime_type) {
  impl_->assets->add_text(std::move(path), std::move(text), mime_type);
}

void Window::register_asset(std::string path, std::span<const std::uint8_t> data,
                            std::string_view mime_type) {
  impl_->assets->add(std::move(path), data, mime_type);
}

void Window::register_asset(std::string path, std::vector<std::uint8_t> data,
                            std::string_view mime_type) {
  impl_->assets->add_bytes(std::move(path), std::move(data), mime_type);
}

void Window::show() {
  if (impl_->window != nullptr) {
    gtk_widget_show_all(impl_->window);
  }
}

void Window::close() {
  if (impl_->window != nullptr) {
    gtk_widget_destroy(impl_->window);
  }
  impl_->request_quit();
}

void Window::run() {
  if (impl_->quit_requested.load(std::memory_order_acquire)) {
    return;
  }

  GMainLoop* active_loop = impl_->loop.load(std::memory_order_acquire);
  if (active_loop == nullptr) {
    active_loop = g_main_loop_new(nullptr, FALSE);
    if (active_loop == nullptr) {
      return;
    }
    impl_->loop.store(active_loop, std::memory_order_release);
  }

  impl_->running.store(true, std::memory_order_release);
  if (!impl_->quit_requested.load(std::memory_order_acquire)) {
    g_main_loop_run(active_loop);
  }
  impl_->running.store(false, std::memory_order_release);
}

void Window::quit() { impl_->request_quit(); }

IpcRouter& Window::router() { return impl_->ipc; }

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
