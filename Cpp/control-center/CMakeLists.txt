cmake_minimum_required(VERSION 3.25)
project(dotisle_control_center VERSION 5.6.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc;/permissive->")
  add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
endif()

add_compile_definitions(DOTISLE_VERSION_STR="${PROJECT_VERSION}")

# Real Meta Yoga v3.2.1 (facebook/yoga, yogacore)
set(YOGA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga")
file(GLOB_RECURSE YOGA_SOURCES CONFIGURE_DEPENDS
  "${YOGA_ROOT}/yoga/*.cpp")
add_library(yogacore STATIC ${YOGA_SOURCES})
target_include_directories(yogacore PUBLIC "${YOGA_ROOT}")
if(MSVC)
  target_compile_options(yogacore PRIVATE /W2)
else()
  target_compile_options(yogacore PRIVATE -Wall -Wno-unused-parameter)
endif()

# Shared island-core include directory (for squircle.h)
set(ISLAND_CORE_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../island-core/include")

add_library(control_center_core STATIC
  src/json.cpp
  src/i18n.cpp
  src/text_input.cpp
  src/appearance_model.cpp
  src/integrations_model.cpp
  src/multi_monitor_plugin_model.cpp
  src/productivity_model.cpp
  src/calendar_sync_model.cpp
  src/system_model.cpp
  src/widget_catalog.cpp
  src/settings_store.cpp
  src/config_backup.cpp
  src/ipc_client.cpp
  src/runtime_bridge.cpp
  src/async_bridge_worker.cpp
  src/theme.cpp
  src/icons.cpp
  src/motion.cpp
  src/layout.cpp
  src/layout_pages_core.cpp
  src/layout_pages_integrations.cpp
  src/layout_pages_system.cpp
  src/controller.cpp
  src/uia_tree.cpp
  src/preview_svg.cpp)

target_include_directories(control_center_core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${ISLAND_CORE_INCLUDE}")

target_link_libraries(control_center_core PUBLIC yogacore)
if(WIN32)
  target_link_libraries(control_center_core PUBLIC ole32 shell32)
endif()

if(MSVC)
  target_compile_options(control_center_core PRIVATE /W4)
else()
  target_compile_options(control_center_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

get_filename_component(DOTISLE_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# Cross-platform visual preview SVG generator driven directly by Yoga + Theme + Squircle + Icons
add_executable(control_center_preview src/preview_main.cpp)
target_link_libraries(control_center_preview PRIVATE control_center_core)
target_compile_definitions(control_center_preview PRIVATE DOTISLE_REPO_ROOT="${DOTISLE_REPO_ROOT}")
target_compile_definitions(control_center_core PRIVATE DOTISLE_REPO_ROOT="${DOTISLE_REPO_ROOT}")

# Native Windows Control Center executable (Direct2D 1.1 + DirectComposition + DirectWrite + DWM Mica)
if(WIN32)
  add_executable(DotIsle.Center.Native WIN32
    src/d2d_renderer.cpp
    src/uia_provider.cpp
    src/win_app.cpp
    src/main_win.cpp)
  target_compile_definitions(DotIsle.Center.Native PRIVATE DOTISLE_REPO_ROOT="${DOTISLE_REPO_ROOT}")
  target_link_libraries(DotIsle.Center.Native PRIVATE
    control_center_core
    d3d11
    d2d1
    dxgi
    dcomp
    dwrite
    dwmapi
    windowscodecs
    user32
    gdi32
    shell32
    shcore
    ole32
    oleaut32
    uiautomationcore
    advapi32
    imm32)
  if(MSVC)
    target_compile_options(DotIsle.Center.Native PRIVATE /W4)
  endif()
endif()

include(CTest)
if(BUILD_TESTING)
  foreach(test_name IN ITEMS
      squircle_test
      theme_test
      layout_test
      render_cache_test
      settings_store_test
      ipc_protocol_test
      controller_test
      widget_catalog_test
      appearance_model_test
      integrations_model_test
      system_model_test
      runtime_bridge_test
      uia_tree_test
      async_bridge_test
      config_backup_test
      multi_monitor_plugin_test
      productivity_model_test
      calendar_sync_model_test
      i18n_test
      text_input_test
      m3e_primitives_test
      motion_test)
    add_executable(${test_name} "tests/${test_name}.cpp")
    target_link_libraries(${test_name} PRIVATE control_center_core)
    target_compile_definitions(${test_name} PRIVATE DOTISLE_REPO_ROOT="${DOTISLE_REPO_ROOT}")
    if(MSVC)
      target_compile_options(${test_name} PRIVATE /W4)
    else()
      target_compile_options(${test_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME ${test_name} COMMAND ${test_name} WORKING_DIRECTORY "${DOTISLE_REPO_ROOT}")
  endforeach()

  if(WIN32)
    add_executable(d2d_renderer_pixel_test
      tests/d2d_renderer_pixel_test.cpp
      src/d2d_renderer.cpp)
    target_link_libraries(d2d_renderer_pixel_test PRIVATE
      control_center_core
      d3d11
      d2d1
      dxgi
      dwrite
      windowscodecs
      user32
      gdi32
      ole32)
    target_compile_definitions(d2d_renderer_pixel_test PRIVATE DOTISLE_REPO_ROOT="${DOTISLE_REPO_ROOT}")
    if(MSVC)
      target_compile_options(d2d_renderer_pixel_test PRIVATE /W4)
    endif()
    add_dependencies(DotIsle.Center.Native d2d_renderer_pixel_test)
    add_test(NAME d2d_renderer_pixel_test COMMAND d2d_renderer_pixel_test WORKING_DIRECTORY "${DOTISLE_REPO_ROOT}")
  endif()
endif()
