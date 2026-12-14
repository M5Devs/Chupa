#include <chupa/app.hpp>
#include <chupa/assets.hpp>
#include <chupa/ipc.hpp>

#include <jni.h>
#include <android/log.h>

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// The generated Android app defines this entry point. Keeping the reference
// weak lets chupa_core build for apps that only use the Java host directly.
extern "C" int chupa_android_main(int argc, char** argv) __attribute__((weak));

namespace chupa {
namespace {

constexpr const char* kLogTag = "Chupa";

void log_error(const char* message) {
  __android_log_print(ANDROID_LOG_ERROR, kLogTag, "%s", message);
}

void clear_exception(JNIEnv* env) {
  if (env != nullptr && env->ExceptionCheck()) {
    env->ExceptionClear();
  }
}

class ScopedEnv {
 public:
  explicit ScopedEnv(JavaVM* vm) : vm_(vm) {
    if (vm_ == nullptr) {
      return;
    }
    const jint status = vm_->GetEnv(reinterpret_cast<void**>(&env_), JNI_VERSION_1_6);
    if (status == JNI_EDETACHED) {
      if (vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
        attached_ = true;
      } else {
        env_ = nullptr;
      }
    } else if (status != JNI_OK) {
      env_ = nullptr;
    }
  }

  ~ScopedEnv() {
    if (attached_ && vm_ != nullptr) {
      vm_->DetachCurrentThread();
    }
  }

  ScopedEnv(const ScopedEnv&) = delete;
  ScopedEnv& operator=(const ScopedEnv&) = delete;

  JNIEnv* get() const { return env_; }
  explicit operator bool() const { return env_ != nullptr; }

 private:
  JavaVM* vm_ = nullptr;
  JNIEnv* env_ = nullptr;
  bool attached_ = false;
};

std::string from_jstring(JNIEnv* env, jstring value) {
  if (env == nullptr || value == nullptr) {
    return {};
  }
  const char* chars = env->GetStringUTFChars(value, nullptr);
  if (chars == nullptr) {
    clear_exception(env);
    return {};
  }
  std::string result(chars);
  env->ReleaseStringUTFChars(value, chars);
  return result;
}

jstring to_jstring(JNIEnv* env, std::string_view value) {
  if (env == nullptr) {
    return nullptr;
  }
  const std::string owned(value);
  jstring result = env->NewStringUTF(owned.c_str());
  clear_exception(env);
  return result;
}

void call_void_v(JNIEnv* env, jobject object, const char* name, const char* signature,
                 va_list args) {
  if (env == nullptr || object == nullptr) {
    return;
  }
  jclass cls = env->GetObjectClass(object);
  if (cls == nullptr) {
    clear_exception(env);
    return;
  }
  jmethodID method = env->GetMethodID(cls, name, signature);
  if (method != nullptr) {
    env->CallVoidMethodV(object, method, args);
  }
  env->DeleteLocalRef(cls);
  clear_exception(env);
}

void call_void(JNIEnv* env, jobject object, const char* name, const char* signature, ...) {
  va_list args;
  va_start(args, signature);
  call_void_v(env, object, name, signature, args);
  va_end(args);
}

JavaVM* g_vm = nullptr;
jobject g_pending_activity = nullptr;
jobject g_pending_webview = nullptr;
std::mutex g_mutex;
std::atomic<bool> g_entry_started{false};

struct AndroidState;

}  // namespace

namespace {

struct AndroidState {
  AppConfig config;
  std::shared_ptr<AssetBundle> assets = std::make_shared<AssetBundle>();
  IpcRouter ipc;
  std::function<void(std::string_view)> message_callback;

  mutable std::mutex mutex;
  jobject activity = nullptr;
  jobject webview = nullptr;

  std::mutex run_mutex;
  std::condition_variable run_cv;
  bool quit_requested = false;
  bool running = false;

  AndroidState() = default;

  ~AndroidState() {
    if (g_vm != nullptr) {
      ScopedEnv env(g_vm);
      release_refs(env.get());
    }
  }

  AndroidState(const AndroidState&) = delete;
  AndroidState& operator=(const AndroidState&) = delete;

  jobject copy_activity(JNIEnv* env) {
    std::lock_guard<std::mutex> lock(mutex);
    return activity != nullptr && env != nullptr ? env->NewGlobalRef(activity) : nullptr;
  }

