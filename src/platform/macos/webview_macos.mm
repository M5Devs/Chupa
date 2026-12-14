#include <chupa/app.hpp>
#include <chupa/assets.hpp>

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#import <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chupa {
namespace {

NSString* to_nsstring(std::string_view value) {
  if (value.empty()) {
    return @"";
  }
  return [[NSString alloc] initWithBytes:value.data()
                                 length:value.size()
                               encoding:NSUTF8StringEncoding];
}

std::string from_nsstring(NSString* value) {
  if (value == nil) {
    return {};
  }
  const char* utf8 = value.UTF8String;
  return utf8 != nullptr ? std::string(utf8) : std::string();
}

}  // namespace

struct MacState;

}  // namespace chupa

@class ChupaWindowDelegate;
@class ChupaScriptMessageHandler;
@class ChupaSchemeHandler;

namespace chupa {

struct MacState : std::enable_shared_from_this<MacState> {
  __strong NSWindow* window = nil;
  __strong WKWebView* webview = nil;
  __strong ChupaWindowDelegate* window_delegate = nil;
  __strong ChupaScriptMessageHandler* script_handler = nil;
  __strong ChupaSchemeHandler* scheme_handler = nil;

  AppConfig config;
  std::shared_ptr<AssetBundle> assets = std::make_shared<AssetBundle>();
  IpcRouter ipc;
  std::function<void(std::string_view)> message_callback;
  std::atomic<bool> quit_requested{false};
  std::atomic<bool> running{false};
  bool closing = false;
  bool resizable = true;
  bool decorations = true;
  bool devtools = false;

  MacState() = default;

  ~MacState() {
    closing = true;
    if (window != nil) {
      window.delegate = nil;
      [window close];
      window = nil;
    }
    if (webview != nil) {
      [webview stopLoading];
      [webview removeFromSuperview];
      webview = nil;
    }
    window_delegate = nil;
    script_handler = nil;
    scheme_handler = nil;
  }

  void set_html(std::string_view html) {
    if (webview == nil) {
      return;
    }
    [webview loadHTMLString:to_nsstring(html) baseURL:nil];
  }

  void navigate(std::string_view url) {
    if (webview == nil) {
      return;
    }
    NSURL* ns_url = [NSURL URLWithString:to_nsstring(url)];
    if (ns_url == nil) {
      return;
    }
    [webview loadRequest:[NSURLRequest requestWithURL:ns_url]];
  }

  void eval_js(std::string_view script) {
    if (webview == nil) {
      return;
    }
    [webview evaluateJavaScript:to_nsstring(script) completionHandler:nil];
  }

  void handle_message(std::string message, std::string origin) {
    auto callback = message_callback;
    ipc.handle_message(message, origin);
    if (callback) {
      callback(std::string_view(message));
    }
  }

  void post_script(std::string_view script) {
    std::string owned(script);
    std::weak_ptr<MacState> weak = weak_from_this();
    dispatch_async(dispatch_get_main_queue(), ^{
      if (auto state = weak.lock()) {
        state->eval_js(owned);
      }
    });
  }

  void request_quit() {
    quit_requested.store(true, std::memory_order_release);
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp stop:nil];
    });
  }

  void open_devtools() {
    if (webview == nil) {
      return;
    }
    if (@available(macOS 13.3, *)) {
      webview.inspectable = YES;
    }
    @try {
      [webview.configuration.preferences setValue:@YES
                                           forKey:@"developerExtrasEnabled"];
      [webview setValue:@YES forKey:@"inspectorVisible"];
    } @catch (NSException* exception) {
      (void)exception;
    }
  }
};

}  // namespace chupa

@interface ChupaWindowDelegate : NSObject <NSWindowDelegate>
- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state;
@end

@interface ChupaScriptMessageHandler : NSObject <WKScriptMessageHandler>
- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state;
@end

@interface ChupaSchemeHandler : NSObject <WKURLSchemeHandler>
- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state
                       assets:(std::shared_ptr<chupa::AssetBundle>)assets;
@end

@implementation ChupaWindowDelegate {
  std::weak_ptr<chupa::MacState> _state;
}

- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state {
  self = [super init];
  if (self) {
    _state = std::move(state);
  }
  return self;
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  if (auto state = _state.lock()) {
    state->request_quit();
  }
}

@end

@implementation ChupaScriptMessageHandler {
  std::weak_ptr<chupa::MacState> _state;
}

- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state {
  self = [super init];
  if (self) {
    _state = std::move(state);
  }
  return self;
}

- (void)userContentController:(WKUserContentController*)controller
      didReceiveScriptMessage:(WKScriptMessage*)message {
  (void)controller;
  if (![message.body isKindOfClass:[NSString class]]) {
    return;
  }
  if (auto state = _state.lock()) {
    std::string origin = "about:blank";
    if (message.webView.URL != nil) {
      origin = chupa::from_nsstring(message.webView.URL.absoluteString);
    }
    state->handle_message(chupa::from_nsstring(message.body), origin);
  }
}

