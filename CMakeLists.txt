cmake_minimum_required(VERSION 3.20)
project(Chupa VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
  enable_language(OBJCXX)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(CHUPA_WERROR "Treat compiler warnings as errors" OFF)
set(CHUPA_PACKER_EXECUTABLE "" CACHE FILEPATH
    "Host chupa_packer executable used when cross-compiling")
set(CHUPA_ASSETS_CPP "" CACHE FILEPATH
    "Pre-generated chupa_assets.cpp for cross-compilation")
set(CHUPA_ASSETS_HPP "" CACHE FILEPATH
    "Pre-generated chupa_assets.hpp for cross-compilation")

set(CHUPA_WARNING_FLAGS "")
if(MSVC)
  list(APPEND CHUPA_WARNING_FLAGS /W4)
  if(CHUPA_WERROR)
    list(APPEND CHUPA_WARNING_FLAGS /WX)
  endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  list(APPEND CHUPA_WARNING_FLAGS -Wall -Wextra)
  if(CHUPA_WERROR)
    list(APPEND CHUPA_WARNING_FLAGS -Werror)
  endif()
endif()

find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
  message(STATUS "Chupa: nlohmann_json not found; fetching v3.11.3")
  include(FetchContent)
  FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(nlohmann_json)
endif()

set(CHUPA_PLATFORM_SOURCES)
set(CHUPA_PLATFORM_LIBRARIES)
set(CHUPA_PLATFORM_INCLUDE_DIRS)
set(CHUPA_TEST_ENV "")

if(ANDROID)
  find_package(Threads REQUIRED)
  list(APPEND CHUPA_PLATFORM_SOURCES
    src/platform/android/webview_android.cpp
    src/plugins/dialog_android.cpp
    src/plugins/clipboard_android.cpp)
  list(APPEND CHUPA_PLATFORM_LIBRARIES Threads::Threads log android)
elseif(WIN32)
  set(CHUPA_WEBVIEW2_VERSION "1.0.4370.26" CACHE STRING
      "Microsoft.Web.WebView2 NuGet package version")
  set(CHUPA_WEBVIEW2_ROOT "${CMAKE_BINARY_DIR}/_deps/webview2")
  set(CHUPA_WEBVIEW2_HEADER "${CHUPA_WEBVIEW2_ROOT}/build/native/include/WebView2.h")

  if(NOT EXISTS "${CHUPA_WEBVIEW2_HEADER}")
    set(CHUPA_WEBVIEW2_ARCHIVE "${CMAKE_BINARY_DIR}/_deps/webview2.nupkg")
    message(STATUS "Chupa: downloading Microsoft.Web.WebView2 ${CHUPA_WEBVIEW2_VERSION}")
    file(DOWNLOAD
      "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${CHUPA_WEBVIEW2_VERSION}"
      "${CHUPA_WEBVIEW2_ARCHIVE}"
      SHOW_PROGRESS
      TLS_VERIFY ON
      STATUS CHUPA_WEBVIEW2_DOWNLOAD_STATUS)
    list(GET CHUPA_WEBVIEW2_DOWNLOAD_STATUS 0 CHUPA_WEBVIEW2_DOWNLOAD_CODE)
    if(NOT CHUPA_WEBVIEW2_DOWNLOAD_CODE EQUAL 0)
      list(GET CHUPA_WEBVIEW2_DOWNLOAD_STATUS 1 CHUPA_WEBVIEW2_DOWNLOAD_ERROR)
      message(FATAL_ERROR "Chupa: failed to download WebView2: ${CHUPA_WEBVIEW2_DOWNLOAD_ERROR}")
    endif()

    file(MAKE_DIRECTORY "${CHUPA_WEBVIEW2_ROOT}")
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -E tar xf "${CHUPA_WEBVIEW2_ARCHIVE}"
      WORKING_DIRECTORY "${CHUPA_WEBVIEW2_ROOT}"
      RESULT_VARIABLE CHUPA_WEBVIEW2_EXTRACT_RESULT)
    if(NOT CHUPA_WEBVIEW2_EXTRACT_RESULT EQUAL 0)
      message(FATAL_ERROR "Chupa: failed to extract the WebView2 NuGet package")
    endif()
  endif()

  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
      set(CHUPA_WEBVIEW2_ARCH "arm64")
    else()
      set(CHUPA_WEBVIEW2_ARCH "x64")
    endif()
  else()
    set(CHUPA_WEBVIEW2_ARCH "x86")
  endif()

  set(CHUPA_WEBVIEW2_LOADER
      "${CHUPA_WEBVIEW2_ROOT}/build/native/${CHUPA_WEBVIEW2_ARCH}/WebView2LoaderStatic.lib")
  if(NOT EXISTS "${CHUPA_WEBVIEW2_LOADER}")
    message(FATAL_ERROR "Chupa: WebView2LoaderStatic.lib not found at ${CHUPA_WEBVIEW2_LOADER}")
  endif()

  add_library(chupa_webview2_loader STATIC IMPORTED)
  set_target_properties(chupa_webview2_loader PROPERTIES
    IMPORTED_LOCATION "${CHUPA_WEBVIEW2_LOADER}")

  list(APPEND CHUPA_PLATFORM_SOURCES
    src/platform/windows/webview_windows.cpp
    src/plugins/dialog_windows.cpp
    src/plugins/clipboard_windows.cpp)
  list(APPEND CHUPA_PLATFORM_LIBRARIES
    chupa_webview2_loader user32 ole32 uuid shell32 shlwapi advapi32 version)
  list(APPEND CHUPA_PLATFORM_INCLUDE_DIRS
    "${CHUPA_WEBVIEW2_ROOT}/build/native/include")