  void replace_refs_owned(JNIEnv* env, jobject new_activity, jobject new_webview) {
    std::lock_guard<std::mutex> lock(mutex);
    if (env != nullptr) {
      if (activity != nullptr) {
        env->DeleteGlobalRef(activity);
      }
      if (webview != nullptr) {
        env->DeleteGlobalRef(webview);
      }
    }
    activity = new_activity;
    webview = new_webview;
  }

  void release_refs(JNIEnv* env) {
    std::lock_guard<std::mutex> lock(mutex);
    if (env != nullptr) {
      if (activity != nullptr) {
        env->DeleteGlobalRef(activity);
      }
      if (webview != nullptr) {
        env->DeleteGlobalRef(webview);
      }
    }
    activity = nullptr;
    webview = nullptr;
  }

  void set_message_callback(std::function<void(std::string_view)> callback) {
    std::lock_guard<std::mutex> lock(mutex);
    message_callback = std::move(callback);
  }

  std::function<void(std::string_view)> copy_message_callback() {
    std::lock_guard<std::mutex> lock(mutex);
    return message_callback;
  }

  void replace_assets(AssetBundle bundle) {
    std::lock_guard<std::mutex> lock(mutex);
    *assets = std::move(bundle);
  }

  void add_text_asset(std::string path, std::string text, std::string_view mime) {
    std::lock_guard<std::mutex> lock(mutex);
    assets->add_text(std::move(path), std::move(text), mime);
  }

  void add_span_asset(std::string path, std::span<const std::uint8_t> data,
                      std::string_view mime) {
    std::lock_guard<std::mutex> lock(mutex);
    assets->add(std::move(path), data, mime);
  }

  void add_bytes_asset(std::string path, std::vector<std::uint8_t> data,
                       std::string_view mime) {
    std::lock_guard<std::mutex> lock(mutex);
    assets->add_bytes(std::move(path), std::move(data), mime);
  }

  bool resolve_asset(std::string_view url, std::string& mime,
                     std::vector<std::uint8_t>& bytes) {
    std::lock_guard<std::mutex> lock(mutex);
    const Asset* asset = assets->find(url);
    if (asset == nullptr) {
      return false;
    }
    mime = asset->mime_type.empty() ? std::string("application/octet-stream")
                                    : std::string(asset->mime_type);
    bytes.assign(asset->data.begin(), asset->data.end());
    return true;
  }

  void set_title(std::string_view title) {
    if (g_vm == nullptr) {
      return;
    }
    ScopedEnv env(g_vm);
    if (!env) {
      return;
    }
    jobject target = copy_activity(env.get());
    if (target == nullptr) {
      return;
    }
    jstring text = to_jstring(env.get(), title);
    if (text != nullptr) {
      call_void(env.get(), target, "chupaSetTitle", "(Ljava/lang/String;)V", text);
      env.get()->DeleteLocalRef(text);
    }
    env.get()->DeleteGlobalRef(target);
  }

  void set_html(std::string_view html) { call_with_string("chupaLoadHtml", html); }

  void navigate(std::string_view url) { call_with_string("chupaNavigate", url); }

  void eval_js(std::string_view script) { call_with_string("chupaEval", script); }

  void call_with_string(const char* method, std::string_view value) {
    if (g_vm == nullptr) {
      return;
    }
    ScopedEnv env(g_vm);
    if (!env) {
      return;
    }
    jobject target = copy_activity(env.get());
    if (target == nullptr) {
      return;
    }
    jstring text = to_jstring(env.get(), value);
    if (text != nullptr) {
      call_void(env.get(), target, method, "(Ljava/lang/String;)V", text);
      env.get()->DeleteLocalRef(text);
    }
    env.get()->DeleteGlobalRef(target);
  }

  void open_devtools(bool enabled) {
    if (g_vm == nullptr) {
      return;
    }
    ScopedEnv env(g_vm);
    if (!env) {
      return;
    }
    jobject target = copy_activity(env.get());
    if (target == nullptr) {
      return;
    }
    call_void(env.get(), target, "chupaOpenDevTools", "(Z)V",
              enabled ? JNI_TRUE : JNI_FALSE);
    env.get()->DeleteGlobalRef(target);
  }