@end

@implementation ChupaSchemeHandler {
  std::weak_ptr<chupa::MacState> _state;
  std::shared_ptr<chupa::AssetBundle> _assets;
}

- (instancetype)initWithState:(std::weak_ptr<chupa::MacState>)state
                       assets:(std::shared_ptr<chupa::AssetBundle>)assets {
  self = [super init];
  if (self) {
    _state = std::move(state);
    _assets = std::move(assets);
  }
  return self;
}

- (void)webView:(WKWebView*)webView
    startURLSchemeTask:(id<WKURLSchemeTask>)urlSchemeTask {
  NSURL* url = urlSchemeTask.request.URL;
  if (url == nil) {
    NSError* error = [NSError errorWithDomain:NSURLErrorDomain
                                         code:NSURLErrorBadURL
                                     userInfo:nil];
    [urlSchemeTask didFailWithError:error];
    return;
  }

  const std::string uri = chupa::from_nsstring(url.absoluteString);
  auto state = _state.lock();
  if (state && uri.rfind("chupa://__ipc/", 0) == 0) {
    std::string method = urlSchemeTask.request.HTTPMethod != nil
                             ? chupa::from_nsstring(urlSchemeTask.request.HTTPMethod)
                             : "POST";
    NSData* body_data = urlSchemeTask.request.HTTPBody;
    std::string body;
    if (body_data != nil) {
      body.assign(static_cast<const char*>(body_data.bytes),
                  static_cast<std::size_t>(body_data.length));
    }
    std::string origin = "about:blank";
    if (webView.URL != nil) {
      origin = chupa::from_nsstring(webView.URL.absoluteString);
    }
    const chupa::IpcRouter::HttpResponse ipc_response =
        state->ipc.handle_http(method, uri, body, origin);
    NSData* data = [NSData dataWithBytes:ipc_response.body.data()
                                  length:static_cast<NSUInteger>(ipc_response.body.size())];
    NSString* mime = chupa::to_nsstring(ipc_response.content_type);
    NSMutableDictionary* response_headers = [@{
      @"Content-Type" : mime,
      @"Access-Control-Allow-Origin" : @"*",
      @"Access-Control-Allow-Methods" : @"GET, POST, OPTIONS",
      @"Access-Control-Allow-Headers" : @"Content-Type",
      @"Access-Control-Expose-Headers" : @"Content-Type, X-Chupa-Binary"
    } mutableCopy];
    if ([mime isEqualToString:@"application/octet-stream"]) {
      response_headers[@"X-Chupa-Binary"] = @"1";
    }
    NSHTTPURLResponse* response =
        [[NSHTTPURLResponse alloc] initWithURL:url
                                    statusCode:ipc_response.status
                                   HTTPVersion:@"HTTP/1.1"
                                  headerFields:response_headers];
    [urlSchemeTask didReceiveResponse:response];
    [urlSchemeTask didReceiveData:data];
    [urlSchemeTask didFinish];
    return;
  }

  const chupa::Asset* asset = _assets ? _assets->find(uri) : nullptr;
  if (asset == nullptr) {
    NSError* error = [NSError errorWithDomain:NSURLErrorDomain
                                         code:NSURLErrorFileDoesNotExist
                                     userInfo:nil];
    [urlSchemeTask didFailWithError:error];
    return;
  }

  NSData* data = [NSData dataWithBytes:asset->data.data()
                                length:static_cast<NSUInteger>(asset->data.size())];
  NSString* mime = asset->mime_type.empty()
                       ? @"application/octet-stream"
                       : chupa::to_nsstring(asset->mime_type);
  NSURLResponse* response =
      [[NSURLResponse alloc] initWithURL:url
                               MIMEType:mime
                  expectedContentLength:static_cast<NSInteger>(data.length)
                       textEncodingName:nil];
  [urlSchemeTask didReceiveResponse:response];
  [urlSchemeTask didReceiveData:data];
  [urlSchemeTask didFinish];
}

- (void)webView:(WKWebView*)webView
    stopURLSchemeTask:(id<WKURLSchemeTask>)urlSchemeTask {
  (void)webView;
  (void)urlSchemeTask;
}

@end

namespace chupa {

struct Window::Impl {
  std::shared_ptr<MacState> state;