elseif(APPLE)
  find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
  find_library(WEBKIT_FRAMEWORK WebKit REQUIRED)

  list(APPEND CHUPA_PLATFORM_SOURCES
    src/platform/macos/webview_macos.mm
    src/plugins/dialog_macos.mm
    src/plugins/clipboard_macos.mm)
  list(APPEND CHUPA_PLATFORM_LIBRARIES ${COCOA_FRAMEWORK} ${WEBKIT_FRAMEWORK})
  set_source_files_properties(
    src/platform/macos/webview_macos.mm
    src/plugins/dialog_macos.mm
    src/plugins/clipboard_macos.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)

  pkg_check_modules(WEBKIT2GTK IMPORTED_TARGET webkit2gtk-4.1)
  if(WEBKIT2GTK_FOUND)
    set(CHUPA_WEBKIT_PACKAGE "webkit2gtk-4.1")
  else()
    pkg_check_modules(WEBKIT2GTK REQUIRED IMPORTED_TARGET webkit2gtk-4.0)
    set(CHUPA_WEBKIT_PACKAGE "webkit2gtk-4.0")
  endif()
  message(STATUS "Chupa: using ${CHUPA_WEBKIT_PACKAGE} ${WEBKIT2GTK_VERSION}")

  list(APPEND CHUPA_PLATFORM_SOURCES
    src/platform/linux/webview_linux.cpp
    src/plugins/dialog_linux.cpp
    src/plugins/clipboard_linux.cpp)
  list(APPEND CHUPA_PLATFORM_LIBRARIES PkgConfig::GTK3 PkgConfig::WEBKIT2GTK)
  set(CHUPA_TEST_ENV
    "WEBKIT_DISABLE_COMPOSITING_MODE=1;WEBKIT_DISABLE_DMABUF_RENDERER=1;WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1;LIBGL_ALWAYS_SOFTWARE=1;GDK_BACKEND=x11;NO_AT_BRIDGE=1")
endif()

add_library(chupa_core STATIC
  src/assets.cpp
  src/ipc/router.cpp
  src/plugin.cpp
  src/plugins/dialog_plugin.cpp
  src/plugins/clipboard_plugin.cpp
  src/plugins/single_instance_plugin.cpp
  src/plugins/single_instance.cpp
  ${CHUPA_PLATFORM_SOURCES})
