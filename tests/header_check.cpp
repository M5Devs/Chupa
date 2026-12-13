// Compiles with only the public header on the include path. If app.hpp leaked
// any GTK/WebKit header this translation unit would fail to build.
#include <chupa/app.hpp>

#include <type_traits>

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

int main() { return 0; }
