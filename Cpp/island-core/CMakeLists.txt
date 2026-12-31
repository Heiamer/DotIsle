cmake_minimum_required(VERSION 3.25)
if(WIN32)
  set(_island_languages C CXX RC)
else()
  set(_island_languages C CXX)
endif()
project(island_core VERSION 6.0.3 LANGUAGES ${_island_languages})
configure_file(src/dotisle_version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/dotisle_version.h" @ONLY)
include_directories("${CMAKE_CURRENT_BINARY_DIR}/generated")
if(WIN32 AND NOT MSVC)
  message(FATAL_ERROR "On Windows, use MSVC or clang-cl with a Windows SDK")
endif()

option(DOTISLE_WARNINGS_AS_ERRORS "Treat C++ compiler warnings as errors (/WX or -Werror)" ON)
option(DOTISLE_REQUIRE_SKIA "Fail configuration when Skia is missing instead of falling back to Direct2D" OFF)
option(DOTISLE_ENABLE_ASAN "Enable AddressSanitizer across all build configurations" OFF)
option(DOTISLE_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer on GCC/Clang" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
  string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/EHsc;/permissive-;/bigobj>")
  if(DOTISLE_WARNINGS_AS_ERRORS)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/WX>")
  endif()
  if(DOTISLE_ENABLE_ASAN)
    add_compile_options("$<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:/fsanitize=address;/Z7>")
    # 与预编译非 ASan skia.lib 链接时关闭 MSVC STL 容器 ASan 标注，避免 LNK2038 跨边界冲突
    add_compile_definitions(_DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION)
    add_link_options(/DEBUG /INCREMENTAL:NO)
  else()
    add_compile_options($<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Debug>>:/fsanitize=address>)
    add_link_options($<$<CONFIG:Debug>:/INCREMENTAL:NO>)
  endif()
  add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
else()
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>")
  if(DOTISLE_WARNINGS_AS_ERRORS)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-Werror>")
  endif()
  if(DOTISLE_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
  endif()
  if(DOTISLE_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=undefined -fno-sanitize-recover=all)
  endif()
  find_package(Threads REQUIRED)
endif()

if(WIN32)
  set(kits "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]")
  get_filename_component(sdk "${kits}" ABSOLUTE)
  file(GLOB sdk_bins "${sdk}/bin/10.*/x64")
  list(SORT sdk_bins COMPARE NATURAL ORDER DESCENDING)
  find_program(FXC fxc HINTS ${sdk_bins} REQUIRED)
  get_filename_component(sdk_version_dir "${FXC}/../.." ABSOLUTE)
  get_filename_component(sdk_version "${sdk_version_dir}" NAME)
  find_path(D2D_INCLUDE d2d1effecthelpers.hlsli HINTS "${sdk}/Include/${sdk_version}/um" REQUIRED)
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/crystal.h"
    COMMAND "${FXC}" /nologo /Ges /O3 /T ps_4_0 /E Crystal /I "${D2D_INCLUDE}"
      /Fh "${CMAKE_CURRENT_BINARY_DIR}/crystal.h" /Vn crystalShader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/crystal.hlsl"
    DEPENDS shaders/crystal.hlsl VERBATIM)
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/island_liquid_glass_shader.h"
    COMMAND "${FXC}" /nologo /Ges /O3 /T ps_4_0 /E IslandLiquidGlass /I "${D2D_INCLUDE}"
      /Fh "${CMAKE_CURRENT_BINARY_DIR}/island_liquid_glass_shader.h" /Vn islandLiquidGlassShader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/island_liquid_glass.hlsl"
    DEPENDS shaders/island_liquid_glass.hlsl VERBATIM)
  set_source_files_properties(src/crystal.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/crystal.h")
  set_source_files_properties(src/island_liquid_glass.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/island_liquid_glass_shader.h")

  set(quota_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../Go/settings-center/ui/quota_logos")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${quota_dir}/providers.txt" "${quota_dir}/brands.png")
  file(STRINGS "${quota_dir}/providers.txt" quota_lines)
  set(quota_rows 0)
  set(quota_ids "")
  foreach(line IN LISTS quota_lines)
    string(REPLACE " " ";" providers "${line}")
    foreach(provider IN LISTS providers)
      string(APPEND quota_ids "    {L\"${provider}\", ${quota_rows}},\n")
    endforeach()
    math(EXPR quota_rows "${quota_rows}+1")
  endforeach()
  file(READ "${quota_dir}/brands.png" quota_bytes HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," quota_bytes "${quota_bytes}")
  configure_file(src/quota_atlas.h.in quota_atlas.h @ONLY)

  # Yoga Flexbox 布局引擎与 Skia 渲染共享底座（供灵动岛 island_render 与桌面小组件 dotisle_desktop 共同静态链接）
  set(DOTISLE_YOGA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga")
  set(DOTISLE_SKIA_DIR "C:/dotisle_deps/skia-m151-x64" CACHE PATH "Prebuilt Windows x64 Skia root directory")
  set(DOTISLE_ENABLE_SKIA OFF)
  if(EXISTS "${DOTISLE_YOGA_DIR}/yoga/Yoga.h" AND EXISTS "${DOTISLE_SKIA_DIR}/out/Release-x64/skia.lib")
    file(GLOB_RECURSE DOTISLE_YOGA_SOURCES CONFIGURE_DEPENDS "${DOTISLE_YOGA_DIR}/yoga/*.cpp")
    add_library(dotisle_yoga STATIC ${DOTISLE_YOGA_SOURCES})
    target_include_directories(dotisle_yoga PUBLIC "${DOTISLE_YOGA_DIR}")
    target_compile_options(dotisle_yoga PRIVATE /W0 /WX-)

    add_library(dotisle_skia_ui STATIC src/yoga_skia_ui.cpp)
    target_compile_definitions(dotisle_skia_ui PUBLIC DOTISLE_HAS_SKIA=1 SK_UNICODE_AVAILABLE)
    target_include_directories(dotisle_skia_ui PUBLIC
      "${DOTISLE_SKIA_DIR}"
      "${DOTISLE_SKIA_DIR}/include"
      "${DOTISLE_SKIA_DIR}/modules/skparagraph/include")
    target_link_libraries(dotisle_skia_ui PUBLIC
      dotisle_yoga
      "${DOTISLE_SKIA_DIR}/out/Release-x64/skia.lib"
      "${DOTISLE_SKIA_DIR}/out/Release-x64/skcms.lib"
      "${DOTISLE_SKIA_DIR}/out/Release-x64/libpng.lib"
      "${DOTISLE_SKIA_DIR}/out/Release-x64/zlib.lib"
      dwrite usp10 fontsub opengl32)
    set(DOTISLE_ENABLE_SKIA ON)
    message(STATUS "DotIsle Skia + Yoga enabled for Island & Desktop Widgets: SKIA=${DOTISLE_SKIA_DIR}")
  elseif(DOTISLE_REQUIRE_SKIA)
    message(FATAL_ERROR "DOTISLE_REQUIRE_SKIA is ON but Skia was not found: ${DOTISLE_SKIA_DIR}")
  endif()

  if(DOTISLE_ENABLE_SKIA)
    add_library(island_render STATIC src/quota_logos.cpp src/renderer.cpp src/skia_island_cards.cpp src/progress.cpp src/transport.cpp src/crystal.cpp src/island_liquid_glass.cpp src/persistent.cpp src/idle_fallback.cpp "${CMAKE_CURRENT_BINARY_DIR}/crystal.h" "${CMAKE_CURRENT_BINARY_DIR}/island_liquid_glass_shader.h")
    target_include_directories(island_render PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(island_render PUBLIC dotisle_skia_ui d3d11 d2d1 dxgi dcomp dwrite windowscodecs ole32 crypt32 shlwapi shell32 gdi32 windowsapp)
  else()
    add_library(island_render STATIC src/quota_logos.cpp src/renderer.cpp src/progress.cpp src/transport.cpp src/crystal.cpp src/island_liquid_glass.cpp src/persistent.cpp src/idle_fallback.cpp "${CMAKE_CURRENT_BINARY_DIR}/crystal.h" "${CMAKE_CURRENT_BINARY_DIR}/island_liquid_glass_shader.h")
    target_include_directories(island_render PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(island_render PUBLIC d3d11 d2d1 dxgi dcomp dwrite windowscodecs ole32 crypt32 shlwapi shell32 gdi32 windowsapp)
  endif()
  set(assets "${CMAKE_CURRENT_SOURCE_DIR}/../../Assets")
  set(disclaimer "${CMAKE_CURRENT_SOURCE_DIR}/../../Go/settings-center/consent/disclaimer.zh-CN.txt")
  set(disclaimer_en "${CMAKE_CURRENT_SOURCE_DIR}/../../Go/settings-center/consent/disclaimer.en-US.txt")
  configure_file(src/consent.rc.in consent.rc @ONLY)
  configure_file(src/version.rc.in version.rc @ONLY)
  set(resources "${CMAKE_CURRENT_BINARY_DIR}/consent.rc")
  add_library(island_host STATIC src/host.cpp src/accessibility_uia.cpp src/settings.cpp src/media.cpp src/media_fallback.cpp src/sources.cpp src/lyrics.cpp src/online_lyrics.cpp src/qq_transport.cpp src/netease_cdp.cpp src/netease_native.cpp src/netease_window.cpp src/ai_quota.cpp src/ai_session.cpp src/calendar_sync.cpp src/im_aggregator.cpp src/multi_monitor.cpp src/plugin_cards.cpp src/config_backup.cpp src/file_shelf.cpp src/clipboard_history.cpp src/notification_inbox.cpp src/updater.cpp third_party/qq-lyric-codec/des.c src/store.cpp src/focus.cpp src/tasks.cpp src/quick.cpp src/extensions.cpp src/model.cpp src/system.cpp src/usb_system_win32.cpp src/telemetry_policy.cpp src/consent.cpp src/tracking.cpp src/rules.cpp src/notifications.cpp src/layout.cpp src/devices.cpp src/displays.cpp src/sound.cpp src/taskbar.cpp src/activation.cpp src/battery.cpp)
  target_include_directories(island_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/qq-lyric-codec")
  target_link_libraries(island_host PUBLIC island_render windowsapp psapi shell32 user32 gdi32 oleacc uiautomationcore wtsapi32 advapi32 bcrypt cfgmgr32 bthprops powrprof pdh shcore xaudio2 dwmapi winhttp iphlpapi ws2_32 oleaut32)
  add_library(dotisle_core SHARED src/module.cpp "${resources}")
  target_link_libraries(dotisle_core PRIVATE island_host)
  set(DOTISLE_SERVICE_MODULES focus todos music lyrics notifications history automation devices osd sound widgets themes glow)
  foreach(mod IN LISTS DOTISLE_SERVICE_MODULES)
    add_library(dotisle_${mod} SHARED src/service_module.cpp)
    target_compile_definitions(dotisle_${mod} PRIVATE DOTISLE_MODULE_ID="${mod}")
    set_target_properties(dotisle_${mod} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>" PREFIX "" OUTPUT_NAME "dotisle_${mod}")
  endforeach()
  add_library(dotisle_focus_probe SHARED src/service_module.cpp)
  target_compile_definitions(dotisle_focus_probe PRIVATE DOTISLE_MODULE_ID="focus" DOTISLE_MODULE_PROBE=1)
  set_target_properties(dotisle_focus_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/module-fixtures" PREFIX "" OUTPUT_NAME "focus-probe")
  add_library(dotisle_focus_broken SHARED src/service_module.cpp)
  target_compile_definitions(dotisle_focus_broken PRIVATE DOTISLE_MODULE_ID="focus" DOTISLE_MODULE_BROKEN=1)
  set_target_properties(dotisle_focus_broken PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/module-fixtures" PREFIX "" OUTPUT_NAME "focus-broken")
  add_executable(LyricIsland WIN32 src/launcher.cpp "${resources}")
  target_link_libraries(LyricIsland PRIVATE shell32 user32)
  add_dependencies(LyricIsland dotisle_core dotisle_desktop dotisle_focus dotisle_todos dotisle_music dotisle_lyrics dotisle_notifications dotisle_history dotisle_automation dotisle_devices dotisle_osd dotisle_sound dotisle_widgets dotisle_themes dotisle_glow dotisle_focus_probe dotisle_focus_broken)
  add_executable(DotIsle.Updater WIN32 src/updater_app.cpp src/accessibility_uia.cpp src/persistent.cpp)
  target_include_directories(DotIsle.Updater PRIVATE include)
  target_link_libraries(DotIsle.Updater PRIVATE d2d1 dwrite windowscodecs ole32 oleaut32 uiautomationcore shell32 user32 gdi32 bcrypt)
endif()

include(CTest)
if(BUILD_TESTING)
  # 跨平台纯 C++23 核心单元测试（Windows 与 Linux 均可直接构建并通过 CTest 运行）
  if(WIN32)
    add_executable(lyrics_test tests/lyrics.cpp src/lyrics.cpp)
  else()
    add_executable(lyrics_test tests/lyrics.cpp)
    target_compile_definitions(lyrics_test PRIVATE ONLINE_LYRICS_PARSE_ONLY)
  endif()
  target_include_directories(lyrics_test PRIVATE src)
  add_test(NAME lyrics COMMAND lyrics_test)

  add_executable(idle_sleep_and_d2d_cache_test tests/idle_sleep_and_d2d_cache_test.cpp)
  target_include_directories(idle_sleep_and_d2d_cache_test PRIVATE src)
  add_test(NAME idle_sleep_and_d2d_cache COMMAND idle_sleep_and_d2d_cache_test)

  add_executable(desktop_widget_glass_test tests/desktop_widget_glass_test.cpp)
  target_include_directories(desktop_widget_glass_test PRIVATE src)
  add_test(NAME desktop_widget_glass COMMAND desktop_widget_glass_test)

  add_executable(desktop_widget_stack_peek_test tests/desktop_widget_stack_peek_test.cpp)
  target_include_directories(desktop_widget_stack_peek_test PRIVATE src)
  add_test(NAME desktop_widget_stack_peek COMMAND desktop_widget_stack_peek_test)

  add_executable(desktop_widget_interaction_test tests/desktop_widget_interaction_test.cpp)
  target_include_directories(desktop_widget_interaction_test PRIVATE src)
  add_test(NAME desktop_widget_interaction COMMAND desktop_widget_interaction_test)

  add_executable(declarative_widget_core_test tests/declarative_widget_core_test.cpp)
  target_include_directories(declarative_widget_core_test PRIVATE src)
  add_test(NAME declarative_widget_core COMMAND declarative_widget_core_test)

  add_executable(widget_deck_apply_core_test tests/widget_deck_apply_core_test.cpp)
  target_include_directories(widget_deck_apply_core_test PRIVATE src)
  add_test(NAME widget_deck_apply_core COMMAND widget_deck_apply_core_test)

  add_executable(macos_widget_telemetry_core_test tests/macos_widget_telemetry_core_test.cpp)
  target_include_directories(macos_widget_telemetry_core_test PRIVATE src)
  add_test(NAME macos_widget_telemetry_core COMMAND macos_widget_telemetry_core_test)

  add_executable(macos_widget_layout_core_test tests/macos_widget_layout_core_test.cpp)
  target_include_directories(macos_widget_layout_core_test PRIVATE src)
  add_test(NAME macos_widget_layout_core COMMAND macos_widget_layout_core_test)

  add_executable(ai_quota_test tests/ai_quota_test.cpp)
  target_include_directories(ai_quota_test PRIVATE src)
  add_test(NAME ai_quota COMMAND ai_quota_test)

  add_executable(config_backup_test tests/config_backup_test.cpp src/config_backup.cpp)
  target_include_directories(config_backup_test PRIVATE src)
  add_test(NAME config_backup COMMAND config_backup_test)

  add_executable(wic_decode_guard_test tests/wic_decode_guard_test.cpp)
  target_include_directories(wic_decode_guard_test PRIVATE src)
  add_test(NAME wic_decode_guard COMMAND wic_decode_guard_test)

  add_executable(launch_target_security_test tests/launch_target_security_test.cpp)
  target_include_directories(launch_target_security_test PRIVATE src)
  add_test(NAME launch_target_security COMMAND launch_target_security_test)

  add_executable(telemetry_policy_test tests/telemetry_policy_test.cpp src/telemetry_policy.cpp)
  target_include_directories(telemetry_policy_test PRIVATE src)
  add_test(NAME telemetry_policy COMMAND telemetry_policy_test)

  add_executable(ipc_snapshot_async_telemetry_test tests/ipc_snapshot_async_telemetry_test.cpp)
  target_include_directories(ipc_snapshot_async_telemetry_test PRIVATE src)
  if(NOT WIN32)
    target_link_libraries(ipc_snapshot_async_telemetry_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME ipc_snapshot_async_telemetry COMMAND ipc_snapshot_async_telemetry_test)

  add_executable(render_lifecycle_test tests/render_lifecycle_test.cpp)
  target_include_directories(render_lifecycle_test PRIVATE src)
  add_test(NAME render_lifecycle COMMAND render_lifecycle_test)

  add_executable(batch1_render_core_crashes_test tests/batch1_render_core_crashes_test.cpp)
  target_include_directories(batch1_render_core_crashes_test PRIVATE src)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga/yoga/Yoga.h")
    if(TARGET dotisle_yoga)
      target_link_libraries(batch1_render_core_crashes_test PRIVATE dotisle_yoga)
    else()
      file(GLOB_RECURSE DOTISLE_YOGA_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga/yoga/*.cpp")
      add_library(dotisle_yoga_test_lib STATIC ${DOTISLE_YOGA_TEST_SOURCES})
      target_include_directories(dotisle_yoga_test_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga")
      if(MSVC)
        target_compile_options(dotisle_yoga_test_lib PRIVATE /W0 /WX-)
      else()
        target_compile_options(dotisle_yoga_test_lib PRIVATE -w)
      endif()
      target_link_libraries(batch1_render_core_crashes_test PRIVATE dotisle_yoga_test_lib)
    endif()
    target_compile_definitions(batch1_render_core_crashes_test PRIVATE DOTISLE_HAS_YOGA_FOR_TEST=1)
  endif()
  add_test(NAME batch1_render_core_crashes COMMAND batch1_render_core_crashes_test)

  add_executable(multimonitor_runtime_test tests/multimonitor_runtime_test.cpp)
  target_include_directories(multimonitor_runtime_test PRIVATE src)
  add_test(NAME multimonitor_runtime COMMAND multimonitor_runtime_test)

  add_executable(media_hit_guard_core_test tests/media_hit_guard_core_test.cpp)
  target_include_directories(media_hit_guard_core_test PRIVATE include src)
  add_test(NAME media_hit_guard_core COMMAND media_hit_guard_core_test)

  add_executable(perf_cache_and_async_io_test tests/perf_cache_and_async_io_test.cpp)
  target_include_directories(perf_cache_and_async_io_test PRIVATE src)
  if(NOT WIN32)
    target_link_libraries(perf_cache_and_async_io_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME perf_cache_and_async_io COMMAND perf_cache_and_async_io_test)

  add_executable(perf_ipc_photo_ai_media_async_test tests/perf_ipc_photo_ai_media_async_test.cpp src/ai_session.cpp)
  target_include_directories(perf_ipc_photo_ai_media_async_test PRIVATE include src)
  if(WIN32)
    target_link_libraries(perf_ipc_photo_ai_media_async_test PRIVATE advapi32 ws2_32)
  else()
    target_link_libraries(perf_ipc_photo_ai_media_async_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME perf_ipc_photo_ai_media_async COMMAND perf_ipc_photo_ai_media_async_test)

  add_executable(perf_async_fullscreen_guard_codex_pipe_test tests/perf_async_fullscreen_guard_codex_pipe_test.cpp)
  target_include_directories(perf_async_fullscreen_guard_codex_pipe_test PRIVATE src)
  if(NOT WIN32)
    target_link_libraries(perf_async_fullscreen_guard_codex_pipe_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME perf_async_fullscreen_guard_codex_pipe COMMAND perf_async_fullscreen_guard_codex_pipe_test)

  add_executable(ai_session_routing_test tests/ai_session_routing_test.cpp src/ai_session.cpp)
  target_include_directories(ai_session_routing_test PRIVATE include src)
  if(WIN32)
    target_link_libraries(ai_session_routing_test PRIVATE advapi32 ws2_32)
  else()
    target_link_libraries(ai_session_routing_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME ai_session_routing COMMAND ai_session_routing_test)

  add_executable(ai_session_http_security_test tests/ai_session_http_security_test.cpp)
  target_include_directories(ai_session_http_security_test PRIVATE src)
  add_test(NAME ai_session_http_security COMMAND ai_session_http_security_test)

  add_executable(crash_dump_and_log_test tests/crash_dump_and_log_test.cpp)
  target_include_directories(crash_dump_and_log_test PRIVATE src)
  if(NOT WIN32)
    target_link_libraries(crash_dump_and_log_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME crash_dump_and_log COMMAND crash_dump_and_log_test)

  add_executable(notification_lifecycle_core_test tests/notification_lifecycle_core_test.cpp)
  target_include_directories(notification_lifecycle_core_test PRIVATE src)
  add_test(NAME notification_lifecycle_core COMMAND notification_lifecycle_core_test)

  add_executable(updater_core_test tests/updater_core_test.cpp)
  target_include_directories(updater_core_test PRIVATE src)
  add_test(NAME updater_core COMMAND updater_core_test)

  add_executable(backend_persistence_diagnostics_test tests/backend_persistence_diagnostics_test.cpp)
  target_include_directories(backend_persistence_diagnostics_test PRIVATE src)
  if(NOT WIN32)
    target_link_libraries(backend_persistence_diagnostics_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME backend_persistence_diagnostics COMMAND backend_persistence_diagnostics_test)

  add_executable(hotkey_engine_test tests/hotkey_engine_test.cpp src/config_backup.cpp)
  target_include_directories(hotkey_engine_test PRIVATE src)
  add_test(NAME hotkey_engine COMMAND hotkey_engine_test)

  add_executable(p1_p2_backend_core_test tests/p1_p2_backend_core_test.cpp src/calendar_sync.cpp src/config_backup.cpp)
  target_include_directories(p1_p2_backend_core_test PRIVATE src)
  if(WIN32)
    target_link_libraries(p1_p2_backend_core_test PRIVATE winhttp ws2_32 crypt32 advapi32)
  else()
    target_link_libraries(p1_p2_backend_core_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME p1_p2_backend_core COMMAND p1_p2_backend_core_test)

  add_executable(batch2_security_atomicity_dos_test tests/batch2_security_atomicity_dos_test.cpp src/calendar_sync.cpp src/config_backup.cpp)
  target_include_directories(batch2_security_atomicity_dos_test PRIVATE src)
  if(WIN32)
    target_link_libraries(batch2_security_atomicity_dos_test PRIVATE winhttp ws2_32 crypt32 advapi32)
  else()
    target_link_libraries(batch2_security_atomicity_dos_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME batch2_security_atomicity_dos COMMAND batch2_security_atomicity_dos_test)

  add_executable(loop_b_media_efficiency_test tests/loop_b_media_efficiency_test.cpp src/calendar_sync.cpp src/config_backup.cpp)
  target_include_directories(loop_b_media_efficiency_test PRIVATE src)
  if(WIN32)
    target_link_libraries(loop_b_media_efficiency_test PRIVATE winhttp ws2_32 crypt32 advapi32)
  else()
    target_link_libraries(loop_b_media_efficiency_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME loop_b_media_efficiency COMMAND loop_b_media_efficiency_test)

  add_executable(accessibility_core_test tests/accessibility_core_test.cpp)
  target_include_directories(accessibility_core_test PRIVATE include src)
  if(WIN32)
    target_link_libraries(accessibility_core_test PRIVATE island_host)
  endif()
  add_test(NAME accessibility_core COMMAND accessibility_core_test)

  add_executable(usb_system_core_test tests/usb_system_core_test.cpp src/config_backup.cpp)
  target_include_directories(usb_system_core_test PRIVATE src)
  add_test(NAME usb_system_core COMMAND usb_system_core_test)

  add_executable(utf8_and_json_util_test tests/utf8_and_json_util_test.cpp)
  target_include_directories(utf8_and_json_util_test PRIVATE src)
  add_test(NAME utf8_and_json_util COMMAND utf8_and_json_util_test)

  add_executable(warp_render_regression_test tests/warp_render_regression_test.cpp)
  target_include_directories(warp_render_regression_test PRIVATE include src)
  if(WIN32)
    target_link_libraries(warp_render_regression_test PRIVATE island_host)
  endif()
  add_test(NAME warp_render_regression COMMAND warp_render_regression_test)

  add_executable(backend_stability_wake_feedback_test tests/backend_stability_wake_feedback_test.cpp src/config_backup.cpp)
  target_include_directories(backend_stability_wake_feedback_test PRIVATE include src)
  add_test(NAME backend_stability_wake_feedback COMMAND backend_stability_wake_feedback_test)

  if(WIN32)
    add_executable(ipc_contract_and_settings_sync_test tests/ipc_contract_and_settings_sync_test.cpp)
    target_link_libraries(ipc_contract_and_settings_sync_test PRIVATE island_host)
  else()
    add_executable(ipc_contract_and_settings_sync_test tests/ipc_contract_and_settings_sync_test.cpp src/config_backup.cpp)
  endif()
  target_include_directories(ipc_contract_and_settings_sync_test PRIVATE include src)
  add_test(NAME ipc_contract_and_settings_sync COMMAND ipc_contract_and_settings_sync_test)

  add_executable(relay_ssrf_and_jsonl_tail_test tests/relay_ssrf_and_jsonl_tail_test.cpp src/ai_session.cpp)
  target_include_directories(relay_ssrf_and_jsonl_tail_test PRIVATE src)
  if(WIN32)
    target_link_libraries(relay_ssrf_and_jsonl_tail_test PRIVATE advapi32 ws2_32)
  else()
    target_link_libraries(relay_ssrf_and_jsonl_tail_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME relay_ssrf_and_jsonl_tail COMMAND relay_ssrf_and_jsonl_tail_test)

  add_executable(untrusted_parsers_fuzz_test tests/untrusted_parsers_fuzz_test.cpp src/calendar_sync.cpp src/config_backup.cpp src/media_fallback.cpp src/sources.cpp third_party/qq-lyric-codec/des.c)
  target_include_directories(untrusted_parsers_fuzz_test PRIVATE src "${CMAKE_CURRENT_SOURCE_DIR}/third_party/qq-lyric-codec")
  if(WIN32)
    target_link_libraries(untrusted_parsers_fuzz_test PRIVATE winhttp ws2_32 crypt32)
  else()
    target_link_libraries(untrusted_parsers_fuzz_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME untrusted_parsers_fuzz COMMAND untrusted_parsers_fuzz_test)

  add_executable(music_pulse_core_test tests/music_pulse_core_test.cpp)
  target_include_directories(music_pulse_core_test PRIVATE src)
  add_test(NAME music_pulse_core COMMAND music_pulse_core_test)

  add_executable(loop_c_reminder_backup_update_test tests/loop_c_reminder_backup_update_test.cpp src/config_backup.cpp)
  target_include_directories(loop_c_reminder_backup_update_test PRIVATE include src)
  if(NOT WIN32)
    target_link_libraries(loop_c_reminder_backup_update_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME loop_c_reminder_backup_update COMMAND loop_c_reminder_backup_update_test)

  add_executable(p2_installer_autostart_single_instance_test tests/p2_installer_autostart_single_instance_test.cpp)
  target_include_directories(p2_installer_autostart_single_instance_test PRIVATE src)
  add_test(NAME p2_installer_autostart_single_instance COMMAND p2_installer_autostart_single_instance_test)

  add_executable(batch2_power_lifecycle_cleanup_test tests/batch2_power_lifecycle_cleanup_test.cpp src/ai_session.cpp src/config_backup.cpp)
  target_include_directories(batch2_power_lifecycle_cleanup_test PRIVATE include src)
  if(WIN32)
    target_link_libraries(batch2_power_lifecycle_cleanup_test PRIVATE advapi32 ws2_32)
  else()
    target_link_libraries(batch2_power_lifecycle_cleanup_test PRIVATE Threads::Threads)
  endif()
  add_test(NAME batch2_power_lifecycle_cleanup COMMAND batch2_power_lifecycle_cleanup_test)

  if(WIN32)
    add_executable(island_media_fixture tests/fixture.cpp)
    target_link_libraries(island_media_fixture PRIVATE windowsapp user32)
    add_test(NAME module COMMAND LyricIsland --module-check)
    add_executable(activity_test tests/activity.cpp "${resources}")
    target_include_directories(activity_test PRIVATE src)
    target_link_libraries(activity_test PRIVATE island_host)
    add_dependencies(activity_test dotisle_core)
    add_test(NAME activities COMMAND activity_test)
    add_executable(persistent_test tests/persistent_test.cpp src/persistent.cpp)
    target_include_directories(persistent_test PRIVATE include)
    add_test(NAME persistent COMMAND persistent_test)
    add_executable(updater_security_test tests/updater_security_test.cpp)
    target_include_directories(updater_security_test PRIVATE src)
    target_link_libraries(updater_security_test PRIVATE winhttp ws2_32)
    add_test(NAME updater_security COMMAND updater_security_test)
    add_executable(idle_and_taskbar_test tests/idle_and_taskbar_test.cpp src/idle_fallback.cpp src/taskbar.cpp)
    target_include_directories(idle_and_taskbar_test PRIVATE include src)
    target_link_libraries(idle_and_taskbar_test PRIVATE dwmapi shell32 user32 gdi32 psapi)
    add_test(NAME idle_and_taskbar COMMAND idle_and_taskbar_test)
    add_executable(media_fallback_test tests/media_fallback_test.cpp src/media_fallback.cpp src/sources.cpp)
    target_include_directories(media_fallback_test PRIVATE src)
    add_test(NAME media_fallback COMMAND media_fallback_test)
    add_executable(ai_session_test tests/ai_session_test.cpp src/ai_session.cpp)
    target_include_directories(ai_session_test PRIVATE src)
    target_link_libraries(ai_session_test PRIVATE advapi32 ws2_32)
    add_test(NAME ai_session COMMAND ai_session_test)
    add_executable(calendar_sync_test tests/calendar_sync_test.cpp src/calendar_sync.cpp src/config_backup.cpp)
    target_include_directories(calendar_sync_test PRIVATE src)
    target_link_libraries(calendar_sync_test PRIVATE winhttp ws2_32 crypt32)
    add_test(NAME calendar_sync COMMAND calendar_sync_test)
    add_executable(im_aggregator_test tests/im_aggregator_test.cpp src/im_aggregator.cpp)
    target_include_directories(im_aggregator_test PRIVATE src)
    target_link_libraries(im_aggregator_test PRIVATE windowsapp gdi32 oleacc ole32 oleaut32 user32)
    add_test(NAME im_aggregator COMMAND im_aggregator_test)
    add_executable(multi_monitor_plugin_test tests/multi_monitor_plugin_test.cpp)
    target_include_directories(multi_monitor_plugin_test PRIVATE include src)
    target_link_libraries(multi_monitor_plugin_test PRIVATE island_host)
    add_test(NAME multi_monitor_plugin COMMAND multi_monitor_plugin_test)
    add_executable(file_shelf_test tests/file_shelf_test.cpp src/file_shelf.cpp src/store.cpp)
    target_include_directories(file_shelf_test PRIVATE include src)
    target_link_libraries(file_shelf_test PRIVATE windowsapp shell32 ole32 user32)
    add_test(NAME file_shelf COMMAND file_shelf_test)
    add_executable(clipboard_history_test tests/clipboard_history_test.cpp src/clipboard_history.cpp src/store.cpp src/persistent.cpp)
    target_include_directories(clipboard_history_test PRIVATE include src)
    target_link_libraries(clipboard_history_test PRIVATE windowsapp user32 shell32)
    add_test(NAME clipboard_history COMMAND clipboard_history_test)
    add_executable(notification_inbox_test tests/notification_inbox_test.cpp)
    target_include_directories(notification_inbox_test PRIVATE include src)
    target_link_libraries(notification_inbox_test PRIVATE island_host)
    add_test(NAME notification_inbox COMMAND notification_inbox_test)
    add_executable(islandcn_cards_test tests/islandcn_cards_test.cpp)
    target_include_directories(islandcn_cards_test PRIVATE include src)
    target_link_libraries(islandcn_cards_test PRIVATE island_host)
    add_test(NAME islandcn_cards COMMAND islandcn_cards_test)
    add_executable(desktop_widgets_42_test tests/desktop_widgets_42_test.cpp)
    add_dependencies(desktop_widgets_42_test dotisle_desktop)
    add_test(NAME desktop_widgets_42 COMMAND desktop_widgets_42_test)
    add_executable(p2_security_hardening_test tests/p2_security_hardening_test.cpp src/calendar_sync.cpp src/config_backup.cpp)
    target_include_directories(p2_security_hardening_test PRIVATE src)
    target_link_libraries(p2_security_hardening_test PRIVATE winhttp ws2_32 crypt32 advapi32)
    add_test(NAME p2_security_hardening COMMAND p2_security_hardening_test)
  endif()
endif()

if(WIN32)
  file(GLOB fonts CONFIGURE_DEPENDS "${assets}/Fonts/GoogleSansFlex-*.ttf")
  set(symbols "${assets}/MaterialSymbols/play_arrow.svg" "${assets}/MaterialSymbols/pause.svg" "${assets}/MaterialSymbols/skip_previous.svg" "${assets}/MaterialSymbols/skip_next.svg")
  add_custom_target(island_assets
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${fonts} "${assets}/Fonts/NotoSansSC.ttf" "${assets}/Fonts/NotoSansJP.ttf" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/TransportIcons" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/TransportIcons"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/DeviceIcons" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/DeviceIcons"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/Sounds" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Sounds"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/MaterialSymbols"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${symbols} "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/MaterialSymbols"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${assets}/DemoCover.png" "${assets}/DotIsle-Tray.ico" "${assets}/UpdateSources.json" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/" VERBATIM)
  if(DOTISLE_ENABLE_SKIA)
    add_library(dotisle_desktop SHARED src/desktop_bridge.cpp src/skia_widgets.cpp src/widget.rc)
    target_link_libraries(dotisle_desktop PRIVATE
      island_host dotisle_skia_ui
      d2d1 dwrite windowscodecs ole32 runtimeobject)
  else()
    add_library(dotisle_desktop SHARED src/desktop_bridge.cpp src/widget.rc)
    target_link_libraries(dotisle_desktop PRIVATE island_host d2d1 dwrite windowscodecs ole32 runtimeobject)
  endif()
  foreach(target IN ITEMS dotisle_core dotisle_desktop LyricIsland DotIsle.Updater dotisle_focus dotisle_todos dotisle_music dotisle_lyrics dotisle_notifications dotisle_history dotisle_automation dotisle_devices dotisle_osd dotisle_sound dotisle_widgets dotisle_themes dotisle_glow dotisle_focus_probe dotisle_focus_broken)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
    add_dependencies(${target} island_assets)
  endforeach()
  if(BUILD_TESTING)
    add_dependencies(warp_render_regression_test island_assets)
    # 统一 ASan 聚合构建目标：覆盖全部核心产物与 Windows CTest 测试可执行文件
    add_custom_target(dotisle_asan_tests)
    add_dependencies(dotisle_asan_tests
      LyricIsland
      DotIsle.Updater
      dotisle_core
      dotisle_desktop
      lyrics_test
      idle_sleep_and_d2d_cache_test
      desktop_widget_glass_test
      desktop_widget_stack_peek_test
      desktop_widget_interaction_test
      declarative_widget_core_test
      widget_deck_apply_core_test
      macos_widget_telemetry_core_test
      macos_widget_layout_core_test
      ai_quota_test
      config_backup_test
      wic_decode_guard_test
      launch_target_security_test
      telemetry_policy_test
      ipc_snapshot_async_telemetry_test
      render_lifecycle_test
      batch1_render_core_crashes_test
      multimonitor_runtime_test
      media_hit_guard_core_test
      perf_cache_and_async_io_test
      perf_ipc_photo_ai_media_async_test
      perf_async_fullscreen_guard_codex_pipe_test
      ai_session_routing_test
      ai_session_http_security_test
      crash_dump_and_log_test
      notification_lifecycle_core_test
      updater_core_test
      backend_persistence_diagnostics_test
      hotkey_engine_test
      p1_p2_backend_core_test
      batch2_security_atomicity_dos_test
      loop_b_media_efficiency_test
      accessibility_core_test
      usb_system_core_test
      utf8_and_json_util_test
      warp_render_regression_test
      backend_stability_wake_feedback_test
      ipc_contract_and_settings_sync_test
      relay_ssrf_and_jsonl_tail_test
      untrusted_parsers_fuzz_test
      music_pulse_core_test
      loop_c_reminder_backup_update_test
      p2_installer_autostart_single_instance_test
      batch2_power_lifecycle_cleanup_test
      activity_test
      persistent_test
      updater_security_test
      idle_and_taskbar_test
      media_fallback_test
      ai_session_test
      calendar_sync_test
      im_aggregator_test
      multi_monitor_plugin_test
      file_shelf_test
      clipboard_history_test
      notification_inbox_test
      islandcn_cards_test
      desktop_widgets_42_test
      p2_security_hardening_test
    )
  endif()
  install(TARGETS LyricIsland DotIsle.Updater dotisle_core dotisle_desktop dotisle_focus dotisle_todos dotisle_music dotisle_lyrics dotisle_notifications dotisle_history dotisle_automation dotisle_devices dotisle_osd dotisle_sound dotisle_widgets dotisle_themes dotisle_glow RUNTIME DESTINATION .)
  install(FILES ${fonts} "${assets}/Fonts/NotoSansSC.ttf" "${assets}/Fonts/NotoSansJP.ttf" DESTINATION Assets/Fonts)
  install(DIRECTORY "${assets}/TransportIcons" DESTINATION Assets)
  install(DIRECTORY "${assets}/DeviceIcons" DESTINATION Assets FILES_MATCHING PATTERN "*.png")
  install(DIRECTORY "${assets}/Sounds" DESTINATION Assets FILES_MATCHING PATTERN "*.wav")
  install(FILES ${symbols} DESTINATION Assets/MaterialSymbols)
  install(FILES "${assets}/DemoCover.png" "${assets}/DotIsle-Tray.ico" "${assets}/LyricIsland-v3.png" "${assets}/LyricIsland-v3.ico" "${assets}/UpdateSources.json" DESTINATION Assets)
  install(FILES Portable.json README.md ../../LICENSE ../../FONT-NOTICE.md ../../THIRD-PARTY-NOTICES.md DESTINATION .)
  install(FILES ../../release-notes/DotIsle-6.0.3-Notes.md DESTINATION . RENAME ReleaseNotes.md)
  install(DIRECTORY ../../licenses DESTINATION .)
  install(FILES ../../docs/PLUGIN-QUICKSTART.md ../../docs/PLUGIN-DEVELOPMENT.md
    ../../docs/PLUGIN-CARD-ACTIONS.md ../../docs/LOCAL-API-DEVELOPMENT.md DESTINATION docs)
  install(DIRECTORY ../../examples/plugins/ DESTINATION Examples
    FILES_MATCHING PATTERN "*.json" PATTERN "*.py" PATTERN "__pycache__" EXCLUDE)
  install(DIRECTORY ../../sdk DESTINATION .
    FILES_MATCHING PATTERN "*.py" PATTERN "*.psd1" PATTERN "*.psm1" PATTERN "*.md" PATTERN "*.toml"
    PATTERN "__pycache__" EXCLUDE)
  install(DIRECTORY DESTINATION Data/Lyrics)
endif()
