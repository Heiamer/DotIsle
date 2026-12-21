#include "multi_monitor.h"
#include "plugin_cards.h"
#include "fullscreen_detector.h"
#include "surface_visibility.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int gFailures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define TEST_CHECK(expr) check((expr), #expr, __LINE__)

using namespace island::multi_monitor;
using namespace island::plugin_cards;

MonitorDescriptor makeMon(std::string id, std::string dev, std::string name, bool primary, std::int32_t left,
                          std::int32_t width, std::int32_t height, std::uint32_t dpi = 96, bool fs = false,
                          bool focused = false) {
    MonitorDescriptor m{};
    m.monitorId = std::move(id);
    m.deviceName = std::move(dev);
    m.friendlyName = std::move(name);
    m.primary = primary;
    m.bounds = {left, 0, left + width, height};
    m.workArea = {left, 0, left + width, height - 48};
    m.dpi = dpi;
    m.fullscreenActive = fs;
    m.focused = focused;
    return m;
}

void testMultiMonitorModesAndHotplug() {
    MultiMonitorCoordinator coord;

    const auto m1 = makeMon("mon-primary", R"(\\.\DISPLAY1)", "主屏 4K", true, 0, 3840, 2160, 144, false, true);
    const auto m2 = makeMon("mon-right", R"(\\.\DISPLAY2)", "副屏 2K", false, 3840, 2560, 1440, 120, false, false);

    // 1. Default PrimaryOnly mode creates only primary instance.
    auto plan = coord.updateTopology({m1, m2});
    TEST_CHECK(plan.mode == MultiMonitorMode::PrimaryOnly);
    TEST_CHECK(plan.instances.size() == 1);
    TEST_CHECK(plan.instances[0].monitorId == "mon-primary");
    TEST_CHECK(plan.deltas.size() == 1);
    TEST_CHECK(plan.deltas[0].action == InstanceAction::Create);

    // 2. Switch to FollowCursor with focus on m2 -> destroys m1, creates m2.
    auto m1Unfocused = m1;
    m1Unfocused.focused = false;
    auto m2Focused = m2;
    m2Focused.focused = true;
    coord.updateTopology({m1Unfocused, m2Focused});
    plan = coord.setMode(MultiMonitorMode::FollowCursor);
    TEST_CHECK(plan.instances.size() == 1);
    TEST_CHECK(plan.instances[0].monitorId == "mon-right");
    TEST_CHECK(coord.resolveTargetMonitorId() == "mon-right");

    // 3. Switch to IndependentPerMonitor -> creates both monitors.
    plan = coord.setMode(MultiMonitorMode::IndependentPerMonitor);
    TEST_CHECK(plan.instances.size() == 2);
    TEST_CHECK(plan.visibleCount() == 2);
    bool sawCreatePrimary = false;
    for (const auto& d : plan.deltas) {
        if (d.action == InstanceAction::Create && d.monitorId == "mon-primary") sawCreatePrimary = true;
    }
    TEST_CHECK(sawCreatePrimary);

    // 4. DPI change on secondary monitor triggers Update delta without Destroy/Create churn.
    auto m2DpiChanged = m2Focused;
    m2DpiChanged.dpi = 144;
    plan = coord.updateTopology({m1Unfocused, m2DpiChanged});
    TEST_CHECK(plan.deltas.size() == 1);
    TEST_CHECK(plan.deltas[0].action == InstanceAction::Update);
    TEST_CHECK(plan.deltas[0].monitorId == "mon-right");
    TEST_CHECK(plan.deltas[0].instance.dpi == 144);

    // 5. Hot-unplug secondary monitor -> emits Destroy delta, zero ghost instances remain.
    plan = coord.updateTopology({m1});
    TEST_CHECK(plan.instances.size() == 1);
    TEST_CHECK(plan.instances[0].monitorId == "mon-primary");
    bool sawDestroyRight = false;
    for (const auto& d : plan.deltas) {
        if (d.action == InstanceAction::Destroy && d.monitorId == "mon-right") sawDestroyRight = true;
    }
    TEST_CHECK(sawDestroyRight);

    // 6. Primary monitor switch -> updates primaryMonitorId and emits Update deltas.
    auto m1Secondary = makeMon("mon-primary", R"(\\.\DISPLAY1)", "原主屏", false, 0, 3840, 2160, 144, false, false);
    auto m2Primary = makeMon("mon-right", R"(\\.\DISPLAY2)", "新主屏", true, 3840, 2560, 1440, 120, false, true);
    plan = coord.updateTopology({m1Secondary, m2Primary});
    TEST_CHECK(plan.primaryMonitorId == "mon-right");
    TEST_CHECK(plan.instances.size() == 2);
    TEST_CHECK(plan.instances[0].monitorId == "mon-right"); // primary sorted first
    TEST_CHECK(plan.instances[0].primary);
}

