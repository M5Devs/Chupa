cmake_minimum_required(VERSION 3.20)
project(Chupa VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(CHUPA_WERROR "Treat compiler warnings as errors" OFF)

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

set(CHUPA_WARNING_FLAGS "")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  list(APPEND CHUPA_WARNING_FLAGS -Wall -Wextra)
  if(CHUPA_WERROR)
    list(APPEND CHUPA_WARNING_FLAGS -Werror)
  endif()
endif()

add_library(chupa_core STATIC src/platform/linux/webview_linux.cpp)
add_library(chupa::core ALIAS chupa_core)
target_compile_features(chupa_core PUBLIC cxx_std_20)
target_include_directories(chupa_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_link_libraries(chupa_core PUBLIC PkgConfig::GTK3 PkgConfig::WEBKIT2GTK)
target_compile_options(chupa_core PRIVATE ${CHUPA_WARNING_FLAGS})

include(CTest)
if(BUILD_TESTING)
  add_executable(chupa_header_check tests/header_check.cpp)
  target_compile_features(chupa_header_check PRIVATE cxx_std_20)
  target_include_directories(chupa_header_check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_compile_options(chupa_header_check PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_header_self_contained COMMAND chupa_header_check)

  add_executable(chupa_smoke_test tests/smoke_test.cpp)
  target_compile_features(chupa_smoke_test PRIVATE cxx_std_20)
  target_link_libraries(chupa_smoke_test PRIVATE chupa::core)
  target_compile_options(chupa_smoke_test PRIVATE ${CHUPA_WARNING_FLAGS})
  add_test(NAME chupa_smoke_test COMMAND chupa_smoke_test)
  set_tests_properties(chupa_smoke_test PROPERTIES
    TIMEOUT 60
    ENVIRONMENT "WEBKIT_DISABLE_COMPOSITING_MODE=1;WEBKIT_DISABLE_DMABUF_RENDERER=1;WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1;LIBGL_ALWAYS_SOFTWARE=1;GDK_BACKEND=x11;NO_AT_BRIDGE=1")
endif()

install(TARGETS chupa_core ARCHIVE DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
