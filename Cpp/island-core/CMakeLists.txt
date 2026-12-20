cmake_minimum_required(VERSION 3.25)
project(island_core VERSION 5.6.3 LANGUAGES C CXX RC)
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Use MSVC or clang-cl with a Windows SDK")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/EHsc;/permissive->" $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Debug>>:/fsanitize=address>)
add_link_options($<$<CONFIG:Debug>:/INCREMENTAL:NO>)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00 DOTISLE_VERSION_STR="${PROJECT_VERSION}")
option(DOTISLE_ENABLE_TEST_HOOKS "Enable compile-time OTA test hooks (for test/E2E builds only)" OFF)
if(DOTISLE_ENABLE_TEST_HOOKS)
  add_compile_definitions(DOTISLE_ENABLE_TEST_HOOKS=1)
endif()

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

add_library(island_a11y STATIC src/a11y_policy.cpp src/uia_focus.cpp)
target_include_directories(island_a11y PUBLIC include)
target_link_libraries(island_a11y PUBLIC uiautomationcore oleaut32 user32 d2d1)
add_library(island_render STATIC src/quota_logos.cpp src/renderer.cpp src/progress.cpp src/transport.cpp src/crystal.cpp src/persistent.cpp src/idle_fallback.cpp src/clipboard.cpp src/i18n.cpp src/startup_signature.cpp "${CMAKE_CURRENT_BINARY_DIR}/crystal.h")
target_include_directories(island_render PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(island_render PUBLIC island_a11y d3d11 d2d1 dxgi dcomp dwrite windowscodecs ole32 crypt32 shlwapi shell32 gdi32)
set(assets "${CMAKE_CURRENT_SOURCE_DIR}/../../Assets")
set(disclaimer_zh "${CMAKE_CURRENT_SOURCE_DIR}/../../Go/settings-center/consent/disclaimer.zh-CN.txt")
set(disclaimer_en "${CMAKE_CURRENT_SOURCE_DIR}/../../Go/settings-center/consent/disclaimer.en-US.txt")
configure_file(src/consent.rc.in consent.rc @ONLY)
configure_file(src/version.rc.in version.rc @ONLY)
set(resources "${CMAKE_CURRENT_BINARY_DIR}/consent.rc")
add_library(island_host STATIC src/host.cpp src/startup_signature_win32.cpp src/settings.cpp src/media.cpp src/sources.cpp src/lyrics.cpp src/online_lyrics.cpp src/qq_transport.cpp src/netease_cdp.cpp src/netease_native.cpp src/netease_window.cpp src/ai_quota.cpp src/ai_session.cpp src/ai_window_focus.cpp src/im_aggregator.cpp src/im_uia_reader.cpp src/multi_monitor.cpp src/plugin_cards.cpp src/unread_inbox.cpp src/calendar_sync.cpp src/calendar_fetch_win32.cpp src/updater.cpp third_party/qq-lyric-codec/des.c src/store.cpp src/focus.cpp src/tasks.cpp src/quick.cpp src/floating_menu.cpp src/extensions.cpp src/model.cpp src/system.cpp src/consent.cpp src/tracking.cpp src/rules.cpp src/notifications.cpp src/layout.cpp src/devices.cpp src/displays.cpp src/sound.cpp src/taskbar.cpp src/activation.cpp src/battery.cpp src/telemetry.cpp src/clipboard_win32.cpp src/shelf.cpp src/ole_dnd.cpp)
target_include_directories(island_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/qq-lyric-codec")
target_link_libraries(island_host PUBLIC island_render island_a11y uiautomationcore windowsapp psapi shell32 user32 gdi32 wtsapi32 advapi32 bcrypt cfgmgr32 bthprops powrprof pdh shcore xaudio2 dwmapi winhttp iphlpapi ws2_32 oleaut32 imm32)
add_library(dotisle_core SHARED src/module.cpp "${resources}")
target_link_libraries(dotisle_core PRIVATE island_host)
add_executable(island_poc src/poc.cpp "${resources}")
target_link_libraries(island_poc PRIVATE island_host)
add_executable(LyricIsland WIN32 src/launcher.cpp "${resources}")
target_link_libraries(LyricIsland PRIVATE shell32 user32)
add_dependencies(LyricIsland dotisle_core)
add_executable(DotIsle.Updater WIN32 src/updater_app.cpp src/i18n.cpp)
target_include_directories(DotIsle.Updater PRIVATE include)
target_link_libraries(DotIsle.Updater PRIVATE island_a11y uiautomationcore d2d1 dwrite windowscodecs ole32 oleaut32 shell32 user32 gdi32 bcrypt advapi32 windowsapp shcore)
include(CTest)
if(BUILD_TESTING)
  add_executable(island_media_fixture tests/fixture.cpp)
  target_link_libraries(island_media_fixture PRIVATE windowsapp user32)
  add_executable(lyrics_test tests/lyrics.cpp src/lyrics.cpp)
  target_include_directories(lyrics_test PRIVATE src)
  add_test(NAME lyrics COMMAND lyrics_test)
  add_executable(media_fallback_test tests/media_fallback_test.cpp src/sources.cpp)
  target_include_directories(media_fallback_test PRIVATE src)
  add_dependencies(lyrics_test media_fallback_test)
  add_test(NAME media_fallback COMMAND media_fallback_test)
  add_executable(online_lyrics_mux_test tests/online_lyrics_mux_test.cpp)
  target_include_directories(online_lyrics_mux_test PRIVATE src)
  add_test(NAME online_lyrics_mux COMMAND online_lyrics_mux_test)
  add_executable(render_recovery_test tests/render_recovery_test.cpp)
  target_include_directories(render_recovery_test PRIVATE src)
  add_test(NAME render_recovery COMMAND render_recovery_test)
  add_executable(widget_render_cache_test tests/widget_render_cache_test.cpp)
  target_include_directories(widget_render_cache_test PRIVATE src)
  add_executable(widget_interaction_test tests/widget_interaction_test.cpp src/a11y_policy.cpp)
  target_include_directories(widget_interaction_test PRIVATE include src)
  target_link_libraries(widget_interaction_test PRIVATE user32)
  add_executable(widget_popover_test tests/widget_popover_test.cpp src/a11y_policy.cpp src/i18n.cpp)
  target_include_directories(widget_popover_test PRIVATE include src)
  target_compile_definitions(widget_popover_test PRIVATE DOTISLE_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  target_link_libraries(widget_popover_test PRIVATE user32)
  add_executable(island_interaction_test tests/island_interaction_test.cpp src/a11y_policy.cpp)
  target_include_directories(island_interaction_test PRIVATE include src)
  target_link_libraries(island_interaction_test PRIVATE user32)
  add_executable(island_overlays_and_pills_test tests/island_overlays_and_pills_test.cpp src/a11y_policy.cpp src/i18n.cpp src/persistent.cpp)
  target_include_directories(island_overlays_and_pills_test PRIVATE include src)
  target_compile_definitions(island_overlays_and_pills_test PRIVATE DOTISLE_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  target_link_libraries(island_overlays_and_pills_test PRIVATE user32)
  add_dependencies(render_recovery_test widget_render_cache_test widget_interaction_test widget_popover_test island_interaction_test island_overlays_and_pills_test)
  add_test(NAME widget_render_cache COMMAND widget_render_cache_test)
  add_test(NAME widget_interaction COMMAND widget_interaction_test)
  add_test(NAME widget_popover COMMAND widget_popover_test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  add_test(NAME island_interaction COMMAND island_interaction_test)
  add_test(NAME island_overlays_and_pills COMMAND island_overlays_and_pills_test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  add_test(NAME module COMMAND LyricIsland --module-check)
  add_executable(a11y_policy_test tests/a11y_policy_test.cpp)
  target_link_libraries(a11y_policy_test PRIVATE island_a11y)
  add_test(NAME a11y_policy COMMAND a11y_policy_test)
  add_executable(activity_test tests/activity.cpp "${resources}")
  target_include_directories(activity_test PRIVATE src)
  target_compile_definitions(activity_test PRIVATE DOTISLE_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  target_link_libraries(activity_test PRIVATE island_host)
  add_dependencies(activity_test dotisle_core a11y_policy_test)
  add_test(NAME activities COMMAND activity_test)
  add_executable(snapshot_cache_test tests/snapshot_cache_test.cpp "${resources}")
  target_include_directories(snapshot_cache_test PRIVATE src)
  target_link_libraries(snapshot_cache_test PRIVATE island_host)
  add_dependencies(activity_test snapshot_cache_test)
  add_test(NAME snapshot_cache COMMAND snapshot_cache_test)
  add_executable(accessible_palette_test tests/accessible_palette_test.cpp)
  target_include_directories(accessible_palette_test PRIVATE src)
  add_test(NAME accessible_palette COMMAND accessible_palette_test)
  add_executable(persistent_test tests/persistent_test.cpp src/persistent.cpp)
  target_include_directories(persistent_test PRIVATE include)
  add_executable(startup_signature_test tests/startup_signature_test.cpp src/startup_signature.cpp)
  target_include_directories(startup_signature_test PRIVATE include)
  target_link_libraries(startup_signature_test PRIVATE island_a11y)
  add_executable(apple_hig_island_test tests/apple_hig_island_test.cpp src/persistent.cpp src/multi_monitor.cpp src/plugin_cards.cpp)
  target_include_directories(apple_hig_island_test PRIVATE include)
  add_dependencies(persistent_test accessible_palette_test startup_signature_test apple_hig_island_test)
  add_test(NAME persistent COMMAND persistent_test)
  add_test(NAME startup_signature COMMAND startup_signature_test)
  add_test(NAME apple_hig_island COMMAND apple_hig_island_test)
  add_executable(clipboard_test tests/clipboard_test.cpp src/clipboard.cpp)
  target_include_directories(clipboard_test PRIVATE include)
  add_test(NAME clipboard COMMAND clipboard_test)
  add_executable(idle_and_taskbar_test tests/idle_and_taskbar_test.cpp src/idle_fallback.cpp src/taskbar.cpp)
  target_include_directories(idle_and_taskbar_test PRIVATE include src)
  target_link_libraries(idle_and_taskbar_test PRIVATE dwmapi shell32 user32 gdi32 psapi)
  add_test(NAME idle_and_taskbar COMMAND idle_and_taskbar_test)
  add_executable(i18n_test tests/i18n_test.cpp src/i18n.cpp)
  target_include_directories(i18n_test PRIVATE src)
  target_compile_definitions(i18n_test PRIVATE DOTISLE_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  add_test(NAME i18n COMMAND i18n_test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  add_executable(uia_focus_test tests/uia_focus_test.cpp)
  target_include_directories(uia_focus_test PRIVATE include)
  target_link_libraries(uia_focus_test PRIVATE island_a11y)
  add_test(NAME uia_focus COMMAND uia_focus_test)
  add_executable(updater_security_test tests/updater_security_test.cpp)
  target_include_directories(updater_security_test PRIVATE src)
  target_link_libraries(updater_security_test PRIVATE bcrypt)
  add_test(NAME updater_security COMMAND updater_security_test)
  add_executable(updater_ui_test tests/updater_ui_test.cpp)
  target_include_directories(updater_ui_test PRIVATE src)
  add_test(NAME updater_ui COMMAND updater_ui_test)
  add_executable(consent_test tests/consent_test.cpp "${resources}")
  target_include_directories(consent_test PRIVATE src)
  target_link_libraries(consent_test PRIVATE island_host)
  add_test(NAME consent COMMAND consent_test)
  add_executable(win32_helpers_test tests/win32_helpers_test.cpp)
  target_include_directories(win32_helpers_test PRIVATE src)
  target_link_libraries(win32_helpers_test PRIVATE bcrypt)
  add_test(NAME win32_helpers COMMAND win32_helpers_test)
  add_executable(widget_target_security_test tests/widget_target_security_test.cpp)
  target_include_directories(widget_target_security_test PRIVATE include)
  add_dependencies(win32_helpers_test widget_target_security_test)
  add_test(NAME widget_target_security COMMAND widget_target_security_test)
  add_executable(shelf_test tests/shelf_test.cpp src/shelf.cpp)
  target_include_directories(shelf_test PRIVATE include)
  add_test(NAME shelf COMMAND shelf_test)
  add_executable(ai_session_test tests/ai_session_test.cpp src/ai_session.cpp)
  target_include_directories(ai_session_test PRIVATE include)
  add_test(NAME ai_session COMMAND ai_session_test)
  add_executable(im_aggregator_test tests/im_aggregator_test.cpp src/im_aggregator.cpp src/im_uia_reader.cpp src/ai_session.cpp)
  target_include_directories(im_aggregator_test PRIVATE include)
  target_link_libraries(im_aggregator_test PRIVATE uiautomationcore ole32 oleaut32 dwmapi user32 psapi)
  add_test(NAME im_aggregator COMMAND im_aggregator_test)
  add_executable(multi_monitor_and_plugin_test tests/multi_monitor_and_plugin_test.cpp src/multi_monitor.cpp src/plugin_cards.cpp)
  target_include_directories(multi_monitor_and_plugin_test PRIVATE include)
  add_executable(unread_inbox_test tests/unread_inbox_test.cpp src/unread_inbox.cpp src/im_aggregator.cpp src/ai_session.cpp)
  target_include_directories(unread_inbox_test PRIVATE include)
  add_executable(calendar_sync_test tests/calendar_sync_test.cpp src/calendar_sync.cpp)
  target_include_directories(calendar_sync_test PRIVATE include)
  add_dependencies(im_aggregator_test multi_monitor_and_plugin_test unread_inbox_test calendar_sync_test)
  add_test(NAME multi_monitor_and_plugin COMMAND multi_monitor_and_plugin_test)
  add_test(NAME unread_inbox COMMAND unread_inbox_test)
  add_test(NAME calendar_sync COMMAND calendar_sync_test)
endif()

file(GLOB fonts CONFIGURE_DEPENDS "${assets}/Fonts/GoogleSansFlex-*.ttf")
set(symbols
  "${assets}/MaterialSymbols/play_arrow.svg"
  "${assets}/MaterialSymbols/pause.svg"
  "${assets}/MaterialSymbols/skip_previous.svg"
  "${assets}/MaterialSymbols/skip_next.svg"
  "${assets}/MaterialSymbols/battery_full.svg"
  "${assets}/MaterialSymbols/calendar_today.svg"
  "${assets}/MaterialSymbols/chat_bubble.svg"
  "${assets}/MaterialSymbols/check.svg"
  "${assets}/MaterialSymbols/code.svg"
  "${assets}/MaterialSymbols/description.svg"
  "${assets}/MaterialSymbols/download.svg"
  "${assets}/MaterialSymbols/error.svg"
  "${assets}/MaterialSymbols/favorite.svg"
  "${assets}/MaterialSymbols/folder.svg"
  "${assets}/MaterialSymbols/home.svg"
  "${assets}/MaterialSymbols/info.svg"
  "${assets}/MaterialSymbols/link.svg"
  "${assets}/MaterialSymbols/lock.svg"
  "${assets}/MaterialSymbols/mail.svg"
  "${assets}/MaterialSymbols/music_note.svg"
  "${assets}/MaterialSymbols/notifications.svg"
  "${assets}/MaterialSymbols/partly_cloudy_day.svg"
  "${assets}/MaterialSymbols/progress_activity.svg"
  "${assets}/MaterialSymbols/refresh.svg"
  "${assets}/MaterialSymbols/rocket_launch.svg"
  "${assets}/MaterialSymbols/settings.svg"
  "${assets}/MaterialSymbols/star.svg"
  "${assets}/MaterialSymbols/stop.svg"
  "${assets}/MaterialSymbols/sync.svg"
  "${assets}/MaterialSymbols/timer.svg"
  "${assets}/MaterialSymbols/upload.svg"
  "${assets}/MaterialSymbols/warning.svg")
add_custom_target(island_assets
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${fonts} "${assets}/Fonts/NotoSansSC.ttf" "${assets}/Fonts/NotoSansJP.ttf" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/TransportIcons" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/TransportIcons"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/DeviceIcons" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/DeviceIcons"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/Sounds" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Sounds"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/Locales" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Locales"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${assets}/Sponsor" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/Sponsor"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/MaterialSymbols"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${symbols} "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/MaterialSymbols"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${assets}/DemoCover.png" "${assets}/DotIsle-Tray.ico" "${assets}/UpdateSources.json" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/Assets/" VERBATIM)
add_library(dotisle_desktop SHARED src/desktop_bridge.cpp src/widget.rc)
target_link_libraries(dotisle_desktop PRIVATE island_host island_a11y uiautomationcore d2d1 dwrite windowscodecs ole32 oleaut32 runtimeobject)
foreach(target IN ITEMS dotisle_core dotisle_desktop island_poc LyricIsland DotIsle.Updater)
  target_sources(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
  set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
  add_dependencies(${target} island_assets)
endforeach()
install(TARGETS LyricIsland DotIsle.Updater dotisle_core dotisle_desktop RUNTIME DESTINATION .)
install(FILES ${fonts} "${assets}/Fonts/NotoSansSC.ttf" "${assets}/Fonts/NotoSansJP.ttf" DESTINATION Assets/Fonts)
install(DIRECTORY "${assets}/TransportIcons" DESTINATION Assets)
install(DIRECTORY "${assets}/DeviceIcons" DESTINATION Assets FILES_MATCHING PATTERN "*.png")
install(DIRECTORY "${assets}/Sounds" DESTINATION Assets FILES_MATCHING PATTERN "*.wav")
install(DIRECTORY "${assets}/Locales" DESTINATION Assets FILES_MATCHING PATTERN "*.json")
install(DIRECTORY "${assets}/Sponsor" DESTINATION Assets FILES_MATCHING PATTERN "*.png")
install(FILES ${symbols} DESTINATION Assets/MaterialSymbols)
install(FILES "${assets}/DemoCover.png" "${assets}/DotIsle-Tray.ico" "${assets}/LyricIsland-v3.png" "${assets}/LyricIsland-v3.ico" "${assets}/UpdateSources.json" DESTINATION Assets)
install(FILES Portable.json README.md ../../LICENSE ../../FONT-NOTICE.md ../../THIRD-PARTY-NOTICES.md DESTINATION .)
install(FILES ../../release-notes/DotIsle-5.6.3-Notes.md DESTINATION . RENAME ReleaseNotes.md)
install(DIRECTORY ../../licenses DESTINATION .)
install(FILES ../../docs/PLUGIN-QUICKSTART.md ../../docs/PLUGIN-DEVELOPMENT.md
  ../../docs/PLUGIN-CARD-ACTIONS.md ../../docs/LOCAL-API-DEVELOPMENT.md DESTINATION docs)
install(DIRECTORY ../../examples/plugins/ DESTINATION Examples
  FILES_MATCHING PATTERN "*.json" PATTERN "*.py" PATTERN "__pycache__" EXCLUDE)
install(DIRECTORY ../../sdk DESTINATION .
  FILES_MATCHING PATTERN "*.py" PATTERN "*.psd1" PATTERN "*.psm1" PATTERN "*.md" PATTERN "*.toml"
  PATTERN "__pycache__" EXCLUDE)
install(DIRECTORY DESTINATION Data/Lyrics)