void testVisibilityRulesAndConfigSerialization() {
    MultiMonitorCoordinator coord;
    MultiMonitorConfig cfg{};
    cfg.mode = MultiMonitorMode::IndependentPerMonitor;

    MonitorIslandPolicy p1{};
    p1.monitorId = "mon-1";
    p1.enabled = true;
    p1.anchor = IslandAnchor::TopCenter;
    p1.offsetX = 12;
    p1.offsetY = 8;
    p1.visibility = VisibilityRule::HideOnFullscreen;
    p1.syncMode = CardSyncMode::MirrorPrimary;
    cfg.upsertPolicy(p1);

    MonitorIslandPolicy p2{};
    p2.monitorId = "mon-2";
    p2.enabled = true;
    p2.anchor = IslandAnchor::TopRight;
    p2.offsetX = -24;
    p2.offsetY = 10;
    p2.visibility = VisibilityRule::OnlyWhenActive;
    p2.syncMode = CardSyncMode::Independent;
    p2.cardWhitelist = {"music", "plugin:clock"};
    cfg.upsertPolicy(p2);

    // Round-trip JSON serialization
    const std::string json = serializeConfigJson(cfg);
    const MultiMonitorConfig parsed = parseConfigJson(json);
    TEST_CHECK(parsed == cfg);

    coord.setConfig(parsed);

    // Fullscreen on mon-1 hides mon-1; mon-2 is unfocused so OnlyWhenActive hides mon-2.
    auto m1Fs = makeMon("mon-1", R"(\\.\DISPLAY1)", "屏1", true, 0, 1920, 1080, 96, true, true);
    auto m2Idle = makeMon("mon-2", R"(\\.\DISPLAY2)", "屏2", false, 1920, 1920, 1080, 96, false, false);
    auto plan = coord.updateTopology({m1Fs, m2Idle});
    TEST_CHECK(plan.instances.size() == 2);
    TEST_CHECK(!plan.findInstance("mon-1")->visible);
    TEST_CHECK(plan.findInstance("mon-1")->hiddenByFullscreen);
    TEST_CHECK(!plan.findInstance("mon-2")->visible);
    TEST_CHECK(plan.findInstance("mon-2")->hiddenByInactive);

    // Exit fullscreen on mon-1 and focus mon-2 -> both become visible with Show deltas.
    auto m1Normal = m1Fs;
    m1Normal.fullscreenActive = false;
    m1Normal.focused = false;
    auto m2Active = m2Idle;
    m2Active.focused = true;
    plan = coord.updateTopology({m1Normal, m2Active});
    TEST_CHECK(plan.visibleCount() == 2);
    int showCount = 0;
    for (const auto& d : plan.deltas) {
        if (d.action == InstanceAction::Show) ++showCount;
    }
    TEST_CHECK(showCount == 2);

    // AlwaysShow overrides fullscreenActive.
    p1.visibility = VisibilityRule::AlwaysShow;
    coord.upsertPolicy(p1);
    plan = coord.updateTopology({m1Fs, m2Active});
    TEST_CHECK(plan.findInstance("mon-1")->visible);

    // Disabling a monitor removes its instance.
    p2.enabled = false;
    plan = coord.upsertPolicy(p2);
    TEST_CHECK(plan.instances.size() == 1);
    TEST_CHECK(plan.findInstance("mon-2") == nullptr);
}