  void show() {
    if (g_vm == nullptr) {
      return;
    }
    ScopedEnv env(g_vm);
    if (!env) {
      return;
    }
    jobject target = copy_activity(env.get());
    if (target != nullptr) {
      call_void(env.get(), target, "chupaShow", "()V");
      env.get()->DeleteGlobalRef(target);
    }
  }

  void close() {
    quit();
    if (g_vm == nullptr) {
      return;
    }
    ScopedEnv env(g_vm);
    if (!env) {
      return;
    }
    jobject target = copy_activity(env.get());
    if (target != nullptr) {
      call_void(env.get(), target, "chupaClose", "()V");
      env.get()->DeleteGlobalRef(target);
    }
  }

  void quit() {
    {
      std::lock_guard<std::mutex> lock(run_mutex);
      quit_requested = true;
    }
    run_cv.notify_all();
  }

  void run() {
    std::unique_lock<std::mutex> lock(run_mutex);
    if (quit_requested) {
      return;
    }
    running = true;
    run_cv.wait(lock, [this] { return quit_requested; });
    running = false;
  }
};

std::shared_ptr<AndroidState> g_active;

std::shared_ptr<AndroidState> active_state() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_active;
}

void release_pending(JNIEnv* env) {
  if (env != nullptr) {
    if (g_pending_activity != nullptr) {
      env->DeleteGlobalRef(g_pending_activity);
    }
    if (g_pending_webview != nullptr) {
      env->DeleteGlobalRef(g_pending_webview);
    }
  }
  g_pending_activity = nullptr;
  g_pending_webview = nullptr;
}

}  // namespace

struct Window::Impl {
  std::shared_ptr<AndroidState> state;
};

Window::Window(AppConfig config) : impl_(std::make_unique<Impl>()) {
  impl_->state = std::make_shared<AndroidState>();
  impl_->state->config = std::move(config);

  std::weak_ptr<AndroidState> weak = impl_->state;
  impl_->state->ipc.set_sender([weak](std::string_view script) {
    if (auto state = weak.lock()) {
      state->eval_js(script);
    }
  });

  ScopedEnv env(g_vm);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_pending_activity != nullptr) {
      impl_->state->replace_refs_owned(env.get(), g_pending_activity, g_pending_webview);
      g_pending_activity = nullptr;
      g_pending_webview = nullptr;
    }
    g_active = impl_->state;
  }

  impl_->state->set_title(impl_->state->config.title);
  impl_->state->open_devtools(impl_->state->config.devtools);
}

Window::~Window() {
  if (!impl_ || !impl_->state) {
    return;
  }
  auto state = impl_->state;
  state->quit();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_active == state) {
      g_active.reset();
    }
  }
}

void Window::set_html(std::string_view html) { impl_->state->set_html(html); }

void Window::navigate(std::string_view url) { impl_->state->navigate(url); }

void Window::eval_js(std::string_view script) { impl_->state->eval_js(script); }

void Window::on_message(std::function<void(std::string_view)> cb) {
  impl_->state->set_message_callback(std::move(cb));
}

void Window::set_title(std::string_view title) { impl_->state->set_title(title); }

void Window::set_size(int, int) {}

void Window::set_min_size(int, int) {}

void Window::set_resizable(bool) {}

void Window::set_decorations(bool) {}

void Window::minimize() {}

void Window::maximize() {}

void Window::center() {}

void Window::open_devtools() { impl_->state->open_devtools(true); }

void Window::set_assets(AssetBundle bundle) {
  impl_->state->replace_assets(std::move(bundle));
}

void Window::register_asset(std::string path, std::string text,
                            std::string_view mime_type) {
  impl_->state->add_text_asset(std::move(path), std::move(text), mime_type);
}

void Window::register_asset(std::string path, std::span<const std::uint8_t> data,
                            std::string_view mime_type) {
  impl_->state->add_span_asset(std::move(path), data, mime_type);
}

void Window::register_asset(std::string path, std::vector<std::uint8_t> data,
                            std::string_view mime_type) {
  impl_->state->add_bytes_asset(std::move(path), std::move(data), mime_type);
}

void Window::show() { impl_->state->show(); }

void Window::close() { impl_->state->close(); }

void Window::run() { impl_->state->run(); }