add_library(chupa::core ALIAS chupa_core)
target_compile_features(chupa_core PUBLIC cxx_std_20)
target_include_directories(chupa_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_link_libraries(chupa_core PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(chupa_core PRIVATE ${CHUPA_PLATFORM_LIBRARIES})
if(CHUPA_PLATFORM_INCLUDE_DIRS)
  target_include_directories(chupa_core PRIVATE ${CHUPA_PLATFORM_INCLUDE_DIRS})
endif()
target_compile_options(chupa_core PRIVATE ${CHUPA_WARNING_FLAGS})

if(APPLE)
  set_property(TARGET chupa_core PROPERTY OBJCXX_STANDARD 20)
  set_property(TARGET chupa_core PROPERTY OBJCXX_STANDARD_REQUIRED ON)
endif()

if(WIN32)
  target_compile_definitions(chupa_core PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(ANDROID)
  target_compile_definitions(chupa_core PRIVATE CHUPA_ANDROID=1)
endif()

if(NOT CMAKE_CROSSCOMPILING)
  add_executable(chupa_packer tools/chupa_packer.cpp)
  target_compile_features(chupa_packer PRIVATE cxx_std_20)
  target_compile_options(chupa_packer PRIVATE ${CHUPA_WARNING_FLAGS})

  add_executable(chupa tools/chupa_cli.cpp tools/process.cpp)
  target_compile_features(chupa PRIVATE cxx_std_20)
  target_link_libraries(chupa PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(chupa PRIVATE ${CHUPA_WARNING_FLAGS})
elseif(CHUPA_PACKER_EXECUTABLE)
  if(NOT EXISTS "${CHUPA_PACKER_EXECUTABLE}")
    message(FATAL_ERROR
      "CHUPA_PACKER_EXECUTABLE does not exist: ${CHUPA_PACKER_EXECUTABLE}")
  endif()
  add_executable(chupa_packer IMPORTED GLOBAL)
  set_target_properties(chupa_packer PROPERTIES
    IMPORTED_LOCATION "${CHUPA_PACKER_EXECUTABLE}")
endif()

include(cmake/ChupaAssets.cmake)

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  add_executable(chupa_header_check tests/header_check.cpp)
  target_compile_features(chupa_header_check PRIVATE cxx_std_20)
  target_include_directories(chupa_header_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(chupa_header_check PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(chupa_header_check PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_header_self_contained COMMAND chupa_header_check)

  add_executable(chupa_smoke_test tests/smoke_test.cpp)
  target_compile_features(chupa_smoke_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_smoke_test PRIVATE chupa::core)
  target_compile_options(chupa_smoke_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_smoke_test COMMAND chupa_smoke_test)

  add_executable(chupa_ipc_test tests/ipc_test.cpp)
  target_compile_features(chupa_ipc_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_ipc_test PRIVATE chupa::core)
  target_compile_options(chupa_ipc_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_ipc_test COMMAND chupa_ipc_test)

  add_executable(chupa_ipc_v2_test tests/ipc_v2_test.cpp)
  target_compile_features(chupa_ipc_v2_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_ipc_v2_test PRIVATE chupa::core)
  target_compile_options(chupa_ipc_v2_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_ipc_v2_test COMMAND chupa_ipc_v2_test)

  add_executable(chupa_plugins_test tests/plugins_test.cpp)
  target_compile_features(chupa_plugins_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_plugins_test PRIVATE chupa::core)
  target_compile_options(chupa_plugins_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_plugins_test COMMAND chupa_plugins_test)

  add_executable(chupa_assets_test tests/assets_test.cpp)
  target_compile_features(chupa_assets_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_assets_test PRIVATE chupa::core)
  target_compile_options(chupa_assets_test PRIVATE ${CHUPA_WARNING_FLAGS})
  chupa_embed_assets(TARGET chupa_assets_test DIR tests/fixtures/web NAMESPACE test_assets)
  add_test(NAME chupa_assets_test COMMAND chupa_assets_test)

  add_executable(chupa_window_test tests/window_test.cpp)
  target_compile_features(chupa_window_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_window_test PRIVATE chupa::core)
  target_compile_options(chupa_window_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_window_test COMMAND chupa_window_test)

  add_executable(chupa_cli_test tests/cli_test.cpp tools/process.cpp)
  target_compile_features(chupa_cli_test PRIVATE cxx_std_20)
  target_include_directories(chupa_cli_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools)
  target_link_libraries(chupa_cli_test PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(chupa_cli_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_cli_test
    COMMAND chupa_cli_test $<TARGET_FILE:chupa> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(chupa_cli_test PROPERTIES TIMEOUT 600)
  if(CHUPA_TEST_ENV)
    set_tests_properties(chupa_cli_test PROPERTIES
      ENVIRONMENT "${CHUPA_TEST_ENV}")
  endif()

  set(CHUPA_GUI_TESTS
    chupa_smoke_test chupa_ipc_test chupa_ipc_v2_test chupa_plugins_test
    chupa_assets_test chupa_window_test)
  set_tests_properties(${CHUPA_GUI_TESTS} PROPERTIES TIMEOUT 60)
  if(CHUPA_TEST_ENV)
    set_tests_properties(${CHUPA_GUI_TESTS} PROPERTIES
      ENVIRONMENT "${CHUPA_TEST_ENV}")
  endif()
endif()

install(TARGETS chupa_core ARCHIVE DESTINATION lib)
if(TARGET chupa)
  install(TARGETS chupa RUNTIME DESTINATION bin)
endif()
if(TARGET chupa_packer)
  get_target_property(CHUPA_PACKER_IMPORTED chupa_packer IMPORTED)
  if(NOT CHUPA_PACKER_IMPORTED)
    install(TARGETS chupa_packer RUNTIME DESTINATION bin)
  endif()
endif()
install(DIRECTORY include/ DESTINATION include)