void testPluginDiscoveryAndSecurity() {
    // ID & permission & color validation
    TEST_CHECK(isValidPluginId("weather.mini-card_v1"));
    TEST_CHECK(!isValidPluginId(""));
    TEST_CHECK(!isValidPluginId("../escape"));
    TEST_CHECK(!isValidPluginId("a..b"));
    TEST_CHECK(!isValidPluginId(".hidden"));
    TEST_CHECK(!isValidPluginId("bad/slash"));
    TEST_CHECK(!isValidPluginId("bad\\backslash"));
    TEST_CHECK(!isValidPluginId("UPPERCASE"));
    TEST_CHECK(isValidHexColor("#2563EB"));
    TEST_CHECK(!isValidHexColor("2563EB"));
    TEST_CHECK(!isValidHexColor("#GGGGGG"));

    // Create temp plugin directory
    const auto tempRoot = std::filesystem::temp_directory_path() / "dotisle_plugin_cards_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot / "plugins" / "pomodoro.lite", ec);
    std::filesystem::create_directories(tempRoot / "plugins" / "mismatch-dir", ec);
    std::filesystem::create_directories(tempRoot / "plugins" / "INVALID_UPPER", ec);

    // Valid plugin manifest
    {
        std::ofstream ofs(tempRoot / "plugins" / "pomodoro.lite" / "manifest.json", std::ios::binary);
        ofs << R"({
            "id": "pomodoro.lite",
            "name": "轻量番茄钟",
            "version": "1.2.0",
            "author": "DotIsle Labs",
            "description": "在灵动岛展示专注倒计时与一键暂停",
            "permissions": ["card.push", "card.actions"],
            "entryType": "ipc",
            "refreshIntervalMs": 2000,
            "defaultEnabled": true
        })";
    }
    // Mismatched directory name vs manifest id (must record error & stay disabled)
    {
        std::ofstream ofs(tempRoot / "plugins" / "mismatch-dir" / "manifest.json", std::ios::binary);
        ofs << R"({
            "id": "other-id",
            "name": "伪造插件",
            "version": "1.0.0"
        })";
    }
    // Invalid uppercase directory name (must be skipped by isSafePluginSubdir)
    {
        std::ofstream ofs(tempRoot / "plugins" / "INVALID_UPPER" / "manifest.json", std::ios::binary);
        ofs << R"({"id":"invalid","name":"Bad","version":"1.0.0"})";
    }

    // Path traversal check
    TEST_CHECK(isSafePluginSubdir(tempRoot / "plugins", tempRoot / "plugins" / "pomodoro.lite"));
    TEST_CHECK(!isSafePluginSubdir(tempRoot / "plugins", tempRoot / "plugins" / ".." / "outside"));
    TEST_CHECK(!isSafePluginSubdir(tempRoot / "plugins", tempRoot / "plugins" / "INVALID_UPPER"));

    PluginCardRegistry reg;
    const std::size_t loaded = reg.discoverFromDirectory(tempRoot);
    TEST_CHECK(loaded == 1);

    const auto* valid = reg.findManifest("pomodoro.lite");
    TEST_CHECK(valid != nullptr);
    TEST_CHECK(valid->enabled);
    TEST_CHECK(valid->error.empty());
    TEST_CHECK(valid->permissions.size() == 2);

    const auto* mismatched = reg.findManifest("mismatch-dir");
    TEST_CHECK(mismatched != nullptr);
    TEST_CHECK(!mismatched->enabled);
    TEST_CHECK(!mismatched->error.empty());

    TEST_CHECK(reg.findManifest("INVALID_UPPER") == nullptr);

    std::filesystem::remove_all(tempRoot, ec);
}

