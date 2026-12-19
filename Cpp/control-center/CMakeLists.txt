cmake_minimum_required(VERSION 3.25)
project(dotisle_control_center VERSION 5.6.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(ISLAND_CORE_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../island-core/include")

add_library(dotisle_center_core STATIC
  src/theme.cpp
  src/yoga_layout.cpp
  src/json_util.cpp
  src/settings_model.cpp
  src/ipc_protocol.cpp
  src/ui_primitives.cpp
  src/app_controller.cpp
)

target_include_directories(dotisle_center_core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${ISLAND_CORE_INCLUDE}"
)

if(MSVC)
  target_compile_options(dotisle_center_core PRIVATE /utf-8 /W4 /EHsc /permissive-)
else()
  target_compile_options(dotisle_center_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(WIN32 AND MSVC)
  add_executable(DotIsle.Center.Native WIN32
    src/win_ipc_client.cpp
    src/d2d_renderer.cpp
    src/win_app.cpp
  )
  target_include_directories(DotIsle.Center.Native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(DotIsle.Center.Native PRIVATE
    dotisle_center_core
    d3d11
    d2d1
    dxgi
    dcomp
    dwrite
    dwmapi
    shell32
    shcore
    user32
    gdi32
    ole32
  )
  target_compile_options(DotIsle.Center.Native PRIVATE /utf-8 /W4 /EHsc /permissive-)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(control_center_test tests/control_center_test.cpp)
  target_link_libraries(control_center_test PRIVATE dotisle_center_core)
  if(MSVC)
    target_compile_options(control_center_test PRIVATE /utf-8 /W4 /EHsc /permissive-)
  else()
    target_compile_options(control_center_test PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME control_center COMMAND control_center_test)
endif()
