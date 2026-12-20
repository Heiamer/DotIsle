#include "cc/runtime_bridge.h"
#include "cc/async_bridge_worker.h"
#include "cc/i18n.h"

#include "test_check.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string readFileText(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

std::filesystem::path locateRepoLocalesDir() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        fs::path candidate = dir / "Assets" / "Locales";
        if (fs::exists(candidate / "zh-CN.json") && fs::exists(candidate / "en-US.json")) {
            return candidate;
        }
        dir = dir.parent_path();
    }
    return {};
}

bool containsCjk(std::string_view utf8) {
    for (std::size_t i = 0; i + 2 < utf8.size(); ++i) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
        if ((b0 & 0xF0u) == 0xE0u && (b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const unsigned int cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main() {
    using namespace dotisle::cc;
    namespace fs = std::filesystem;

    const fs::path root = fs::temp_directory_path() / "dotisle_runtime_bridge_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    // 1. resolveDataDirectory priority order matching Cpp/island-core/src/settings.cpp
    {
        const fs::path exeDir = root / "portable_app";
        fs::create_directories(exeDir, ec);
        {
            std::ofstream ofs(exeDir / "Portable.json");
            ofs << "{}";
        }
        // CLI overrides everything
        CC_CHECK(resolveDataDirectory(exeDir, root / "cli_data", root / "env_data", root / "appdata") ==
                 root / "cli_data");
        // Env overrides Portable.json
        CC_CHECK(resolveDataDirectory(exeDir, {}, root / "env_data", root / "appdata") == root / "env_data");
        // Portable.json selects <exeDir>/Data
        CC_CHECK(resolveDataDirectory(exeDir, {}, {}, root / "appdata") == exeDir / "Data");

        // Installed.json selects configured dataDirectory (must properly escape Windows backslashes)
        const fs::path installedApp = root / "installed_app";
        fs::create_directories(installedApp, ec);
        const fs::path customDir = root / "custom_installed_data";
        {
            JsonValue installed = JsonValue::object();
            installed.set("dataDirectory", customDir.string());
            std::ofstream ofs(installedApp / "Installed.json", std::ios::binary);
            ofs << stringifyJson(installed);
        }
        CC_CHECK(resolveDataDirectory(installedApp, {}, {}, root / "appdata") == customDir);
        {
            const std::string winStylePath = R"(C:\Users\DotIsle\AppData\Custom Data)";
            {
                JsonValue installed = JsonValue::object();
                installed.set("dataDirectory", winStylePath);
                std::ofstream ofs(installedApp / "Installed.json", std::ios::binary | std::ios::trunc);
                ofs << stringifyJson(installed);
            }
            CC_CHECK(resolveDataDirectory(installedApp, {}, {}, root / "appdata") == fs::path(winStylePath));
        }

        // Fallback to <APPDATA>/DotIsle/V3
        const fs::path plainApp = root / "plain_app";
        fs::create_directories(plainApp, ec);
        CC_CHECK(resolveDataDirectory(plainApp, {}, {}, root / "appdata") == root / "appdata" / "DotIsle" / "V3");

        // Strict Windows local drive path validation
        CC_CHECK(isSafeWindowsLocalDrivePath(R"(C:\Users\DotIsle\Data)"));
        CC_CHECK(isSafeWindowsLocalDrivePath("D:/DotIsle/Data"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(""));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(\\attacker\share\data)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath("//attacker/share/data"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(\\?\UNC\attacker\share\data)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(\\.\PhysicalDrive0)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(\\.\C:\Users\DotIsle)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(relative\data)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath("/tmp/posix_path"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(C:\Users\..\Windows\System32)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath("C:/Users/../Windows"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(R"(C:\Users\DotIsle:stream)"));
        CC_CHECK(!isSafeWindowsLocalDrivePath(std::string("C:\\Users\\bad\npath")));

        // Malicious Installed.json dataDirectory values must fall back to default local data directory
        const std::vector<std::string> badDataDirs = {
            R"(\\attacker\share\data)",
            "//attacker/share/data",
            R"(\\?\UNC\attacker\share\data)",
            R"(\\.\C:\Users\DotIsle)",
            R"(relative\data)",
            R"(C:\Users\..\Windows)",
            std::string("C:\\Users\\bad\x01dir"),
        };
        for (const auto& bad : badDataDirs) {
            JsonValue installed = JsonValue::object();
            installed.set("dataDirectory", bad);
            std::ofstream ofs(installedApp / "Installed.json", std::ios::binary | std::ios::trunc);
            ofs << stringifyJson(installed);
            ofs.close();
            CC_CHECK(resolveDataDirectory(installedApp, {}, {}, root / "appdata") ==
                     root / "appdata" / "DotIsle" / "V3");
        }

        // Oversized Installed.json (> kMaxInstalledJsonFileBytes) must be rejected and fall back safely
        {
            std::ofstream ofs(installedApp / "Installed.json", std::ios::binary | std::ios::trunc);
            ofs << R"({"dataDirectory":"C:\\Users\\DotIsle\\Data","pad":")";
            const std::string chunk(65536, 'B');
            const std::size_t chunksNeeded = (kMaxInstalledJsonFileBytes / chunk.size()) + 2;
            for (std::size_t i = 0; i < chunksNeeded; ++i) {
                ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            }
            ofs << "\"}";
            ofs.close();
            CC_CHECK(resolveDataDirectory(installedApp, {}, {}, root / "appdata") ==
                     root / "appdata" / "DotIsle" / "V3");
        }

        // RuntimeBridge::activeDataDir() must reject unsafe live.dataDirectory and fall back to dataDir_
        {
            ControlCenterState badState{};
            const fs::path fallbackDir = root / "fallback_local_data";
            RuntimeBridge badBridge(badState, nullptr, fallbackDir);
            for (const auto& bad : badDataDirs) {
                badState.live.dataDirectory = bad;
                CC_CHECK(badBridge.activeDataDir() == fallbackDir);
            }
            const std::string goodWinDir = R"(C:\Users\DotIsle\SafeData)";
            badState.live.dataDirectory = goodWinDir;
            CC_CHECK(badBridge.activeDataDir() == fs::path(goodWinDir));
        }
    }

    // 2. resolveStartPageId & formatWin32HotkeyCombo (aligned with island-core Shortcut::parse)
    {
        // All 9 canonical start-page keys round-trip cleanly to PageId
        CC_CHECK(resolveStartPageId("island") == PageId::Island);
        CC_CHECK(resolveStartPageId("focus_clipboard") == PageId::FocusClipboard);
        CC_CHECK(resolveStartPageId("widgets") == PageId::Widgets);
        CC_CHECK(resolveStartPageId("music_lyrics") == PageId::MusicLyrics);
        CC_CHECK(resolveStartPageId("notifications_devices") == PageId::NotificationsDevices);
        CC_CHECK(resolveStartPageId("ai_quota") == PageId::AiQuota);
        CC_CHECK(resolveStartPageId("mail_verify") == PageId::MailVerify);
        CC_CHECK(resolveStartPageId("health_reminders") == PageId::HealthReminders);
        CC_CHECK(resolveStartPageId("system") == PageId::System);
        // Legacy aliases remain compatible
        CC_CHECK(resolveStartPageId("overview") == PageId::Island);
        CC_CHECK(resolveStartPageId("appearance") == PageId::Island);
        CC_CHECK(resolveStartPageId("focus") == PageId::FocusClipboard);
        CC_CHECK(resolveStartPageId("timers") == PageId::FocusClipboard);
        CC_CHECK(resolveStartPageId("todos") == PageId::FocusClipboard);
        CC_CHECK(resolveStartPageId("music") == PageId::MusicLyrics);
        CC_CHECK(resolveStartPageId("notifications") == PageId::NotificationsDevices);
        CC_CHECK(resolveStartPageId("integrations") == PageId::NotificationsDevices);
        CC_CHECK(resolveStartPageId("mail") == PageId::MailVerify);
        CC_CHECK(resolveStartPageId("mailbox") == PageId::MailVerify);
        CC_CHECK(resolveStartPageId("health") == PageId::HealthReminders);
        CC_CHECK(resolveStartPageId("settings") == PageId::System);

        auto altQ = formatWin32HotkeyCombo(static_cast<std::uint32_t>('Q'), false, true, false, false);
        CC_CHECK(altQ.has_value() && *altQ == "Alt+Q");
        auto ctrlAltF12 = formatWin32HotkeyCombo(0x7Bu, true, true, false, false); // VK_F12 = 0x7B
        CC_CHECK(ctrlAltF12.has_value() && *ctrlAltF12 == "Ctrl+Alt+F12");
        // No modifier -> rejected
        CC_CHECK(!formatWin32HotkeyCombo(static_cast<std::uint32_t>('Q'), false, false, false, false).has_value());
        // Standalone modifier -> rejected
        CC_CHECK(!formatWin32HotkeyCombo(0x12u, false, true, false, false).has_value());
        // VK_SPACE (0x20) -> rejected by island-core Shortcut::parse
        CC_CHECK(!formatWin32HotkeyCombo(0x20u, true, true, false, false).has_value());
    }

    // 3. Offline end-to-end flow: lossless Data/settings.json load/save, AutoStart, Diagnostics, Updater, OpenDir
    {
        const fs::path offlineData = root / "offline_data";
        fs::create_directories(offlineData, ec);
        {
            std::ofstream ofs(offlineData / "settings.json");
            ofs << R"({
                "Language": "zh-CN",
                "SettingsTheme": "Dark",
                "ControlCenterStartPage": "settings",
                "AutoStart": false,
                "CustomUnknownKey": "preserve-me-123"
            })";
        }

        bool openedDir = false;
        fs::path openedPath;
        bool wroteAutoStart = false;
        bool autoStartVal = false;
        bool launchedUpdater = false;

        PlatformOps ops{};
        ops.openDirectory = [&](const fs::path& p) {
            openedDir = true;
            openedPath = p;
            return true;
        };
        ops.writeAutoStart = [&](bool enabled) {
            wroteAutoStart = true;
            autoStartVal = enabled;
            return true;
        };
        ops.readAutoStart = [&]() -> std::optional<bool> { return false; };
        ops.launchUpdater = [&](std::string& outMsg) {
            launchedUpdater = true;
            outMsg = "已离线启动更新程序 DotIsle.Updater.exe";
            return true;
        };

        ControlCenterState state{};
        RuntimeBridge bridge(
            state,
            [](std::string_view, const JsonValue&) { return IpcResponse{false, "offline", JsonValue::object(), true}; },
            offlineData, ops);
        bridge.bootstrap();

        CC_CHECK(!state.live.connected);
        CC_CHECK(state.themeMode == ThemeMode::Dark);
        CC_CHECK(state.activePage == PageId::System);

        Controller ctrl(state, bridge.makeCallbacks());
        ctrl.setViewport(1200.0f, 1600.0f);

        auto clickId = [&](std::string_view id) {
            const auto tree = ctrl.layout();
            const auto* item = tree.findById(id);
            CC_CHECK(item != nullptr);
            const float cx = item->rect.x + item->rect.w * 0.5f;
            const float cy = item->rect.y + item->rect.h * 0.5f;
            CC_CHECK(ctrl.onPointerDown(cx, cy));
            CC_CHECK(ctrl.onPointerUp(cx, cy));
        };

        // Toggle AutoStart offline -> calls writeAutoStart + saves settings.json preserving CustomUnknownKey
        clickId("sw_sys_autostart");
        CC_CHECK(wroteAutoStart && autoStartVal);
        CC_CHECK(state.store.settings().autoStart);

        const auto savedParsed = parseJson(readFileText(offlineData / "settings.json"));
        CC_CHECK(savedParsed.has_value() && savedParsed->isObject());
        CC_CHECK(savedParsed->find("AutoStart") && savedParsed->find("AutoStart")->asBool() == true);
        CC_CHECK(savedParsed->find("CustomUnknownKey") &&
                 savedParsed->find("CustomUnknownKey")->asString() == "preserve-me-123");

        // Open data directory
        clickId("btn_sys_open_data");
        CC_CHECK(openedDir && openedPath == offlineData);

        // Export offline diagnostics
        clickId("btn_sys_collect_logs");
        CC_CHECK(fs::is_regular_file(offlineData / "dotisle-diagnostics.json"));
        const auto diagJson = parseJson(readFileText(offlineData / "dotisle-diagnostics.json"));
        CC_CHECK(diagJson.has_value() && diagJson->isObject());
        CC_CHECK(diagJson->find("offline") && diagJson->find("offline")->asBool() == true);

        // Check update offline -> launches standalone DotIsle.Updater.exe
        clickId("btn_sys_check_update");
        CC_CHECK(launchedUpdater);
        CC_CHECK(state.live.softwareUpdate.phase == "applying");

        // aiSessionConfigure offline -> persists AiSessionMonitor to settings.json
        state.store.settings().aiSessionMonitor.autoHideCompletedSeconds = 300;
        state.store.syncToRaw();
        auto offlineCallbacks = bridge.makeCallbacks();
        offlineCallbacks.onExtensionCommand("aiSessionConfigure", state.store.settings().aiSessionMonitor.toJson());
        const auto afterSessParsed = parseJson(readFileText(offlineData / "settings.json"));
        CC_CHECK(afterSessParsed.has_value() && afterSessParsed->isObject());
        const auto* savedAiSess = afterSessParsed->find("AiSessionMonitor");
        CC_CHECK(savedAiSess && savedAiSess->isObject() && savedAiSess->find("autoHideCompletedSeconds") &&
                 savedAiSess->find("autoHideCompletedSeconds")->asNumber() == 300.0);

        // aiSessionApprovalDecision offline -> writes atomic decision file under <dataDir>/ai-sessions/decisions/
        JsonValue decPayload = JsonValue::object();
        decPayload.set("sessionId", "sess-offline-1");
        decPayload.set("approvalId", "../ap/offline:7");
        decPayload.set("decision", "approve");
        decPayload.set("reason", "offline-test");
        offlineCallbacks.onExtensionCommand("aiSessionApprovalDecision", decPayload);
        const fs::path decisionPath = offlineData / "ai-sessions" / "decisions" / "ap_offline_7.json";
        CC_CHECK(fs::is_regular_file(decisionPath));
        const auto decParsed = parseJson(readFileText(decisionPath));
        CC_CHECK(decParsed.has_value() && decParsed->isObject());
        CC_CHECK(decParsed->find("sessionId")->asString() == "sess-offline-1");
        CC_CHECK(decParsed->find("approvalId")->asString() == "../ap/offline:7");
        CC_CHECK(decParsed->find("decision")->asString() == "approve");
        CC_CHECK(!state.live.aiSessionFeedback.empty());

        // aiSessionFocusWindow offline -> graceful degradation message
        JsonValue focusPayload = JsonValue::object();
        focusPayload.set("sessionId", "sess-offline-1");
        offlineCallbacks.onExtensionCommand("aiSessionFocusWindow", focusPayload);
        CC_CHECK(state.live.aiSessionFeedback.find("离线") != std::string::npos);

        // imAggregatorConfigure offline -> persists ImAggregator to settings.json
        state.store.settings().imAggregator.mergeWindowSeconds = 20;
        state.store.settings().imAggregator.privacyMode = true;
        state.store.syncToRaw();
        offlineCallbacks.onExtensionCommand("imAggregatorConfigure", state.store.settings().imAggregator.toJson());
        const auto afterImParsed = parseJson(readFileText(offlineData / "settings.json"));
        CC_CHECK(afterImParsed.has_value() && afterImParsed->isObject());
        const auto* savedIm = afterImParsed->find("ImAggregator");
        CC_CHECK(savedIm && savedIm->isObject() && savedIm->find("mergeWindowSeconds") &&
                 savedIm->find("mergeWindowSeconds")->asNumber() == 20.0);
        CC_CHECK(savedIm->find("privacyMode") && savedIm->find("privacyMode")->asBool() == true);

        // imAggregatorFocusWindow offline -> explicit offline hint
        JsonValue imFocusOffline = JsonValue::object();
        imFocusOffline.set("id", "wechat:alice");
        imFocusOffline.set("source", "wechat");
        offlineCallbacks.onExtensionCommand("imAggregatorFocusWindow", imFocusOffline);
        CC_CHECK(state.live.imFeedback.find("离线") != std::string::npos);
    }

    // 4. Online end-to-end flow: IPC dispatch, snapshot sync (settingsDark & clipboardHotkeyActive), server rejection
    {
        std::vector<std::string> sentCommands;
        bool rejectNextUpdate = false;

        auto mockIpc = [&](std::string_view cmd, const JsonValue& val) -> IpcResponse {
            sentCommands.emplace_back(cmd);
            if (cmd == "state") {
                const auto parsed = parseJson(R"({
                    "success": true,
                    "version": "5.6.2",
                    "dataDirectory": "/tmp/mock_data",
                    "settingsDark": true,
                    "clipboardHotkeyActive": true,
                    "settings": {
                        "SettingsTheme": "System",
                        "ControlCenterStartPage": "island",
                        "ClipboardHotkey": "Ctrl+Shift+V"
                    }
                })");
                return {true, {}, *parsed, false};
            }
            if (cmd == "aiSessionRefresh") {
                const auto parsed = parseJson(R"({
                    "success": true,
                    "aiSessions": {
                        "summary": {
                            "activeCount": 2,
                            "awaitingApprovalCount": 1,
                            "unreadCount": 1,
                            "totalInputTokens": 4000,
                            "totalOutputTokens": 1200
                        }
                    }
                })");
                return {true, {}, *parsed, false};
            }
            if (cmd == "aiSessionFocusWindow") {
                JsonValue resp = JsonValue::object();
                resp.set("success", true);
                resp.set("matchedBy", "pid");
                resp.set("message", "已回跳至目标窗口");
                return {true, {}, std::move(resp), false};
            }
            if (cmd == "imAggregatorFocusWindow") {
                JsonValue resp = JsonValue::object();
                resp.set("success", true);
                resp.set("matchedBy", "process_name");
                resp.set("message", "已置顶微信窗口");
                return {true, {}, std::move(resp), false};
            }
            if (cmd == "aiSessionApprovalDecision") {
                JsonValue resp = JsonValue::object();
                resp.set("success", true);
                resp.set("decision", "approve");
                resp.set("message", "已批准工具操作");
                return {true, {}, std::move(resp), false};
            }
            if (cmd == "update" && rejectNextUpdate) {
                return {false, "该快捷键已被其他功能占用，请更换组合", JsonValue::object(), false};
            }
            if (cmd == "collectLogs") {
                JsonValue resp = JsonValue::object();
                resp.set("success", true);
                resp.set("path", "/tmp/mock_data/dotisle-diagnostics.json");
                return {true, {}, std::move(resp), false};
            }
            (void)val;
            JsonValue ok = JsonValue::object();
            ok.set("success", true);
            return {true, {}, std::move(ok), false};
        };

        ControlCenterState state{};
        RuntimeBridge bridge(state, mockIpc, root / "online_data");
        bridge.bootstrap();

        CC_CHECK(state.live.connected);
        CC_CHECK(state.themeMode == ThemeMode::Dark); // SettingsTheme=System + settingsDark=true
        CC_CHECK(state.activePage == PageId::Island);
        CC_CHECK(state.live.clipboardHotkeyActiveKnown && state.live.clipboardHotkeyActive);

        // Server rejects hotkey conflict -> surfaces error into hotkeyConflictMessage
        rejectNextUpdate = true;
        auto callbacks = bridge.makeCallbacks();
        callbacks.onSettingChanged("QuickReminderHotkey", JsonValue("Ctrl+Shift+V"));
        CC_CHECK(state.hotkeyConflictMessage == "该快捷键已被其他功能占用，请更换组合");

        // collectLogs online -> updates lastDiagnosticsPath and banner
        callbacks.onSystemCommand("collectLogs", JsonValue(nullptr));
        CC_CHECK(state.live.lastDiagnosticsPath == "/tmp/mock_data/dotisle-diagnostics.json");

        // Async polled response: offline response preserves existing settings store and marks disconnected
        const auto prevStartPage = state.store.settings().controlCenterStartPage;
        CC_CHECK(!bridge.applyPolledResponse(IpcResponse{false, "offline", JsonValue::object(), true}));
        CC_CHECK(!state.live.connected);
        CC_CHECK(state.store.settings().controlCenterStartPage == prevStartPage);

        // Async polled response: online response merges snapshot and updates theme
        const auto polledPayload = parseJson(R"({
            "success": true,
            "version": "5.6.3",
            "settingsDark": false,
            "settings": {
                "SettingsTheme": "Light",
                "ControlCenterStartPage": "timers"
            }
        })");
        CC_CHECK(polledPayload.has_value());
        bool changed = false;
        CC_CHECK(bridge.applyPolledResponse(IpcResponse{true, {}, *polledPayload, false}, &changed));
        CC_CHECK(changed);
        CC_CHECK(state.live.connected);
        CC_CHECK(state.themeMode == ThemeMode::Light);
        CC_CHECK(state.store.settings().controlCenterStartPage == "timers");

        // Identical polled payload while already connected reports changed == false (avoids redundant redraw)
        changed = true;
        CC_CHECK(bridge.applyPolledResponse(IpcResponse{true, {}, *polledPayload, false}, &changed));
        CC_CHECK(!changed);

        // Transitioning back offline reports changed == true; repeated offline poll reports changed == false
        changed = false;
        CC_CHECK(!bridge.applyPolledResponse(IpcResponse{false, "offline", JsonValue::object(), true}, &changed));
        CC_CHECK(changed);
        changed = true;
        CC_CHECK(!bridge.applyPolledResponse(IpcResponse{false, "offline", JsonValue::object(), true}, &changed));
        CC_CHECK(!changed);

        // aiSessionRefresh online -> applies live AI session snapshot
        callbacks.onActionCommand("aiSessionRefresh");
        CC_CHECK(state.live.aiSessionActiveCount == 2);
        CC_CHECK(state.live.aiSessionApprovalCount == 1);
        CC_CHECK(state.live.aiSessionTotalTokens == 5200);

        // aiSessionApprovalDecision & aiSessionFocusWindow online -> updates aiSessionFeedback
        JsonValue onlineDec = JsonValue::object();
        onlineDec.set("sessionId", "sess-1");
        onlineDec.set("approvalId", "ap-1");
        onlineDec.set("decision", "approve");
        callbacks.onExtensionCommand("aiSessionApprovalDecision", onlineDec);
        CC_CHECK(state.live.aiSessionFeedback.find("批准") != std::string::npos);

        JsonValue onlineFocus = JsonValue::object();
        onlineFocus.set("sessionId", "sess-1");
        callbacks.onExtensionCommand("aiSessionFocusWindow", onlineFocus);
        CC_CHECK(state.live.aiSessionFeedback.find("pid") != std::string::npos);

        // imAggregatorFocusWindow online -> updates imFeedback with matchedBy
        JsonValue onlineImFocus = JsonValue::object();
        onlineImFocus.set("id", "wechat:alice");
        onlineImFocus.set("source", "wechat");
        callbacks.onExtensionCommand("imAggregatorFocusWindow", onlineImFocus);
        CC_CHECK(state.live.imFeedback == "已置顶微信窗口");
    }

    // 7. --warm CLI flag parsing, pendingPage routing + pageSeen ack + dedup, launchIsland & renderRetry
    {
        // 7a. parseControlCenterArgs
        {
            const auto opts = parseControlCenterArgs({"DotIsle.Center.Native.exe", "--warm", "--data-dir", "/tmp/d"});
            CC_CHECK(opts.warm);
            CC_CHECK(opts.dataDir == "/tmp/d");
            const auto optsEq = parseControlCenterArgs({"app", "--data-dir=/tmp/e"});
            CC_CHECK(!optsEq.warm);
            CC_CHECK(optsEq.dataDir == "/tmp/e");
        }

        // 7b. resolvePendingPageRoute covers canonical and legacy deep-link routes
        {
            const auto rTodos = resolvePendingPageRoute("todos");
            CC_CHECK(rTodos.page == PageId::FocusClipboard && rTodos.inboxFilter == InboxFilter::Todo);
            const auto rNotif = resolvePendingPageRoute("notifications");
            CC_CHECK(rNotif.page == PageId::NotificationsDevices && rNotif.inboxFilter == InboxFilter::Notice);
            const auto rFocus = resolvePendingPageRoute("focus");
            CC_CHECK(rFocus.page == PageId::FocusClipboard && rFocus.inboxFilter == InboxFilter::Timer);
            const auto rTimers = resolvePendingPageRoute("timers");
            CC_CHECK(rTimers.page == PageId::FocusClipboard && rTimers.inboxFilter == InboxFilter::Timer);
            const auto rSettings = resolvePendingPageRoute("settings");
            CC_CHECK(rSettings.page == PageId::System && !rSettings.inboxFilter.has_value());
            const auto rIsland = resolvePendingPageRoute("island");
            CC_CHECK(rIsland.page == PageId::Island);
            const auto rWidgets = resolvePendingPageRoute("widgets");
            CC_CHECK(rWidgets.page == PageId::Widgets);
            const auto rMusic = resolvePendingPageRoute("music");
            CC_CHECK(rMusic.page == PageId::MusicLyrics);
            const auto rAppear = resolvePendingPageRoute("appearance");
            CC_CHECK(rAppear.page == PageId::Island);
            const auto rAi = resolvePendingPageRoute("ai");
            CC_CHECK(rAi.page == PageId::AiQuota);
            const auto rMail = resolvePendingPageRoute("mail");
            CC_CHECK(rMail.page == PageId::MailVerify);
            const auto rHealth = resolvePendingPageRoute("health");
            CC_CHECK(rHealth.page == PageId::HealthReminders);
            const auto rEmpty = resolvePendingPageRoute("");
            CC_CHECK(rEmpty.page == PageId::Island && !rEmpty.inboxFilter.has_value());
        }

        // 7c. pendingPage consumption -> routes page, invokes showWindow, sends pageSeen, deduplicates requestId
        ControlCenterState state{};
        std::vector<std::uint64_t> seenAckIds;
        int renderRetryCalls = 0;
        int showWindowCalls = 0;
        int launchIslandCalls = 0;

        auto ipcSend = [&](std::string_view cmd, const JsonValue& value) -> IpcResponse {
            if (cmd == "pageSeen") {
                if (const auto* rid = value.find("requestId"); rid && rid->isNumber()) {
                    seenAckIds.push_back(static_cast<std::uint64_t>(rid->asNumber()));
                }
                return IpcResponse{true, {}, JsonValue::object(), false};
            }
            if (cmd == "renderRetry") {
                ++renderRetryCalls;
                JsonValue p = JsonValue::object();
                p.set("success", true);
                p.set("message", "已重新初始化渲染管线");
                return IpcResponse{true, {}, std::move(p), false};
            }
            return IpcResponse{true, {}, JsonValue::object(), false};
        };

        PlatformOps ops{};
        ops.showWindow = [&]() { ++showWindowCalls; };
        ops.launchIsland = [&](std::string&) {
            ++launchIslandCalls;
            return true;
        };

        RuntimeBridge bridge(state, ipcSend, root / "contract_data", ops);
        const auto deepLinkPayload = parseJson(R"({
            "success": true,
            "pendingPage": "todos",
            "pendingRequestId": 1001,
            "renderHealth": {
                "tripped": true,
                "failures": 3,
                "lastError": "D2DERR_RECREATE_TARGET"
            }
        })");
        CC_CHECK(deepLinkPayload.has_value());
        bool changed = false;
        CC_CHECK(bridge.applyPolledResponse(IpcResponse{true, {}, *deepLinkPayload, false}, &changed));
        CC_CHECK(changed);
        CC_CHECK(state.activePage == PageId::FocusClipboard);
        CC_CHECK(state.inboxFilter == InboxFilter::Todo);
        CC_CHECK(showWindowCalls == 1);
        CC_CHECK(seenAckIds.size() == 1 && seenAckIds[0] == 1001);
        CC_CHECK(state.live.renderHealth.tripped);
        CC_CHECK(state.live.renderHealth.failures == 3);

        // Re-receiving the exact same pendingRequestId does NOT re-trigger navigation or pageSeen
        CC_CHECK(bridge.applyPolledResponse(IpcResponse{true, {}, *deepLinkPayload, false}, &changed));
        CC_CHECK(showWindowCalls == 1);
        CC_CHECK(seenAckIds.size() == 1);

        // A new pendingRequestId with an empty pendingPage still wakes the window and sends pageSeen
        const auto wakeOnlyPayload = parseJson(R"({
            "success": true,
            "pendingPage": "",
            "pendingRequestId": 1002
        })");
        CC_CHECK(wakeOnlyPayload.has_value());
        CC_CHECK(bridge.applyPolledResponse(IpcResponse{true, {}, *wakeOnlyPayload, false}, &changed));
        CC_CHECK(showWindowCalls == 2);
        CC_CHECK(seenAckIds.size() == 2 && seenAckIds[1] == 1002);
        CC_CHECK(state.activePage == PageId::FocusClipboard);

        // renderRetry command calls island-core renderRetry and clears tripped state
        auto callbacks = bridge.makeCallbacks();
        callbacks.onSystemCommand("renderRetry", JsonValue(nullptr));
        CC_CHECK(renderRetryCalls == 1);
        CC_CHECK(!state.live.renderHealth.tripped);
        CC_CHECK(state.live.renderHealth.failures == 0);
        CC_CHECK(!state.systemStatusBanner.empty());

        // launchIsland command invokes PlatformOps::launchIsland
        callbacks.onSystemCommand("launchIsland", JsonValue(nullptr));
        CC_CHECK(launchIslandCalls == 1);
        CC_CHECK(!state.systemStatusBanner.empty());

        // Offline poll resets stale live connected/renderHealth fields instead of keeping fake data
        state.live.title = "Track";
        state.live.isPlaying = true;
        state.live.renderHealth.tripped = true;
        CC_CHECK(!bridge.applyPolledResponse(IpcResponse{false, "offline", JsonValue::object(), true}));
        CC_CHECK(!state.live.connected);
        CC_CHECK(state.live.title.empty());
        CC_CHECK(!state.live.isPlaying);
        CC_CHECK(!state.live.renderHealth.tripped);
    }

    // 8. en-US localization of runtime banners & feedback (zero CJK leakage)
    {
        const fs::path localesDir = locateRepoLocalesDir();
        CC_CHECK(!localesDir.empty());
        CC_CHECK(i18n::loadFromLocalesDir(localesDir));

        const fs::path enData = root / "en_us_data";
        fs::create_directories(enData, ec);
        {
            std::ofstream ofs(enData / "settings.json");
            ofs << R"({"Language": "en-US", "SettingsTheme": "Light"})";
        }

        PlatformOps ops{};
        ops.writeAutoStart = [](bool) { return true; };
        ops.readAutoStart = []() -> std::optional<bool> { return false; };
        ops.launchIsland = [](std::string&) { return true; };
        ops.pickBackupSavePath = [&](const fs::path&, const std::string&) -> std::optional<fs::path> {
            return enData / "exported_backup.json";
        };

        ControlCenterState state{};
        RuntimeBridge bridge(
            state,
            [](std::string_view, const JsonValue&) { return IpcResponse{false, "offline", JsonValue::object(), true}; },
            enData, ops);
        bridge.bootstrap();
        CC_CHECK(state.store.settings().language == "en-US");
        CC_CHECK(i18n::currentLocale() == "en-US");

        auto cb = bridge.makeCallbacks();

        // AutoStart offline banner
        state.store.settings().autoStart = true;
        cb.onSettingChanged("AutoStart", JsonValue(true));
        CC_CHECK(!state.systemStatusBanner.empty() && !containsCjk(state.systemStatusBanner));

        // Diagnostics export offline banner
        cb.onSystemCommand("collectLogs", JsonValue(nullptr));
        CC_CHECK(!state.systemStatusBanner.empty() && !containsCjk(state.systemStatusBanner));

        // Launch island banner
        cb.onSystemCommand("launchIsland", JsonValue(nullptr));
        CC_CHECK(!state.systemStatusBanner.empty() && !containsCjk(state.systemStatusBanner));

        // Backup export banner
        cb.onSystemCommand("backupExport", JsonValue(nullptr));
        CC_CHECK(!state.backupStatusMessage.empty() && !containsCjk(state.backupStatusMessage));

        // AI session offline focus feedback
        JsonValue focusPayload = JsonValue::object();
        focusPayload.set("sessionId", "sess-en-1");
        cb.onExtensionCommand("aiSessionFocusWindow", focusPayload);
        CC_CHECK(!state.live.aiSessionFeedback.empty() && !containsCjk(state.live.aiSessionFeedback));

        // IM aggregator offline focus feedback
        JsonValue imFocus = JsonValue::object();
        imFocus.set("id", "wechat:bob");
        imFocus.set("source", "wechat");
        cb.onExtensionCommand("imAggregatorFocusWindow", imFocus);
        CC_CHECK(!state.live.imFeedback.empty() && !containsCjk(state.live.imFeedback));
    }

    // 9. std::filesystem exception safety on abnormal / invalid paths (must never throw filesystem_error)
    {
        const fs::path blockingFile = root / "not_a_directory_file";
        {
            std::ofstream ofs(blockingFile, std::ios::binary | std::ios::trunc);
            ofs << "blocker";
        }
        // Using a regular file as a parent directory triggers ENOTDIR on POSIX and invalid path errors on Windows.
        const fs::path impossibleExeDir = blockingFile / "nested_child";
        const std::string longSegment(300, 'x');
        const fs::path absurdPath = root / longSegment / longSegment / longSegment / longSegment;

        bool threw = false;
        try {
            const auto resolved1 = resolveDataDirectory(impossibleExeDir, {}, {}, root / "appdata_fallback");
            CC_CHECK(resolved1 == root / "appdata_fallback" / "DotIsle" / "V3");

            const auto resolved2 = resolveDataDirectory(absurdPath, {}, {}, root / "appdata_fallback");
            CC_CHECK(resolved2 == root / "appdata_fallback" / "DotIsle" / "V3");

            ControlCenterState dummyState{};
            CC_CHECK(!writeOfflineDiagnosticsFile(dummyState, impossibleExeDir).has_value());

            PlatformOps nativeOps = makeNativePlatformOps(impossibleExeDir, nullptr);
            std::string msg;
            CC_CHECK(!nativeOps.launchUpdater(msg));
            CC_CHECK(!msg.empty());
            msg.clear();
            CC_CHECK(!nativeOps.launchIsland(msg));
            CC_CHECK(!msg.empty());
            CC_CHECK(!nativeOps.openDirectory(impossibleExeDir));
        } catch (...) {
            threw = true;
        }
        CC_CHECK(!threw);
    }

    // 10. AsyncBridgeWorker offloading: slow/offline IPC latency regression + applyCommandResult reconciliation
    {
        using namespace std::chrono_literals;
        const fs::path asyncData = root / "async_offload_data";
        fs::create_directories(asyncData, ec);

        auto slowOfflineIpc = [](std::string_view, const JsonValue&) -> IpcResponse {
            std::this_thread::sleep_for(60ms);
            return IpcResponse{false, "offline", JsonValue::object(), true};
        };

        // 10a. Baseline synchronous path (no AsyncBridgeWorker): blocks caller >= 55ms
        {
            ControlCenterState syncState{};
            syncState.store.settings().language = "zh-CN";
            RuntimeBridge syncBridge(syncState, slowOfflineIpc, asyncData / "sync");
            auto syncCb = syncBridge.makeCallbacks();
            const auto t0 = std::chrono::steady_clock::now();
            syncCb.onExtensionCommand("setPomodoroConfig", JsonValue::object());
            const auto elapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            CC_CHECK(elapsedMs >= 50);
        }

        // 10b. AsyncBridgeWorker attached: all UI commands return in < 15ms and reconcile via applyCommandResult
        {
            ControlCenterState asyncState{};
            asyncState.store.settings().language = "zh-CN";

            std::atomic<int> resultNotified{0};
            std::atomic<int> bgCalls{0};
            AsyncBridgeConfig cfg{};
            cfg.debounceDelay = 20ms;
            cfg.autoStartPoll = false;
            AsyncBridgeCallbacks wCbs{};
            wCbs.onCommandResult = [&]() { resultNotified.fetch_add(1, std::memory_order_relaxed); };

            AsyncBridgeWorker worker(
                [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                    std::this_thread::sleep_for(40ms);
                    bgCalls.fetch_add(1, std::memory_order_relaxed);
                    if (cmd == "aiSessionApprovalDecision") {
                        return IpcResponse{false, "offline", JsonValue::object(), true};
                    }
                    if (cmd == "collectLogs") {
                        return IpcResponse{false, "offline", JsonValue::object(), true};
                    }
                    if (cmd == "reloadPlugins") {
                        return IpcResponse{false, "offline", JsonValue::object(), true};
                    }
                    return IpcResponse{true, {}, JsonValue::object(), false};
                },
                std::move(wCbs), cfg);

            RuntimeBridge asyncBridge(asyncState, slowOfflineIpc, asyncData / "async");
            asyncBridge.setAsyncWorker(&worker);
            auto cb = asyncBridge.makeCallbacks();

            const auto t0 = std::chrono::steady_clock::now();
            // Coalesced extension slider mutations
            for (int i = 0; i < 5; ++i) {
                JsonValue p = JsonValue::object();
                p.set("reminderLeadMinutes", 5 + i);
                cb.onExtensionCommand("setCalendarConfig", p);
            }
            // Ordered commands: hotkey, reloadPlugins, offline AI decision, collectLogs
            cb.onSettingChanged("IslandToggleVisibleHotkey", JsonValue("Ctrl+Alt+D"));
            cb.onExtensionCommand("reloadPlugins", JsonValue(nullptr));
            JsonValue dec = JsonValue::object();
            dec.set("sessionId", "sess-async");
            dec.set("approvalId", "ap-async");
            dec.set("decision", "approve");
            cb.onExtensionCommand("aiSessionApprovalDecision", dec);
            cb.onSystemCommand("collectLogs", JsonValue(nullptr));

            const auto submitMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            // Entire burst of 9 UI-thread commands must return well under a single 40ms IPC round-trip
            CC_CHECK(submitMs < 20);

            worker.flush();
            asyncBridge.setAsyncWorker(nullptr);
            worker.stop();

            const auto completed = worker.takeCompletedCommands();
            CC_CHECK(completed.size() == 4);
            for (const auto& res : completed) {
                asyncBridge.applyCommandResult(res);
            }
            // Offline AI decision file written on worker thread and reconciled to feedback
            CC_CHECK(fs::exists(asyncData / "async" / "ai-sessions"));
            CC_CHECK(!asyncState.live.aiSessionFeedback.empty());
            // Offline diagnostics export completed and surfaced status banner with Info severity
            CC_CHECK(!asyncState.systemStatusBanner.empty());
            CC_CHECK(asyncState.systemStatusBannerSeverity == StatusBannerSeverity::Info);
            CC_CHECK(resultNotified.load() >= 4);
            CC_CHECK(bgCalls.load() >= 5);
        }
    }

    // URL allowlist validation, openUrl dispatch, updateReview, and gesturePractice command handling
    {
        CC_CHECK(isAllowedExternalUrl("https://github.com/Heiamer/DotIsle/issues"));
        CC_CHECK(isAllowedExternalUrl("ms-settings:privacy-notifications"));
        CC_CHECK(isAllowedExternalUrl("ms-settings:notifications"));
        CC_CHECK(!isAllowedExternalUrl("http://github.com/Heiamer/DotIsle/issues"));
        CC_CHECK(!isAllowedExternalUrl("file:///C:/Windows/System32/cmd.exe"));
        CC_CHECK(!isAllowedExternalUrl("ms-settings:windowsupdate"));
        CC_CHECK(!isAllowedExternalUrl("javascript:alert(1)"));
        CC_CHECK(!isAllowedExternalUrl("https://user@evil.example/issues"));
        CC_CHECK(!isAllowedExternalUrl("https://github.com/Heiamer/DotIsle/issues --arg"));
        CC_CHECK(!isAllowedExternalUrl(""));

        ControlCenterState st{};
        std::vector<std::string> openedUrls;
        PlatformOps ops{};
        ops.openUrl = [&](std::string_view url) {
            openedUrls.emplace_back(url);
            return true;
        };
        auto ipc = [](std::string_view cmd, const JsonValue& val) -> IpcResponse {
            if (cmd == "updateReview") {
                auto payload = parseJson(R"json({
                    "version": "5.7.0",
                    "releaseNotes": "Wave 4 changelog notes"
                })json");
                return IpcResponse{true, {}, *payload, false};
            }
            if (cmd == "gesturePractice") {
                const std::string act =
                    (val.isObject() && val.find("action") != nullptr) ? val.find("action")->asString() : "";
                if (act == "start") {
                    auto payload = parseJson(R"json({
                        "practice": {"id": "cc-onboarding", "index": 0, "total": 5, "step": "clickExpand"}
                    })json");
                    return IpcResponse{true, {}, *payload, false};
                }
                return IpcResponse{true, {}, JsonValue::object(), false};
            }
            return IpcResponse{false, "offline", JsonValue::object(), true};
        };

        RuntimeBridge bridge(st, ipc, root / "url-test", ops);
        auto cb = bridge.makeCallbacks();

        // Allowlisted URLs succeed; disallowed URL is blocked before reaching PlatformOps::openUrl
        cb.onSystemCommand("openUrl", JsonValue("https://github.com/Heiamer/DotIsle/issues"));
        cb.onSystemCommand("openUrl", JsonValue("ms-settings:privacy-notifications"));
        cb.onSystemCommand("openUrl", JsonValue("ms-settings:arbitrary"));
        CC_CHECK(openedUrls.size() == 2);
        CC_CHECK(openedUrls[0] == "https://github.com/Heiamer/DotIsle/issues");
        CC_CHECK(openedUrls[1] == "ms-settings:privacy-notifications");
        CC_CHECK(st.systemStatusBannerSeverity == StatusBannerSeverity::Error);

        // updateReview populates releaseNotes and expands the changelog block
        cb.onSystemCommand("updateReview", JsonValue(nullptr));
        CC_CHECK(st.live.softwareUpdate.releaseNotes == "Wave 4 changelog notes");
        CC_CHECK(st.releaseNotesExpanded);

        // gesturePractice start & skip
        JsonValue startPayload = JsonValue::object();
        startPayload.set("id", "cc-onboarding");
        startPayload.set("action", "start");
        cb.onSystemCommand("gesturePractice", startPayload);
        CC_CHECK(st.live.gesturePractice.active);
        CC_CHECK(st.live.gesturePractice.step == "clickExpand");

        JsonValue skipPayload = JsonValue::object();
        skipPayload.set("id", "cc-onboarding");
        skipPayload.set("action", "skip");
        cb.onSystemCommand("gesturePractice", skipPayload);
        CC_CHECK(!st.live.gesturePractice.active);
        CC_CHECK(st.store.settings().gestureTutorialSeen);
        CC_CHECK(st.store.settings().gesturePracticeSeen);
    }

    // 11. CLI --page parsing, bootstrap initialPageOverride, and high-DPI initial window sizing
    {
        const auto optsEq = parseControlCenterArgs({"--warm", "--page=widgets", "--data-dir=C:\\DotIsle\\Data"});
        CC_CHECK(optsEq.warm);
        CC_CHECK(optsEq.initialPage == "widgets");
        CC_CHECK(optsEq.dataDir == std::filesystem::path("C:\\DotIsle\\Data"));

        const auto optsSep = parseControlCenterArgs({"--page", "todos"});
        CC_CHECK(!optsSep.warm);
        CC_CHECK(optsSep.initialPage == "todos");

        ControlCenterState st{};
        RuntimeBridge bridge(st, nullptr, root / "cli-page-test", PlatformOps{});
        bridge.bootstrap(false, "widgets");
        CC_CHECK(st.activePage == PageId::Widgets);

        bridge.bootstrap(false, "todos");
        CC_CHECK(st.activePage == PageId::FocusClipboard);
        CC_CHECK(st.inboxFilter == InboxFilter::Todo);

        // High-DPI window sizing scales 1200x780 DIP and clamps safely to monitor work area
        const auto sz100 = computeInitialWindowClientSizePx(96.0f, 1920, 1040);
        CC_CHECK(sz100.width == 1200 && sz100.height == 780);

        const auto sz150 = computeInitialWindowClientSizePx(144.0f, 2560, 1400);
        CC_CHECK(sz150.width == 1800 && sz150.height == 1170);

        const auto sz200 = computeInitialWindowClientSizePx(192.0f, 3840, 2100);
        CC_CHECK(sz200.width == 2400 && sz200.height == 1560);

        const auto szSmall = computeInitialWindowClientSizePx(96.0f, 1280, 720);
        CC_CHECK(szSmall.width <= 1280 - 48 && szSmall.height <= 720 - 64);
        CC_CHECK(szSmall.width >= 680 && szSmall.height >= 500);
    }

    fs::remove_all(root, ec);
    std::cout << "runtime_bridge_test PASSED\n";
    return 0;
}