void testPluginCardLifecycleRateLimitAndActions() {
    PluginCardRegistry reg;
    reg.setRateLimit(3, 5000);

    PluginManifest m{};
    m.id = "ci.watch";
    m.name = "CI 流水线监视器";
    m.version = "0.9.0";
    m.author = "DotIsle";
    m.description = "展示 GitHub Actions 构建进度";
    m.permissions = {"card.push", "card.actions"};
    m.entryType = "ipc";
    m.defaultEnabled = true;
    TEST_CHECK(reg.registerManifest(m));

    PluginCardPayload card{};
    card.pluginId = "ci.watch";
    card.cardId = "build-main";
    card.title = "DotIsle CI #412";
    card.subtitle = "cpp-build-test 运行中";
    card.badge = "运行中";
    card.progress = 0.65;
    card.accentColor = "#2563EB";
    card.compactText = "CI 65%";
    card.ttlSeconds = 30;
    card.actions = {
        PluginCardAction{"open-log", "查看日志", "primary", true},
        PluginCardAction{"cancel", "取消", "danger", false},
    };

    std::string err;
    TEST_CHECK(reg.pushCard(card, 10000, &err));
    TEST_CHECK(reg.activeCards().size() == 1);
    TEST_CHECK(reg.activeCardCountForPlugin("ci.watch") == 1);

    // Trigger enabled action -> produces structured PluginActionEvent
    auto evt = reg.triggerAction("ci.watch", "build-main", "open-log", 11000, "{\"tab\":\"logs\"}", &err);
    TEST_CHECK(evt.has_value());
    TEST_CHECK(evt->sequence == 1);
    TEST_CHECK(evt->pluginId == "ci.watch");
    TEST_CHECK(evt->cardId == "build-main");
    TEST_CHECK(evt->actionId == "open-log");

    // Disabled action is rejected
    auto disabledEvt = reg.triggerAction("ci.watch", "build-main", "cancel", 11500, {}, &err);
    TEST_CHECK(!disabledEvt.has_value());

    // Anti-spam rate limit: 3 pushes in 5s allowed, 4th rejected
    card.progress = 0.75;
    TEST_CHECK(reg.pushCard(card, 12000, &err));
    card.progress = 0.85;
    TEST_CHECK(reg.pushCard(card, 13000, &err));
    card.progress = 0.95;
    TEST_CHECK(!reg.pushCard(card, 14000, &err)); // rate limited!

    // After window passes, push succeeds again
    card.progress = 1.0;
    TEST_CHECK(reg.pushCard(card, 16000, &err));

    // Snapshot JSON contains plugin, card, and action event
    const std::string snap = reg.serializeSnapshotJson(16500);
    TEST_CHECK(snap.find("ci.watch") != std::string::npos);
    TEST_CHECK(snap.find("build-main") != std::string::npos);
    TEST_CHECK(snap.find("open-log") != std::string::npos);

    // TTL expiry removes card (16000 + 30*1000 = 46000)
    TEST_CHECK(reg.expireCards(45999) == 0);
    TEST_CHECK(reg.expireCards(46000) == 1);
    TEST_CHECK(reg.activeCards().empty());

    // Push again, then disable plugin -> clears active cards & blocks further pushes
    TEST_CHECK(reg.pushCard(card, 50000, &err));
    TEST_CHECK(reg.activeCards().size() == 1);
    TEST_CHECK(reg.setPluginEnabled("ci.watch", false, &err));
    TEST_CHECK(reg.activeCards().empty());
    TEST_CHECK(!reg.pushCard(card, 51000, &err));

    // Persist & reload enabled overrides
    const std::string settingsJson = serializeSettingsJson(reg.settings());
    const PluginSettingsState restored = parseSettingsJson(settingsJson);
    TEST_CHECK(restored == reg.settings());
    TEST_CHECK(restored.enabledOverrides.contains("ci.watch"));
    TEST_CHECK(!restored.enabledOverrides.at("ci.watch"));
}