  ~Impl() { state.reset(); }
};

Window::Window(AppConfig config) : impl_(std::make_unique<Impl>()) {
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

    impl_->state = std::make_shared<MacState>();
    MacState& state = *impl_->state;
    state.config = std::move(config);
    state.ipc.set_sender([weak = std::weak_ptr<MacState>(impl_->state)](
                             std::string_view script) {
      if (auto locked = weak.lock()) {
        locked->post_script(script);
      }
    });
    state.resizable = state.config.resizable;
    state.decorations = state.config.decorations;
    state.devtools = state.config.devtools;

    NSRect frame = NSMakeRect(0, 0, std::max(1, state.config.width),
                              std::max(1, state.config.height));
    NSWindowStyleMask mask = 0;
    if (state.decorations) {
      mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
              NSWindowStyleMaskMiniaturizable;
    }
    if (state.resizable) {
      mask |= NSWindowStyleMaskResizable;
    }

    NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                   styleMask:mask
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    if (window == nil) {
      throw std::runtime_error("chupa: failed to create the Cocoa window");
    }
    [window setTitle:to_nsstring(state.config.title)];
    if (state.config.min_width > 0 || state.config.min_height > 0) {
      [window setContentMinSize:NSMakeSize(std::max(0, state.config.min_width),
                                           std::max(0, state.config.min_height))];
    }
    [window center];
    state.window = window;

    ChupaWindowDelegate* delegate =
        [[ChupaWindowDelegate alloc] initWithState:std::weak_ptr<MacState>(impl_->state)];
    state.window_delegate = delegate;
    window.delegate = delegate;

    WKWebViewConfiguration* web_configuration =
        [[WKWebViewConfiguration alloc] init];
    if (state.devtools) {
      @try {
        [web_configuration.preferences setValue:@YES
                                         forKey:@"developerExtrasEnabled"];
      } @catch (NSException* exception) {
        (void)exception;
      }
    }

    ChupaSchemeHandler* scheme_handler =
        [[ChupaSchemeHandler alloc] initWithState:std::weak_ptr<MacState>(impl_->state)
                                           assets:state.assets];
    state.scheme_handler = scheme_handler;
    [web_configuration setURLSchemeHandler:scheme_handler forURLScheme:@"chupa"];

    WKUserContentController* content_controller =
        [[WKUserContentController alloc] init];
    ChupaScriptMessageHandler* script_handler =
        [[ChupaScriptMessageHandler alloc]
            initWithState:std::weak_ptr<MacState>(impl_->state)];
    state.script_handler = script_handler;
    [content_controller addScriptMessageHandler:script_handler name:@"chupa"];

    WKUserScript* shim = [[WKUserScript alloc]
        initWithSource:to_nsstring(IpcRouter::shim_script())
         injectionTime:WKUserScriptInjectionTimeAtDocumentStart
      forMainFrameOnly:NO];
    [content_controller addUserScript:shim];
    web_configuration.userContentController = content_controller;

    WKWebView* webview = [[WKWebView alloc] initWithFrame:frame
                                            configuration:web_configuration];
    if (webview == nil) {
      throw std::runtime_error("chupa: failed to create the WKWebView");
    }
    webview.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    state.webview = webview;
    if (state.devtools) {
      if (@available(macOS 13.3, *)) {
        webview.inspectable = YES;
      }
    }
    window.contentView = webview;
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
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window setTitle:to_nsstring(title)];
  }
}

void Window::set_size(int width, int height) {
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window
        setContentSize:NSMakeSize(std::max(1, width), std::max(1, height))];
  }
}

void Window::set_min_size(int width, int height) {
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window setContentMinSize:NSMakeSize(std::max(0, width),
                                                       std::max(0, height))];
  }
}

void Window::set_resizable(bool resizable) {
  if (!impl_->state || impl_->state->window == nil) {
    return;
  }
  impl_->state->resizable = resizable;
  NSWindowStyleMask mask = impl_->state->window.styleMask;
  if (resizable) {
    mask |= NSWindowStyleMaskResizable;
  } else {
    mask &= ~NSWindowStyleMaskResizable;
  }
  [impl_->state->window setStyleMask:mask];
}

void Window::set_decorations(bool decorated) {
  if (!impl_->state || impl_->state->window == nil) {
    return;
  }
  impl_->state->decorations = decorated;
  NSWindowStyleMask mask = 0;
  if (decorated) {
    mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
            NSWindowStyleMaskMiniaturizable;
  }
  if (impl_->state->resizable) {
    mask |= NSWindowStyleMaskResizable;
  }
  [impl_->state->window setStyleMask:mask];
  if (impl_->state->webview != nil) {
    impl_->state->window.contentView = impl_->state->webview;
  }
}

void Window::minimize() {
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window miniaturize:nil];
  }
}

void Window::maximize() {
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window zoom:nil];
  }
}

void Window::center() {
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window center];
  }
}

void Window::open_devtools() {
  if (impl_->state) {
    impl_->state->open_devtools();
  }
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
  if (impl_->state && impl_->state->window != nil) {
    [impl_->state->window makeKeyAndOrderFront:nil];
  }
}

void Window::close() {
  if (!impl_->state) {
    return;
  }
  if (impl_->state->window != nil) {
    [impl_->state->window close];
  }
  impl_->state->request_quit();
}

void Window::run() {
  if (!impl_->state || impl_->state->quit_requested.load(std::memory_order_acquire)) {
    return;
  }

  impl_->state->running.store(true, std::memory_order_release);
  @autoreleasepool {
    [NSApp run];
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
