// Compiles with only the public header on the include path. If app.hpp leaked
// any GTK/WebKit header this translation unit would fail to build.
#include <chupa/app.hpp>
#include <chupa/plugin.hpp>
#include <chupa/plugins.hpp>

#include <type_traits>

static_assert(std::has_virtual_destructor_v<chupa::Plugin>);
static_assert(!std::is_copy_constructible_v<chupa::plugins::SingleInstanceGuard>);
static_assert(!std::is_move_constructible_v<chupa::plugins::SingleInstanceGuard>);

static_assert(!std::is_copy_constructible_v<chupa::Window>);
static_assert(!std::is_copy_assignable_v<chupa::Window>);
static_assert(!std::is_move_constructible_v<chupa::Window>);
static_assert(!std::is_move_assignable_v<chupa::Window>);

static_assert(!std::is_copy_constructible_v<chupa::App>);
static_assert(!std::is_copy_assignable_v<chupa::App>);
static_assert(!std::is_move_constructible_v<chupa::App>);
static_assert(!std::is_move_assignable_v<chupa::App>);

static_assert(std::is_same_v<decltype(&chupa::Window::set_html),
                             void (chupa::Window::*)(std::string_view)>);
static_assert(std::is_same_v<decltype(&chupa::Window::navigate),
                             void (chupa::Window::*)(std::string_view)>);
static_assert(std::is_same_v<decltype(&chupa::Window::eval_js),
                             void (chupa::Window::*)(std::string_view)>);
static_assert(std::is_same_v<decltype(&chupa::Window::on_message),
                             void (chupa::Window::*)(
                                 std::function<void(std::string_view)>)>);
static_assert(std::is_same_v<decltype(&chupa::Window::set_title),
                             void (chupa::Window::*)(std::string_view)>);
static_assert(std::is_same_v<decltype(&chupa::Window::set_size),
                             void (chupa::Window::*)(int, int)>);
static_assert(std::is_same_v<decltype(&chupa::Window::set_min_size),
                             void (chupa::Window::*)(int, int)>);
static_assert(std::is_same_v<decltype(&chupa::Window::set_resizable),
                             void (chupa::Window::*)(bool)>);
static_assert(std::is_same_v<decltype(&chupa::Window::set_decorations),
                             void (chupa::Window::*)(bool)>);
static_assert(std::is_same_v<decltype(&chupa::Window::minimize), void (chupa::Window::*)()>);
static_assert(std::is_same_v<decltype(&chupa::Window::maximize), void (chupa::Window::*)()>);
static_assert(std::is_same_v<decltype(&chupa::Window::center), void (chupa::Window::*)()>);
static_assert(std::is_same_v<decltype(&chupa::Window::open_devtools),
                             void (chupa::Window::*)()>);

static_assert(std::is_same_v<decltype(chupa::AppConfig::resizable), bool>);
static_assert(std::is_same_v<decltype(chupa::AppConfig::decorations), bool>);
static_assert(std::is_same_v<decltype(chupa::AppConfig::devtools), bool>);
static_assert(std::is_same_v<decltype(chupa::AppConfig::min_width), int>);
static_assert(std::is_same_v<decltype(chupa::AppConfig::min_height), int>);

int main() { return 0; }
