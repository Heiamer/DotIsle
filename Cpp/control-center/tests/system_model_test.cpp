#include "cc/system_model.h"
#include "../../island-core/include/center_launch.h"

#include "test_check.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    using namespace dotisle::cc;
    using namespace dotisle::launch;

    // 1. Hotkey catalog covers all 5 real island-core slots
    {
        const auto& catalog = hotkeyCatalog();
        CC_CHECK(catalog.size() == 5);
        CC_CHECK(findHotkeySpec("QuickReminderHotkey") != nullptr);
        CC_CHECK(findHotkeySpec("IslandExpandHotkey") != nullptr);
        CC_CHECK(findHotkeySpec("IslandToggleVisibleHotkey") != nullptr);
        CC_CHECK(findHotkeySpec("IslandCycleHotkey") != nullptr);
        CC_CHECK(findHotkeySpec("ClipboardHotkey") != nullptr);
        CC_CHECK(findHotkeySpec("NonExistentHotkey") == nullptr);
        CC_CHECK(defaultHotkeyForKey("ClipboardHotkey") == "Ctrl+Shift+V");
        CC_CHECK(defaultHotkeyForKey("QuickReminderHotkey").empty());
    }

    // 2. Hotkey normalization & validation
    {
        auto emptyRes = normalizeHotkeyCombo("   ");
        CC_CHECK(emptyRes.has_value() && emptyRes->empty());

        auto norm1 = normalizeHotkeyCombo("ctrl + shift + v");
        CC_CHECK(norm1.has_value() && *norm1 == "Ctrl+Shift+V");

        auto norm2 = normalizeHotkeyCombo("alt+control+9");
        CC_CHECK(norm2.has_value() && *norm2 == "Ctrl+Alt+9");

        auto norm3 = normalizeHotkeyCombo("win+shift+f12");
        CC_CHECK(norm3.has_value() && *norm3 == "Shift+Win+F12");

        // Unsupported main keys rejected by island-core Shortcut::parse
        CC_CHECK(!normalizeHotkeyCombo("Ctrl+Alt+Space").has_value());
        // Missing modifier should be rejected
        CC_CHECK(!normalizeHotkeyCombo("V").has_value());
        // Modifier-only should be rejected
        CC_CHECK(!normalizeHotkeyCombo("Ctrl+Shift").has_value());
        // Unknown key token should be rejected
        CC_CHECK(!normalizeHotkeyCombo("Ctrl+FooBarKey").has_value());
    }

    // 3. Cross-slot hotkey conflict detection
    {
        HotkeyConfig cfg{};
        cfg.quickReminder = "Ctrl+Alt+N";
        cfg.islandExpand = "Ctrl+Alt+E";
        cfg.clipboard = "Ctrl+Shift+V";

        // Same slot re-assignment is not a conflict
        auto selfCheck = checkHotkeyConflict(cfg, "QuickReminderHotkey", "Ctrl+Alt+N");
        CC_CHECK(!selfCheck.hasConflict);

        // Assigning another slot's combo triggers conflict
        auto conflict = checkHotkeyConflict(cfg, "IslandCycleHotkey", "ctrl+alt+e");
        CC_CHECK(conflict.hasConflict);
        CC_CHECK(conflict.conflictingKey == "IslandExpandHotkey");
        CC_CHECK(!conflict.message.empty());

        // Clearing combo never conflicts
        auto clearCheck = checkHotkeyConflict(cfg, "IslandCycleHotkey", "");
        CC_CHECK(!clearCheck.hasConflict);
    }

    // 4. Hotkey status badges & preset cycling
    {
        CC_CHECK(formatHotkeyStatusBadge("", false, false) == "未设置");
        CC_CHECK(formatHotkeyStatusBadge("Ctrl+Shift+V", true, true) == "已生效");
        CC_CHECK(formatHotkeyStatusBadge("Ctrl+Shift+V", false, true) == "未生效");
        CC_CHECK(formatHotkeyStatusBadge("Ctrl+Shift+V", false, false) == "已配置");
        CC_CHECK(formatHotkeyStatusBadge("Ctrl+Shift+V", true, true, "conflict") == "冲突");

        const auto next1 = nextPresetHotkeyForKey("QuickReminderHotkey", "");
        CC_CHECK(!next1.empty());
        const auto next2 = nextPresetHotkeyForKey("QuickReminderHotkey", next1);
        CC_CHECK(next2 != next1);

        // Exhaustively verify every preset across all 5 slots parses validly under
        // island-core Shortcut::parse rules (A-Z, 0-9, F1-F24; never Space or Tab).
        for (const auto& spec : hotkeyCatalog()) {
            if (!spec.defaultCombo.empty()) {
                const auto defNorm = normalizeHotkeyCombo(spec.defaultCombo);
                CC_CHECK(defNorm.has_value() && !defNorm->empty());
            }
            if (!spec.suggestedPreset.empty()) {
                const auto recNorm = normalizeHotkeyCombo(spec.suggestedPreset);
                CC_CHECK(recNorm.has_value() && !recNorm->empty());
            }
            std::string cur;
            for (int step = 0; step < 5; ++step) {
                cur = nextPresetHotkeyForKey(spec.key, cur);
                CC_CHECK(!cur.empty());
                const auto norm = normalizeHotkeyCombo(cur);
                CC_CHECK(norm.has_value() && *norm == cur);
                CC_CHECK(cur.find("Space") == std::string::npos);
                CC_CHECK(cur.find("Tab") == std::string::npos);
            }
        }
        // Explicitly reject previously broken presets
        CC_CHECK(!normalizeHotkeyCombo("Alt+Space").has_value());
        CC_CHECK(!normalizeHotkeyCombo("Ctrl+Alt+Tab").has_value());
    }

    // 5. Software update state helpers & channel locking
    {
        CC_CHECK(!isUpdateChannelLocked("idle"));
        CC_CHECK(!isUpdateChannelLocked("available"));
        CC_CHECK(!isUpdateChannelLocked("failed"));
        CC_CHECK(isUpdateChannelLocked("checking"));
        CC_CHECK(isUpdateChannelLocked("downloading"));
        CC_CHECK(isUpdateChannelLocked("verifying"));
        CC_CHECK(isUpdateChannelLocked("applying"));
        CC_CHECK(isUpdateChannelLocked("restarting"));

        SoftwareUpdateState dl{};
        dl.phase = "downloading";
        dl.version = "v5.7.0";
        dl.receivedBytes = 5 * 1024 * 1024;
        dl.totalBytes = 10 * 1024 * 1024;
        CC_CHECK(std::abs(updateProgressFraction(dl) - 0.5f) < 0.01f);
        CC_CHECK(updatePrimaryAction("downloading").command == "updateCancel");
        CC_CHECK(updatePrimaryAction("available").command == "updateDownload");
        CC_CHECK(updatePrimaryAction("ready").command == "updateInstall");
        CC_CHECK(updatePrimaryAction("idle").command == "updateCheck");
        CC_CHECK(!updateStatusTitle("available", "v5.7.0").empty());
        CC_CHECK(!updateStatusDetail(dl).empty());

        // JSON parsing of softwareUpdate payload
        const auto parsed = parseJson(R"json({
            "phase": "ready",
            "version": "v5.8.0",
            "message": "更新包已校验完毕",
            "receivedBytes": 20971520,
            "totalBytes": 20971520
        })json");
        CC_CHECK(parsed.has_value());
        const auto st = SoftwareUpdateState::fromJson(*parsed);
        CC_CHECK(st.phase == "ready");
        CC_CHECK(st.version == "v5.8.0");
        CC_CHECK(st.receivedBytes == 20971520);
        CC_CHECK(std::abs(updateProgressFraction(st) - 1.0f) < 0.001f);
    }

    // 6. Start page, channel & source normalization
    {
        // All 9 canonical active pages
        CC_CHECK(normalizeStartPage("island") == "island");
        CC_CHECK(normalizeStartPage("island_core") == "island");
        CC_CHECK(normalizeStartPage("focus_clipboard") == "focus_clipboard");
        CC_CHECK(normalizeStartPage("widgets") == "widgets");
        CC_CHECK(normalizeStartPage("music_lyrics") == "music_lyrics");
        CC_CHECK(normalizeStartPage("notifications_devices") == "notifications_devices");
        CC_CHECK(normalizeStartPage("ai_quota") == "ai_quota");
        CC_CHECK(normalizeStartPage("mail_verify") == "mail_verify");
        CC_CHECK(normalizeStartPage("mailbox") == "mail_verify");
        CC_CHECK(normalizeStartPage("health_reminders") == "health_reminders");
        CC_CHECK(normalizeStartPage("system") == "system");

        // Legacy values are preserved losslessly for round-trip compatibility
        CC_CHECK(normalizeStartPage("overview") == "overview");
        CC_CHECK(normalizeStartPage("appearance") == "appearance");
        CC_CHECK(normalizeStartPage("integrations") == "integrations");
        CC_CHECK(normalizeStartPage("TIMERS") == "timers");
        CC_CHECK(normalizeStartPage("TODOS") == "todos");
        CC_CHECK(normalizeStartPage("focus") == "focus");
        CC_CHECK(normalizeStartPage("settings") == "settings");
        CC_CHECK(normalizeStartPage("invalid") == "island");
        CC_CHECK(normalizeStartPage("") == "island");

        // Index mapping aligns canonical & legacy values to the 9 active pages
        CC_CHECK(startPageIndex("island") == 0);
        CC_CHECK(startPageIndex("overview") == 0);
        CC_CHECK(startPageIndex("appearance") == 0);
        CC_CHECK(startPageIndex("focus_clipboard") == 1);
        CC_CHECK(startPageIndex("timers") == 1);
        CC_CHECK(startPageIndex("todos") == 1);
        CC_CHECK(startPageIndex("focus") == 1);
        CC_CHECK(startPageIndex("widgets") == 2);
        CC_CHECK(startPageIndex("music_lyrics") == 3);
        CC_CHECK(startPageIndex("notifications_devices") == 4);
        CC_CHECK(startPageIndex("integrations") == 4);
        CC_CHECK(startPageIndex("ai_quota") == 5);
        CC_CHECK(startPageIndex("mail_verify") == 6);
        CC_CHECK(startPageIndex("mailbox") == 6);
        CC_CHECK(startPageIndex("health_reminders") == 7);
        CC_CHECK(startPageIndex("system") == 8);
        CC_CHECK(startPageIndex("settings") == 8);

        CC_CHECK(startPageByIndex(-1) == "island");
        CC_CHECK(startPageByIndex(0) == "island");
        CC_CHECK(startPageByIndex(1) == "focus_clipboard");
        CC_CHECK(startPageByIndex(2) == "widgets");
        CC_CHECK(startPageByIndex(3) == "music_lyrics");
        CC_CHECK(startPageByIndex(4) == "notifications_devices");
        CC_CHECK(startPageByIndex(5) == "ai_quota");
        CC_CHECK(startPageByIndex(6) == "mail_verify");
        CC_CHECK(startPageByIndex(7) == "health_reminders");
        CC_CHECK(startPageByIndex(8) == "system");
        CC_CHECK(startPageByIndex(99) == "system");

        CC_CHECK(normalizeUpdateChannel("BETA") == "beta");
        CC_CHECK(normalizeUpdateChannel("stable") == "stable");
        CC_CHECK(normalizeUpdateChannel("nightly") == "stable");

        CC_CHECK(normalizeUpdateSource("github") == "github");
        CC_CHECK(normalizeUpdateSource("gitee") == "gitee");
        CC_CHECK(normalizeUpdateSource("unknown") == "gitcode");
    }

    // 7. Default Cutover resolution (Cpp/island-core/include/center_launch.h)
    {
        CC_CHECK(isTruthyFlag("1"));
        CC_CHECK(isTruthyFlag("true"));
        CC_CHECK(isTruthyFlag("YES"));
        CC_CHECK(isTruthyFlag(" on "));
        CC_CHECK(!isTruthyFlag("0"));
        CC_CHECK(!isTruthyFlag("false"));
        CC_CHECK(!isTruthyFlag(""));

        const std::filesystem::path fakeDir = std::filesystem::temp_directory_path() / "dotisle_cutover_test_dir";
        std::error_code ec;
        std::filesystem::remove_all(fakeDir, ec);
        std::filesystem::create_directories(fakeDir, ec);

        // Case A: Both missing -> default target points to LyricIsland.Center.exe
        {
            const auto plan = resolveControlCenterExecutable(fakeDir, L"");
            CC_CHECK(!plan.usingNative);
            CC_CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
            CC_CHECK(plan.executable.filename() == kMyGoControlCenterExe);
        }

        // Create dummy DotIsle.Center.Native.exe only -> fallback to deprecated native center
        {
            std::ofstream ofs(fakeDir / kNativeControlCenterExe);
            ofs << "native-stub";
        }
        {
            const auto plan = resolveControlCenterExecutable(fakeDir, L"");
            CC_CHECK(plan.usingNative);
            CC_CHECK(plan.reason == CenterSelectionReason::NativeFallbackMissingMyGo);
            CC_CHECK(plan.executable.filename() == kNativeControlCenterExe);
        }

        // Create dummy LyricIsland.Center.exe -> default to MyGo Control Center
        {
            std::ofstream ofs(fakeDir / kMyGoControlCenterExe);
            ofs << "mygo-stub";
        }

        // Case B: Both present & no native flag -> default to LyricIsland.Center.exe
        {
            const auto plan = resolveControlCenterExecutable(fakeDir, L"");
            CC_CHECK(!plan.usingNative);
            CC_CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
            CC_CHECK(plan.executable.filename() == kMyGoControlCenterExe);
        }

        // Case C: Both present & DOTISLE_NATIVE_CENTER=1 -> explicit opt-in to deprecated native center
        {
            const auto plan = resolveControlCenterExecutable(fakeDir, L"1");
            CC_CHECK(plan.usingNative);
            CC_CHECK(plan.reason == CenterSelectionReason::NativeExplicitFlag);
            CC_CHECK(plan.executable.filename() == kNativeControlCenterExe);
        }

        // Case D: DOTISLE_NATIVE_CENTER=0 -> MyGo default
        {
            const auto plan = resolveControlCenterExecutable(fakeDir, L"0");
            CC_CHECK(!plan.usingNative);
            CC_CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
            CC_CHECK(plan.executable.filename() == kMyGoControlCenterExe);
        }

        // Case E: Mutex key / show event name parity with Go singleinstance_windows.go
        CC_CHECK(sanitizeCenterMutexKey(L"C:\\Users\\Alice\\DotIsle\\Data") == L"c--users-alice-dotisle-data");
        CC_CHECK(centerShowEventName(L"C:\\Data") == L"Local.DotIsle.Center.Show.c--data");

        std::filesystem::remove_all(fakeDir, ec);
    }

    // Release notes parsing and fallback preservation in SoftwareUpdateState::fromJson
    {
        auto obj = parseJson(R"json({
            "phase": "available",
            "version": "5.7.0",
            "message": "发现新版本 5.7.0",
            "releaseNotes": "- 新增首次使用引导清单\n- 支持应用内查看更新日志"
        })json");
        CC_CHECK(obj.has_value());
        const auto parsed = SoftwareUpdateState::fromJson(*obj);
        CC_CHECK(parsed.phase == "available");
        CC_CHECK(parsed.version == "5.7.0");
        CC_CHECK(parsed.releaseNotes.contains("首次使用引导清单"));

        // Subsequent partial status update without releaseNotes preserves previously cached notes
        auto partial = parseJson(R"json({"phase": "ready", "version": "5.7.0"})json");
        CC_CHECK(partial.has_value());
        const auto merged = SoftwareUpdateState::fromJson(*partial, parsed);
        CC_CHECK(merged.phase == "ready");
        CC_CHECK(merged.releaseNotes == parsed.releaseNotes);
    }

    std::cout << "system_model_test PASSED\n";
    return 0;
}
