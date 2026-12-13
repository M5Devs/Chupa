#include <chupa/app.hpp>

#include <cstdio>
#include <exception>

int main() {
  try {
    chupa::AppConfig config;
    config.title = "Chupa window controls";
    config.width = 640;
    config.height = 480;
    config.resizable = false;
    config.decorations = false;
    config.devtools = true;
    config.min_width = 320;
    config.min_height = 240;

    chupa::App app(config);
    chupa::Window& window = app.window();

    window.set_title("Chupa window controls updated");
    window.set_size(700, 520);
    window.set_min_size(360, 260);
    window.set_resizable(true);
    window.set_decorations(true);
    window.show();
    window.center();
    window.minimize();
    window.maximize();
    window.open_devtools();
    window.close();

    std::printf("PASS: window controls and developer tools exercised\n");
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