void testSecondaryMonitorVisibilitySuppression() {
    using namespace island;

    // 1. Active top-bar media playback -> primary & secondary both active (not suspended)
    SurfaceVisibilityInputs base{};
    base.card = Card::music;
    base.cardId = L"music";
    base.hasMediaService = true;
    base.liveReady = true;
    base.liveHasTrack = true;
    base.playing = true;
    {
        const auto vis = evaluateSurfaceVisibility(base);
        TEST_CHECK(!vis.paused);
        TEST_CHECK(!vis.renderPaused);
        TEST_CHECK(!vis.secondarySuspended);
    }

    // 2. Taskbar mode active (tbShown) -> secondary monitor top island MUST be suspended
    {
        auto in = base;
        in.taskbarEnabled = true;
        in.taskbarShown = true;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.mainHiddenForTaskbar);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 3. Taskbar quiet-hide (tbQuiet) with resident mode enabled -> secondary MUST stay suspended
    {
        auto in = base;
        in.liveHasTrack = false;
        in.playing = false;
        in.keepVisible = true;
        in.persistentMode = persistent::Mode::AlwaysOn;
        in.idlePhase = idle::Phase::Idle;
        in.idleActiveSource = idle::Source::None;
        in.taskbarEnabled = true;
        in.taskbarAlwaysShow = false;
        in.taskbarShown = false;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.tbQuiet);
        TEST_CHECK(vis.mainHiddenForTaskbar);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 4. SideDock mode active -> secondary monitor top island MUST be suspended
    {
        auto in = base;
        in.sideDockActive = true;
        in.sideModeActive = true;
        in.sideShown = true;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.mainHiddenForSide);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 5. Top idle auto-hide -> secondary monitor top island MUST be suspended
    {
        auto in = base;
        in.liveHasTrack = false;
        in.playing = false;
        in.keepVisible = false;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.islandQuietHidden);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 6. Global suspended / reset / renderBreakerTripped -> secondary MUST be suspended
    {
        auto in = base;
        in.suspended = true;
        TEST_CHECK(evaluateSurfaceVisibility(in).secondarySuspended);
    }
    {
        auto in = base;
        in.reset = true;
        TEST_CHECK(evaluateSurfaceVisibility(in).secondarySuspended);
    }
    {
        auto in = base;
        in.renderBreakerTripped = true;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.renderPaused);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 7. Recovery back to active top-bar mode -> secondary resumes cleanly
    {
        auto in = base;
        in.taskbarEnabled = false;
        in.sideDockActive = false;
        in.renderBreakerTripped = false;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.renderPaused);
        TEST_CHECK(!vis.secondarySuspended);
    }

    // 8. Primary-only fullscreen suspension hides primary island without tearing down secondary islands
    {
        auto in = base;
        in.primaryFullscreenSuspended = true;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.paused);
        TEST_CHECK(vis.renderPaused);
        TEST_CHECK(!vis.secondarySuspended);
    }

    // 9. Primary fullscreen combined with global suspension (locked/manual/reset/breaker/docked) still suspends
    // secondary
    {
        auto in = base;
        in.primaryFullscreenSuspended = true;
        in.suspended = true;
        TEST_CHECK(evaluateSurfaceVisibility(in).secondarySuspended);
    }
    {
        auto in = base;
        in.primaryFullscreenSuspended = true;
        in.renderBreakerTripped = true;
        TEST_CHECK(evaluateSurfaceVisibility(in).secondarySuspended);
    }
}

