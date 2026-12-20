#include "cc/settings_store.h"

#include "test_check.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
    using namespace dotisle::cc;

    // Input JSON with both known DotIsle settings and unknown future/legacy keys
    const std::string input = R"({
        "IslandOpacity": 88,
        "CompactWidth": 295,
        "CapsuleCornerRadius": 24,
        "dockMode": "Side",
        "IslandMaterial": "LightField",
        "AlwaysOnTop": false,
        "CustomUserPlugin": { "enabled": true, "endpoint": "https://example.invalid" },
        "DesktopWidgets": [ { "id": "w1", "kind": "clock" } ],
        "WeatherCity": "上海"
    })";

    SettingsStore store;
    CC_CHECK(store.loadFromJson(input));
    CC_CHECK(store.settings().islandOpacity == 88);
    CC_CHECK(store.settings().compactWidth == 295);
    CC_CHECK(store.settings().capsuleCornerRadius == 24);
    CC_CHECK(store.settings().dockMode == "Side");
    CC_CHECK(store.settings().islandMaterial == "LightField");
    CC_CHECK(!store.settings().alwaysOnTop);

    // Mutate one setting and round-trip through disk atomically
    store.settings().islandOpacity = 94;
    store.settings().dockMode = "Taskbar";

    const auto tmpFile = std::filesystem::temp_directory_path() / "dotisle_cc_settings_test.json";
    CC_CHECK(store.saveToFile(tmpFile));

    SettingsStore reloaded;
    CC_CHECK(reloaded.loadFromFile(tmpFile));
    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);

    // Verify mutated keys updated AND all unknown keys preserved verbatim!
    CC_CHECK(reloaded.settings().islandOpacity == 94);
    CC_CHECK(reloaded.settings().dockMode == "Taskbar");
    const auto* custom = reloaded.raw().find("CustomUserPlugin");
    CC_CHECK(custom && custom->isObject());
    CC_CHECK(custom->find("enabled") && custom->find("enabled")->asBool() == true);
    const auto* widgets = reloaded.raw().find("DesktopWidgets");
    CC_CHECK(widgets && widgets->isArray() && widgets->asArray().size() == 1);
    CC_CHECK(reloaded.settings().desktopWidgets.size() == 1);
    CC_CHECK(reloaded.settings().desktopWidgets[0].id == "w1");
    CC_CHECK(reloaded.settings().desktopWidgets[0].kind == "clock");
    CC_CHECK(reloaded.settings().widgetSystemEnabled == true);
    const auto* city = reloaded.raw().find("WeatherCity");
    CC_CHECK(city && city->isString() && city->asString() == "上海");

    // Mutate widget properties and verify round-trip + unknown nested keys preserved
    reloaded.settings().widgetSystemEnabled = false;
    reloaded.settings().desktopWidgets[0].material = "couiLight";
    reloaded.settings().desktopWidgets[0].opacity = 0.72;
    reloaded.settings().desktopWidgets[0].locked = true;
    reloaded.settings().desktopWidgets[0].displayId = "DISPLAY2";
    DesktopWidgetItem couiDarkWidget{};
    couiDarkWidget.id = "w2-coui-dark";
    couiDarkWidget.kind = "music";
    couiDarkWidget.size = "medium";
    couiDarkWidget.material = "couiDark";
    reloaded.settings().desktopWidgets.push_back(couiDarkWidget);
    const auto jsonOut = reloaded.toJsonString(false);
    SettingsStore round2;
    CC_CHECK(round2.loadFromJson(jsonOut));
    CC_CHECK(round2.settings().widgetSystemEnabled == false);
    CC_CHECK(round2.settings().desktopWidgets.size() == 2);
    CC_CHECK(round2.settings().desktopWidgets[0].material == "couiLight");
    CC_CHECK(round2.settings().desktopWidgets[0].locked == true);
    CC_CHECK(round2.settings().desktopWidgets[0].displayId == "DISPLAY2");
    CC_CHECK(round2.settings().desktopWidgets[1].id == "w2-coui-dark");
    CC_CHECK(round2.settings().desktopWidgets[1].material == "couiDark");
    CC_CHECK(round2.raw().find("WeatherCity")->asString() == "上海");

    // Verify legacy settings.json with m3eLight / m3eDark upgrades seamlessly to couiLight / couiDark
    SettingsStore legacyM3eStore;
    CC_CHECK(legacyM3eStore.loadFromJson(R"({
        "DesktopWidgets": [
            {"id": "w-old-l", "kind": "clock", "size": "small", "material": "m3eLight"},
            {"id": "w-old-d", "kind": "system", "size": "medium", "material": "m3eDark"}
        ]
    })"));
    CC_CHECK(legacyM3eStore.settings().desktopWidgets.size() == 2);
    CC_CHECK(legacyM3eStore.settings().desktopWidgets[0].material == "couiLight");
    CC_CHECK(legacyM3eStore.settings().desktopWidgets[1].material == "couiDark");

    // Verify out-of-range clamping
    store.settings().islandOpacity = 5;
    store.settings().compactWidth = 9999;
    store.settings().acrylicCardFrost = 180;
    store.settings().expandedCornerRadius = 99;
    store.settings().fontSize = 30;
    store.settings().islandDynamicSeedColor = "not-a-color";
    store.syncToRaw();
    CC_CHECK(store.settings().islandOpacity == 30);
    CC_CHECK(store.settings().compactWidth == 420);
    CC_CHECK(store.settings().acrylicCardFrost == 100);
    CC_CHECK(store.settings().expandedCornerRadius == 48);
    CC_CHECK(store.settings().fontSize == 20);
    CC_CHECK(store.settings().islandDynamicSeedColor == "#A9E6CD");

    // Phase 3: Lossless round-trip of Monet, Frost, Typography, and nested Motion object
    const std::string phase3Input = R"({
        "SettingsTheme": "Dark",
        "IslandColorSource": "Custom",
        "IslandDynamicSeedColor": "#10b981",
        "ControlCenterMonetEnabled": true,
        "ControlCenterCustomColor": "#10B981",
        "DynamicColorHighContrast": true,
        "CoverBackground": true,
        "ExpandedMonetEnabled": true,
        "LyricColorFromCover": false,
        "ExpandedCoverOverlay": true,
        "AcrylicCardFrost": 55,
        "AcrylicCardOpacity": 72,
        "MusicGlowEnabled": true,
        "IslandFontFamily": "LXGW WenKai",
        "FontSize": 16,
        "CompactTranslation": false,
        "TimerMonoDigits": false,
        "Motion": {
            "Radius": 34,
            "Duration": 520,
            "CollapseDuration": 440,
            "Spring": { "Stiffness": 380, "Damping": 28, "Mass": 0.8 }
        },
        "FutureUnknownKey": "preserve-me"
    })";
    SettingsStore p3Store;
    CC_CHECK(p3Store.loadFromJson(phase3Input));
    CC_CHECK(p3Store.settings().settingsTheme == "Dark");
    CC_CHECK(p3Store.settings().islandColorSource == "Custom");
    CC_CHECK(p3Store.settings().islandDynamicSeedColor == "#10B981");
    CC_CHECK(p3Store.settings().dynamicColorHighContrast);
    CC_CHECK(p3Store.settings().coverBackground);
    CC_CHECK(!p3Store.settings().lyricColorFromCover);
    CC_CHECK(p3Store.settings().expandedCoverOverlay);
    CC_CHECK(p3Store.settings().acrylicCardFrost == 55);
    CC_CHECK(p3Store.settings().acrylicCardOpacity == 72);
    CC_CHECK(p3Store.settings().expandedCornerRadius == 34);
    CC_CHECK(p3Store.settings().musicGlowEnabled);
    CC_CHECK(p3Store.settings().islandFontFamily == "LXGW WenKai");
    CC_CHECK(p3Store.settings().fontSize == 16);
    CC_CHECK(!p3Store.settings().compactTranslation);
    CC_CHECK(!p3Store.settings().timerMonoDigits);

    p3Store.settings().expandedCornerRadius = 38;
    const auto p3Out = p3Store.toJsonString(false);
    SettingsStore p3Reloaded;
    CC_CHECK(p3Reloaded.loadFromJson(p3Out));
    CC_CHECK(p3Reloaded.settings().expandedCornerRadius == 38);
    // Sibling Motion keys and unknown top-level keys must be preserved losslessly!
    const auto* motion = p3Reloaded.raw().find("Motion");
    CC_CHECK(motion && motion->isObject());
    CC_CHECK(motion->find("Duration") && motion->find("Duration")->asNumber() == 520.0);
    CC_CHECK(motion->find("Spring") && motion->find("Spring")->isObject());
    CC_CHECK(p3Reloaded.raw().find("FutureUnknownKey")->asString() == "preserve-me");

    // 7. Phase 4 (Integrations, Notifications & Mailbox) lossless round-trip + nested unknown key preservation
    const std::string p4Json = R"json({
        "NotificationsEnabled": true,
        "PauseNotifications": false,
        "NotificationClickOpenApp": true,
        "NotificationHistoryEnabled": true,
        "NotificationHistoryDays": 14,
        "NotificationWhitelistEnabled": true,
        "NotificationBlacklistEnabled": false,
        "NotificationAllowedApps": ["WeChat", "Feishu"],
        "NotificationBlockedApps": ["GameBar"],
        "DeviceRemindersEnabled": true,
        "SystemStateHintsEnabled": true,
        "AiQuotaMonitor": {
            "enabled": true,
            "codex": true,
            "claude": false,
            "antigravity": true,
            "cursor": false,
            "codexQuestions": true,
            "fiveHour": 25,
            "weekly": 18,
            "relayCurrency": "CNY",
            "futureQuotaField": "keep-nested"
        },
        "AiQuotaSources": [
            {"id": "src-1", "provider": "codex", "site": "https://relay.example.com", "name": "工作号"}
        ],
        "ReminderPlugins": {
            "hydration": {
                "enabled": true,
                "minutes": 45,
                "goalMl": 2200,
                "dailyGoalMl": 2200,
                "servingMl": 250,
                "futureHydrationKey": 99
            },
            "sedentary": {
                "enabled": true,
                "minutes": 60
            },
            "futurePlugin": {"enabled": false}
        },
        "MailExtensionEnabled": true,
        "VerificationCodeEnabled": true,
        "TodoRemindersEnabled": true,
        "WeatherAlertsEnabled": false,
        "FuturePhase4Unknown": "still-preserved"
    })json";

    SettingsStore p4Store;
    CC_CHECK(p4Store.loadFromJson(p4Json));
    CC_CHECK(p4Store.settings().notificationsEnabled);
    CC_CHECK(p4Store.settings().notificationHistoryDays == 14);
    CC_CHECK(p4Store.settings().notificationWhitelistEnabled);
    CC_CHECK(p4Store.settings().notificationAllowedApps.size() == 2);
    CC_CHECK(p4Store.settings().aiQuotaMonitor.enabled);
    CC_CHECK(p4Store.settings().aiQuotaMonitor.fiveHourThreshold == 25);
    CC_CHECK(p4Store.settings().aiQuotaMonitor.relayCurrency == "CNY");
    CC_CHECK(p4Store.settings().aiQuotaSources.size() == 1);
    CC_CHECK(p4Store.settings().reminderPlugins.hydrationEnabled);
    CC_CHECK(p4Store.settings().reminderPlugins.hydrationGoalMl == 2200);
    CC_CHECK(p4Store.settings().mailExtensionEnabled);
    CC_CHECK(!p4Store.settings().weatherAlertsEnabled);

    p4Store.settings().pauseNotifications = true;
    p4Store.settings().notificationHistoryDays = 21;
    p4Store.settings().aiQuotaMonitor.weeklyThreshold = 30;
    p4Store.settings().reminderPlugins.sedentaryMinutes = 90;

    const std::string p4Saved = p4Store.toJsonString(false);
    SettingsStore p4Reloaded;
    CC_CHECK(p4Reloaded.loadFromJson(p4Saved));
    CC_CHECK(p4Reloaded.settings().pauseNotifications);
    CC_CHECK(p4Reloaded.settings().notificationHistoryDays == 21);
    CC_CHECK(p4Reloaded.settings().aiQuotaMonitor.weeklyThreshold == 30);
    CC_CHECK(p4Reloaded.settings().reminderPlugins.sedentaryMinutes == 90);
    CC_CHECK(p4Reloaded.raw().find("FuturePhase4Unknown")->asString() == "still-preserved");
    const auto* aqRaw = p4Reloaded.raw().find("AiQuotaMonitor");
    CC_CHECK(aqRaw && aqRaw->find("futureQuotaField") && aqRaw->find("futureQuotaField")->asString() == "keep-nested");
    const auto* remRaw = p4Reloaded.raw().find("ReminderPlugins");
    CC_CHECK(remRaw && remRaw->find("futurePlugin") && remRaw->find("futurePlugin")->isObject());
    CC_CHECK(remRaw->find("hydration") && remRaw->find("hydration")->find("futureHydrationKey") &&
             remRaw->find("hydration")->find("futureHydrationKey")->asNumber() == 99.0);

    // 8. AiSessionMonitor lossless round-trip + nested unknown key preservation
    const std::string sessJson = R"json({
        "AiSessionMonitor": {
            "enabled": true,
            "watchDirectoryEnabled": true,
            "watchPath": "Data/my-sessions",
            "claudeCode": true,
            "codex": false,
            "geminiCli": true,
            "notifyAwaitingApproval": true,
            "notifyCompleted": false,
            "notifyFailed": true,
            "autoHideCompletedSeconds": 240,
            "futureSessionKey": "keep-2b-meta"
        },
        "FutureTopLevel2B": true
    })json";

    SettingsStore sessStore;
    CC_CHECK(sessStore.loadFromJson(sessJson));
    CC_CHECK(sessStore.settings().aiSessionMonitor.enabled);
    CC_CHECK(sessStore.settings().aiSessionMonitor.watchPath == "Data/my-sessions");
    CC_CHECK(!sessStore.settings().aiSessionMonitor.codex);
    CC_CHECK(sessStore.settings().aiSessionMonitor.autoHideCompletedSeconds == 240);

    sessStore.settings().aiSessionMonitor.codex = true;
    sessStore.settings().aiSessionMonitor.autoHideCompletedSeconds = 420;
    const std::string sessSaved = sessStore.toJsonString(false);
    SettingsStore sessReloaded;
    CC_CHECK(sessReloaded.loadFromJson(sessSaved));
    CC_CHECK(sessReloaded.settings().aiSessionMonitor.codex);
    CC_CHECK(sessReloaded.settings().aiSessionMonitor.autoHideCompletedSeconds == 420);
    CC_CHECK(sessReloaded.raw().find("FutureTopLevel2B")->asBool() == true);
    const auto* sessRaw = sessReloaded.raw().find("AiSessionMonitor");
    CC_CHECK(sessRaw && sessRaw->find("futureSessionKey") &&
             sessRaw->find("futureSessionKey")->asString() == "keep-2b-meta");

    // 9. Phase 5 (System, Hotkeys & Updates) lossless round-trip + unknown key preservation
    const std::string p5Json = R"json({
        "AutoStart": true,
        "StartupSignatureEnabled": false,
        "StartupGreetingEnabled": true,
        "ReduceMotionEnabled": true,
        "AlertAutoDismissEnabled": false,
        "ControlCenterStartPage": "timers",
        "QuickReminderHotkey": "Ctrl+Alt+N",
        "IslandExpandHotkey": "Ctrl+Alt+E",
        "IslandToggleVisibleHotkey": "Ctrl+Alt+H",
        "IslandCycleHotkey": "Ctrl+Alt+Tab",
        "ClipboardHotkey": "Ctrl+Shift+V",
        "UpdateChannel": "beta",
        "UpdateSource": "github",
        "AutoCheckUpdatesEnabled": false,
        "FuturePhase5Unknown": { "preserved": true }
    })json";

    SettingsStore p5Store;
    CC_CHECK(p5Store.loadFromJson(p5Json));
    CC_CHECK(p5Store.settings().autoStart);
    CC_CHECK(!p5Store.settings().startupSignatureEnabled);
    CC_CHECK(p5Store.settings().startupGreetingEnabled);
    CC_CHECK(p5Store.settings().reduceMotion);
    CC_CHECK(!p5Store.settings().alertAutoDismissEnabled);
    CC_CHECK(p5Store.settings().controlCenterStartPage == "timers");
    CC_CHECK(p5Store.settings().hotkeys.quickReminder == "Ctrl+Alt+N");
    CC_CHECK(p5Store.settings().hotkeys.islandExpand == "Ctrl+Alt+E");
    CC_CHECK(p5Store.settings().hotkeys.islandToggleVisible == "Ctrl+Alt+H");
    CC_CHECK(p5Store.settings().hotkeys.islandCycle == "Ctrl+Alt+Tab");
    CC_CHECK(p5Store.settings().hotkeys.clipboard == "Ctrl+Shift+V");
    CC_CHECK(p5Store.settings().updateChannel == "beta");
    CC_CHECK(p5Store.settings().updateSource == "github");
    CC_CHECK(!p5Store.settings().autoCheckUpdatesEnabled);

    p5Store.settings().updateChannel = "stable";
    p5Store.settings().controlCenterStartPage = "settings";
    p5Store.settings().hotkeys.quickReminder = "Ctrl+Alt+Q";
    const std::string p5Saved = p5Store.toJsonString(false);
    SettingsStore p5Reloaded;
    CC_CHECK(p5Reloaded.loadFromJson(p5Saved));
    CC_CHECK(p5Reloaded.settings().updateChannel == "stable");
    CC_CHECK(p5Reloaded.settings().controlCenterStartPage == "settings");
    CC_CHECK(p5Reloaded.settings().hotkeys.quickReminder == "Ctrl+Alt+Q");
    CC_CHECK(p5Reloaded.raw().find("FuturePhase5Unknown") &&
             p5Reloaded.raw().find("FuturePhase5Unknown")->find("preserved")->asBool() == true);

    // 10. ImAggregator lossless round-trip + nested unknown key preservation
    const std::string imJson = R"json({
        "ImAggregator": {
            "enabled": true,
            "wechat": true,
            "qq": false,
            "dingTalkEnabled": false,
            "feishuEnabled": true,
            "discord": true,
            "telegram": true,
            "mergeWindowSeconds": 25,
            "privacyMode": true,
            "uiaBodyCapture": false,
            "futureImMeta": "keep-im-key"
        },
        "FutureTopLevelIm": 42
    })json";

    SettingsStore imStore;
    CC_CHECK(imStore.loadFromJson(imJson));
    CC_CHECK(imStore.settings().imAggregator.enabled);
    CC_CHECK(imStore.settings().imAggregator.wechat);
    CC_CHECK(!imStore.settings().imAggregator.qq);
    CC_CHECK(!imStore.settings().imAggregator.dingTalkEnabled);
    CC_CHECK(imStore.settings().imAggregator.feishuEnabled);
    CC_CHECK(imStore.settings().imAggregator.discord);
    CC_CHECK(imStore.settings().imAggregator.telegram);
    CC_CHECK(imStore.settings().imAggregator.mergeWindowSeconds == 25);
    CC_CHECK(imStore.settings().imAggregator.privacyMode);
    CC_CHECK(!imStore.settings().imAggregator.uiaBodyCapture);

    imStore.settings().imAggregator.qq = true;
    imStore.settings().imAggregator.dingTalkEnabled = true;
    imStore.settings().imAggregator.feishuEnabled = false;
    imStore.settings().imAggregator.uiaBodyCapture = true;
    imStore.settings().imAggregator.mergeWindowSeconds = 45;
    imStore.settings().imAggregator.privacyMode = false;
    const std::string imSaved = imStore.toJsonString(false);
    SettingsStore imReloaded;
    CC_CHECK(imReloaded.loadFromJson(imSaved));
    CC_CHECK(imReloaded.settings().imAggregator.qq);
    CC_CHECK(imReloaded.settings().imAggregator.dingTalkEnabled);
    CC_CHECK(!imReloaded.settings().imAggregator.feishuEnabled);
    CC_CHECK(imReloaded.settings().imAggregator.uiaBodyCapture);
    CC_CHECK(imReloaded.settings().imAggregator.mergeWindowSeconds == 45);
    CC_CHECK(!imReloaded.settings().imAggregator.privacyMode);
    CC_CHECK(imReloaded.raw().find("FutureTopLevelIm")->asNumber() == 42.0);
    const auto* imRaw = imReloaded.raw().find("ImAggregator");
    CC_CHECK(imRaw && imRaw->find("futureImMeta") && imRaw->find("futureImMeta")->asString() == "keep-im-key");

    // 11. JSON parser recursion depth limit (prevents stack overflow on deeply nested payloads)
    {
        auto makeNestedArrays = [](std::size_t depth) {
            std::string s;
            s.reserve(depth * 2 + 1);
            s.append(depth, '[');
            s.push_back('1');
            s.append(depth, ']');
            return s;
        };
        auto makeNestedObjects = [](std::size_t depth) {
            std::string s;
            s.reserve(depth * 6 + 1);
            for (std::size_t i = 0; i < depth; ++i) {
                s += "{\"a\":";
            }
            s.push_back('1');
            s.append(depth, '}');
            return s;
        };

        CC_CHECK(parseJson(makeNestedArrays(kMaxJsonDepth)).has_value());
        CC_CHECK(parseJson(makeNestedObjects(kMaxJsonDepth)).has_value());
        CC_CHECK(!parseJson(makeNestedArrays(kMaxJsonDepth + 1)).has_value());
        CC_CHECK(!parseJson(makeNestedObjects(kMaxJsonDepth + 1)).has_value());
        CC_CHECK(!parseJson(makeNestedArrays(1000)).has_value());
        CC_CHECK(!parseJson(makeNestedObjects(1000)).has_value());
    }

    // 12. JSON parser duplicate-key deduplication complexity (O(N)) and order-preserving override semantics
    {
        std::string bigObj;
        bigObj.reserve(300000);
        bigObj.push_back('{');
        constexpr int kUniqueKeys = 4000;
        for (int i = 0; i < kUniqueKeys; ++i) {
            if (i > 0) bigObj.push_back(',');
            bigObj += "\"k" + std::to_string(i) + "\":" + std::to_string(i);
        }
        // Overwrite a large batch of existing keys repeatedly
        for (int i = 0; i < kUniqueKeys; ++i) {
            bigObj += ",\"k" + std::to_string(i) + "\":" + std::to_string(i + 100000);
        }
        bigObj.push_back('}');

        const auto t0 = std::chrono::steady_clock::now();
        const auto parsed = parseJson(bigObj);
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CC_CHECK(parsed.has_value() && parsed->isObject());
        CC_CHECK(parsed->asObject().size() == static_cast<std::size_t>(kUniqueKeys));
        CC_CHECK(parsed->asObject().front().first == "k0");
        CC_CHECK(parsed->asObject().front().second.asNumber() == 100000.0);
        CC_CHECK(parsed->asObject().back().first == "k3999");
        CC_CHECK(parsed->asObject().back().second.asNumber() == 103999.0);
        CC_CHECK(elapsedMs < 5000);
    }

    // 13. Oversized settings.json (> kMaxSettingsFileBytes) is safely rejected
    {
        const auto oversizedPath = std::filesystem::temp_directory_path() / "dotisle_cc_oversized_settings_test.json";
        {
            std::ofstream ofs(oversizedPath, std::ios::binary | std::ios::trunc);
            ofs << "{\"IslandOpacity\":55,\"pad\":\"";
            const std::string chunk(65536, 'A');
            const std::size_t chunksNeeded = (kMaxSettingsFileBytes / chunk.size()) + 2;
            for (std::size_t i = 0; i < chunksNeeded; ++i) {
                ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            }
            ofs << "\"}";
            CC_CHECK(ofs.good());
        }
        SettingsStore oversizedStore;
        oversizedStore.settings().islandOpacity = 77;
        CC_CHECK(!oversizedStore.loadFromFile(oversizedPath));
        CC_CHECK(oversizedStore.settings().islandOpacity == 77);
        std::filesystem::remove(oversizedPath, ec);
    }

    // 14. Stage 2 Persistent Mode Plan A lossless persistence & clamping
    {
        const std::string perJson = R"json({
            "IslandKeepVisibleEnabled": true,
            "persistent": {
                "mode": "strip",
                "strip_style": "pill_grouped",
                "avoid_maximized": true,
                "idle_opacity": 120,
                "unknown_persistent_flag": 42,
                "widgets": [{"id": "clock", "enabled": true}],
                "pill_bar": {
                    "theme": "light",
                    "show_media": true,
                    "monet_tint": false,
                    "media_click_toggle_play": true,
                    "show_cpu": true,
                    "show_gpu": false,
                    "show_memory": true,
                    "show_network": false,
                    "show_clock": true,
                    "show_weather": true,
                    "show_mic": true,
                    "show_pin": false,
                    "group_order": ["env", "env", "media"],
                    "future_pill_field": "preserve-me"
                }
            }
        })json";
        SettingsStore perStore;
        CC_CHECK(perStore.loadFromJson(perJson));
        const auto& p = perStore.settings().persistent;
        CC_CHECK(p.enabled);
        CC_CHECK(p.stripStyle == "pill_grouped");
        CC_CHECK(p.pillTheme == "light");
        CC_CHECK(p.avoidMaximized);
        CC_CHECK(p.idleOpacity == 100); // clamped from 120
        CC_CHECK(!p.monetTint);
        CC_CHECK(p.mediaClickTogglePlay);
        CC_CHECK(!p.showGpu);
        CC_CHECK(!p.showNetwork);
        CC_CHECK(!p.showPin);
        CC_CHECK(p.groupOrder.size() == 3);
        CC_CHECK(p.groupOrder[0] == "env");
        CC_CHECK(p.groupOrder[1] == "media");
        CC_CHECK(p.groupOrder[2] == "telemetry");

        // Mutate & round-trip: unknown keys and legacy widgets array must survive
        perStore.settings().persistent.showGpu = true;
        const std::string dumped = perStore.toJsonString(false);
        auto reparsed = parseJson(dumped);
        CC_CHECK(reparsed.has_value());
        const auto* po = reparsed->find("persistent");
        CC_CHECK(po && po->isObject());
        CC_CHECK(po->find("unknown_persistent_flag")->asNumber() == 42.0);
        CC_CHECK(po->find("widgets") && po->find("widgets")->isArray() && po->find("widgets")->asArray().size() == 1);
        const auto* pb = po->find("pill_bar");
        CC_CHECK(pb && pb->isObject());
        CC_CHECK(pb->find("show_gpu")->asBool());
        CC_CHECK(pb->find("future_pill_field")->asString() == "preserve-me");
    }

    // 11. Shared JSON field reader helpers (readBool, readInt, readInt64, readNonEmptyStr, readStrAllowEmpty)
    {
        auto obj = parseJson(R"json({
            "flag": true,
            "count": 41.6,
            "big": 9007199254740000,
            "emptyStr": "",
            "nonEmpty": "hello",
            "wrongType": 123
        })json");
        CC_CHECK(obj.has_value());
        CC_CHECK(readBool(*obj, "flag", false) == true);
        CC_CHECK(readBool(*obj, "missing", true) == true);
        CC_CHECK(readBool(*obj, "wrongType", true) == true);
        CC_CHECK(readInt(*obj, "count", 0) == 42);
        CC_CHECK(readInt(*obj, "missing", 7) == 7);
        CC_CHECK(readInt64(*obj, "big", 0) == 9007199254740000LL);
        CC_CHECK(readNonEmptyStr(*obj, "emptyStr", "fallback") == "fallback");
        CC_CHECK(readNonEmptyStr(*obj, "nonEmpty", "fallback") == "hello");
        CC_CHECK(readNonEmptyStr(*obj, "wrongType", "fallback") == "fallback");
        CC_CHECK(readStrAllowEmpty(*obj, "emptyStr", "fallback") == "");
        CC_CHECK(readStrAllowEmpty(*obj, "missing", "fallback") == "fallback");
    }

    // Default AutoCheckUpdatesEnabled=true, explicit opt-out preserved, and GestureTutorialSeen/GesturePracticeSeen round-trip
    {
        SettingsStore fresh{};
        CC_CHECK(fresh.settings().autoCheckUpdatesEnabled == true);
        CC_CHECK(fresh.settings().gestureTutorialSeen == false);
        CC_CHECK(fresh.settings().gesturePracticeSeen == false);
        CC_CHECK(fresh.settings().persistent.enabled == false);
        CC_CHECK(fresh.settings().persistent.mode == "active_only");
        const auto freshJson = parseJson(fresh.toJsonString(false));
        CC_CHECK(freshJson.has_value());
        CC_CHECK(readBool(*freshJson, "IslandKeepVisibleEnabled", true) == false);
        const auto* freshPer = freshJson->find("persistent");
        CC_CHECK(freshPer && freshPer->isObject() && readNonEmptyStr(*freshPer, "mode", "") == "active_only");

        CC_CHECK(fresh.loadFromJson(R"json({
            "AutoCheckUpdatesEnabled": false,
            "GestureTutorialSeen": true,
            "GesturePracticeSeen": true
        })json"));
        CC_CHECK(fresh.settings().autoCheckUpdatesEnabled == false);
        CC_CHECK(fresh.settings().gestureTutorialSeen == true);
        CC_CHECK(fresh.settings().gesturePracticeSeen == true);

        const std::string dumped = fresh.toJsonString(false);
        SettingsStore reloaded{};
        CC_CHECK(reloaded.loadFromJson(dumped));
        CC_CHECK(reloaded.settings().autoCheckUpdatesEnabled == false);
        CC_CHECK(reloaded.settings().gestureTutorialSeen == true);
        CC_CHECK(reloaded.settings().gesturePracticeSeen == true);
    }

    std::cout << "settings_store_test PASSED\n";
    return 0;
}