void Window::quit() { impl_->state->quit(); }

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

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_chupa_ChupaActivity_nativeInit(JNIEnv* env, jobject, jobject activity,
                                        jobject webview) {
  if (env == nullptr || activity == nullptr || webview == nullptr) {
    return;
  }
  JavaVM* vm = nullptr;
  if (env->GetJavaVM(&vm) != JNI_OK || vm == nullptr) {
    return;
  }
  g_vm = vm;

  jobject new_activity = env->NewGlobalRef(activity);
  jobject new_webview = env->NewGlobalRef(webview);
  if (new_activity == nullptr || new_webview == nullptr) {
    if (new_activity != nullptr) {
      env->DeleteGlobalRef(new_activity);
    }
    if (new_webview != nullptr) {
      env->DeleteGlobalRef(new_webview);
    }
    return;
  }

  auto state = active_state();
  if (state) {
    state->replace_refs_owned(env, new_activity, new_webview);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      release_pending(env);
    }
    state->set_title(state->config.title);
    state->open_devtools(state->config.devtools);
  } else {
    std::lock_guard<std::mutex> lock(g_mutex);
    release_pending(env);
    g_pending_activity = new_activity;
    g_pending_webview = new_webview;
  }

  jstring shim = to_jstring(env, IpcRouter::shim_script());
  if (shim != nullptr) {
    call_void(env, activity, "chupaSetShim", "(Ljava/lang/String;)V", shim);
    env->DeleteLocalRef(shim);
  }

  if (chupa_android_main != nullptr && !g_entry_started.exchange(true)) {
    try {
      std::thread([] { (void)chupa_android_main(0, nullptr); }).detach();
    } catch (...) {
      log_error("failed to start the Android app entry thread");
    }
  }
}

extern "C" JNIEXPORT void JNICALL
Java_dev_chupa_ChupaActivity_nativeOnMessage(JNIEnv* env, jobject, jstring message,
                                              jstring origin) {
  if (env == nullptr || message == nullptr) {
    return;
  }
  auto state = active_state();
  if (!state) {
    return;
  }
  const std::string text = from_jstring(env, message);
  const std::string page_origin = origin != nullptr ? from_jstring(env, origin) : "about:blank";
  auto callback = state->copy_message_callback();
  state->ipc.handle_message(text, page_origin);
  if (callback) {
    callback(text);
  }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_dev_chupa_ChupaActivity_nativeResolveAsset(JNIEnv* env, jobject, jstring url) {
  if (env == nullptr || url == nullptr) {
    return nullptr;
  }
  auto state = active_state();
  if (!state) {
    return nullptr;
  }

  std::string mime;
  std::vector<std::uint8_t> bytes;
  if (!state->resolve_asset(from_jstring(env, url), mime, bytes)) {
    return nullptr;
  }

  jclass object_class = env->FindClass("java/lang/Object");
  if (object_class == nullptr) {
    clear_exception(env);
    return nullptr;
  }
  jobjectArray result = env->NewObjectArray(2, object_class, nullptr);
  env->DeleteLocalRef(object_class);
  if (result == nullptr) {
    clear_exception(env);
    return nullptr;
  }

  jstring mime_string = to_jstring(env, mime);
  jbyteArray data = env->NewByteArray(static_cast<jsize>(bytes.size()));
  if (mime_string == nullptr || data == nullptr) {
    if (mime_string != nullptr) {
      env->DeleteLocalRef(mime_string);
    }
    if (data != nullptr) {
      env->DeleteLocalRef(data);
    }
    env->DeleteLocalRef(result);
    clear_exception(env);
    return nullptr;
  }
  if (!bytes.empty()) {
    env->SetByteArrayRegion(data, 0, static_cast<jsize>(bytes.size()),
                            reinterpret_cast<const jbyte*>(bytes.data()));
  }
  env->SetObjectArrayElement(result, 0, mime_string);
  env->SetObjectArrayElement(result, 1, data);
  env->DeleteLocalRef(mime_string);
  env->DeleteLocalRef(data);
  clear_exception(env);
  return result;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_chupa_ChupaActivity_nativeDestroy(JNIEnv* env, jobject) {
  std::shared_ptr<AndroidState> state;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    state = g_active;
    g_active.reset();
    release_pending(env);
  }
  if (state) {
    state->quit();
    state->release_refs(env);
  }
}

}  // namespace chupa