void testPerMonitorFullscreenDetectionAndIsolation() {
    using namespace island::fullscreen_detector;

    const BoundsRect primaryMon{0, 0, 1920, 1080};
    const BoundsRect leftMon{-1920, 0, 0, 1080};

    // 1. Window class exclusions: shell, secondary taskbar, and DotIsle own windows
    TEST_CHECK(isExcludedFullscreenWindowClass(L"Progman"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"WorkerW"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"Shell_TrayWnd"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"Shell_SecondaryTrayWnd"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"DotIsle.Core.Poc"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"DotIsle.Core.SecondaryIsland"));
    TEST_CHECK(isExcludedFullscreenWindowClass(L"DotIsle.DesktopWidget.Native"));
    TEST_CHECK(!isExcludedFullscreenWindowClass(L"Chrome_WidgetWin_1"));
    TEST_CHECK(!isExcludedFullscreenWindowClass(L"UnrealWindow"));

    // Excluded Shell_SecondaryTrayWnd must never trigger fullscreen even with matching bounds or QUNS_BUSY
    {
        FullscreenEvalInput in{};
        in.hasForeground = true;
        in.className = L"Shell_SecondaryTrayWnd";
        in.hasWindowBounds = true;
        in.windowBounds = primaryMon;
        in.hasMonitorBounds = true;
        in.monitorBounds = primaryMon;
        in.hasNotificationState = true;
        in.notificationState = NotificationState::Busy;
        TEST_CHECK(!evaluateForegroundFullscreen(in));
    }

    // 2. ±2px DWMWA_EXTENDED_FRAME_BOUNDS tolerance (including negative-coordinate left monitor)
    TEST_CHECK(boundsCoverMonitor({0, 0, 1920, 1080}, primaryMon));
    TEST_CHECK(boundsCoverMonitor({2, 2, 1918, 1078}, primaryMon));
    TEST_CHECK(boundsCoverMonitor({-2, -2, 1922, 1082}, primaryMon));
    TEST_CHECK(!boundsCoverMonitor({3, 0, 1920, 1080}, primaryMon));
    TEST_CHECK(!boundsCoverMonitor({0, 0, 1920, 1077}, primaryMon));
    TEST_CHECK(boundsCoverMonitor({-1918, 2, -2, 1078}, leftMon));
    TEST_CHECK(!boundsCoverMonitor({-1917, 0, 0, 1080}, leftMon));

    // 3. SHQueryUserNotificationState evaluation scoped to foreground app
    TEST_CHECK(isFullscreenNotificationState(NotificationState::Busy));
    TEST_CHECK(isFullscreenNotificationState(NotificationState::RunningD3DFullScreen));
    TEST_CHECK(isFullscreenNotificationState(NotificationState::PresentationMode));
    TEST_CHECK(!isFullscreenNotificationState(NotificationState::AcceptsNotifications));
    TEST_CHECK(!isFullscreenNotificationState(NotificationState::QuietTime));
    TEST_CHECK(!isFullscreenNotificationState(NotificationState::NotPresent));
    TEST_CHECK(!isFullscreenNotificationState(NotificationState::App));

    {
        FullscreenEvalInput in{};
        in.hasForeground = true;
        in.className = L"Direct3DGameWindow";
        in.hasWindowBounds = true;
        in.windowBounds = {100, 100, 1280, 720}; // non-covering bounds
        in.hasMonitorBounds = true;
        in.monitorBounds = primaryMon;
        in.hasNotificationState = true;
        in.notificationState = NotificationState::RunningD3DFullScreen;
        TEST_CHECK(evaluateForegroundFullscreen(in));

        in.notificationState = NotificationState::PresentationMode;
        TEST_CHECK(evaluateForegroundFullscreen(in));

        in.notificationState = NotificationState::AcceptsNotifications;
        TEST_CHECK(!evaluateForegroundFullscreen(in));

        // Iconic or self/shell window never triggers fullscreen
        in.notificationState = NotificationState::RunningD3DFullScreen;
        in.isIconic = true;
        TEST_CHECK(!evaluateForegroundFullscreen(in));
    }

    // 4. Per-monitor fullscreenActive assignment & MultiMonitorCoordinator isolation
    constexpr std::uintptr_t kPrimaryHandle = 0x1001;
    constexpr std::uintptr_t kSecondaryHandle = 0x2002;
    TEST_CHECK(isMonitorFullscreen(kPrimaryHandle, kPrimaryHandle));
    TEST_CHECK(!isMonitorFullscreen(kSecondaryHandle, kPrimaryHandle));
    TEST_CHECK(!isMonitorFullscreen(kPrimaryHandle, kSecondaryHandle));
    TEST_CHECK(isMonitorFullscreen(kSecondaryHandle, kSecondaryHandle));
    TEST_CHECK(!isMonitorFullscreen(kPrimaryHandle, 0));

    MultiMonitorCoordinator coord;
    coord.setMode(MultiMonitorMode::IndependentPerMonitor);

    // Scenario A: Fullscreen on primary only -> primary hidden, secondary stays visible
    auto mPrimaryFs = makeMon("mon-1", R"(\\.\DISPLAY1)", "主屏", true, 0, 1920, 1080, 96,
                              isMonitorFullscreen(kPrimaryHandle, kPrimaryHandle), true);
    auto mSecondaryOk = makeMon("mon-2", R"(\\.\DISPLAY2)", "副屏", false, 1920, 1920, 1080, 96,
                                isMonitorFullscreen(kSecondaryHandle, kPrimaryHandle), false);
    auto planA = coord.updateTopology({mPrimaryFs, mSecondaryOk});
    TEST_CHECK(planA.findInstance("mon-1") != nullptr);
    TEST_CHECK(planA.findInstance("mon-2") != nullptr);
    TEST_CHECK(!planA.findInstance("mon-1")->visible);
    TEST_CHECK(planA.findInstance("mon-1")->hiddenByFullscreen);
    TEST_CHECK(planA.findInstance("mon-2")->visible);
    TEST_CHECK(!planA.findInstance("mon-2")->hiddenByFullscreen);

    // Scenario B: Fullscreen on secondary only -> primary stays visible, secondary hidden
    auto mPrimaryOk = makeMon("mon-1", R"(\\.\DISPLAY1)", "主屏", true, 0, 1920, 1080, 96,
                              isMonitorFullscreen(kPrimaryHandle, kSecondaryHandle), false);
    auto mSecondaryFs = makeMon("mon-2", R"(\\.\DISPLAY2)", "副屏", false, 1920, 1920, 1080, 96,
                                isMonitorFullscreen(kSecondaryHandle, kSecondaryHandle), true);
    auto planB = coord.updateTopology({mPrimaryOk, mSecondaryFs});
    TEST_CHECK(planB.findInstance("mon-1")->visible);
    TEST_CHECK(!planB.findInstance("mon-1")->hiddenByFullscreen);
    TEST_CHECK(!planB.findInstance("mon-2")->visible);
    TEST_CHECK(planB.findInstance("mon-2")->hiddenByFullscreen);

    // Scenario C: Primary fullscreen + visible secondary island -> keep media & telemetry active
    TEST_CHECK(island::hasVisibleSecondaryIsland(&planA));
    TEST_CHECK(island::hasVisibleSecondaryIsland(&planA, std::wstring_view(L"mon-1")));
    TEST_CHECK(!island::shouldSuspendMedia(/*globalSuspended=*/false, /*primaryFullscreenSuspended=*/true,
                                           /*secondarySuspended=*/false, island::hasVisibleSecondaryIsland(&planA)));
    TEST_CHECK(island::isTelemetrySurfaceVisible(/*locked=*/false, /*primaryFullscreen=*/true,
                                                 /*hasVisibleSecondary=*/true, /*hasVisibleDesktopWidget=*/false));

    // Scenario D: Primary fullscreen + secondary also fullscreen (or PrimaryOnly) -> suspend media & telemetry
    auto planBothFs = coord.updateTopology({mPrimaryFs, mSecondaryFs});
    TEST_CHECK(!island::hasVisibleSecondaryIsland(&planBothFs));
    TEST_CHECK(island::shouldSuspendMedia(/*globalSuspended=*/false, /*primaryFullscreenSuspended=*/true,
                                          /*secondarySuspended=*/false,
                                          island::hasVisibleSecondaryIsland(&planBothFs)));
    TEST_CHECK(!island::isTelemetrySurfaceVisible(/*locked=*/false, /*primaryFullscreen=*/true,
                                                  /*hasVisibleSecondary=*/false, /*hasVisibleDesktopWidget=*/false));

    // Scenario E: Primary fullscreen + desktop widgets enabled -> keep telemetry active; lock screen pauses telemetry
    TEST_CHECK(island::isTelemetrySurfaceVisible(/*locked=*/false, /*primaryFullscreen=*/true,
                                                 /*hasVisibleSecondary=*/false, /*hasVisibleDesktopWidget=*/true));
    TEST_CHECK(!island::isTelemetrySurfaceVisible(/*locked=*/true, /*primaryFullscreen=*/false,
                                                  /*hasVisibleSecondary=*/true, /*hasVisibleDesktopWidget=*/true));

    // Scenario F: Global suspend or secondarySuspended still suspends media even with visible secondary plan
    TEST_CHECK(island::shouldSuspendMedia(/*globalSuspended=*/true, /*primaryFullscreenSuspended=*/true,
                                          /*secondarySuspended=*/false, true));
    TEST_CHECK(island::shouldSuspendMedia(/*globalSuspended=*/false, /*primaryFullscreenSuspended=*/true,
                                          /*secondarySuspended=*/true, true));
}

} // namespace

int main() {
    testMultiMonitorModesAndHotplug();
    testVisibilityRulesAndConfigSerialization();
    testPluginDiscoveryAndSecurity();
    testPluginCardLifecycleRateLimitAndActions();
    testSecondaryMonitorVisibilitySuppression();
    testPerMonitorFullscreenDetectionAndIsolation();

    if (gFailures != 0) {
        std::cerr << "multi_monitor_and_plugin_test FAILED (" << gFailures << " failures)\n";
        return 1;
    }
    std::cout << "multi_monitor_and_plugin_test PASSED\n";
    return 0;
}
