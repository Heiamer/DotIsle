#include "multi_monitor.h"
#include "plugin_cards.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("dotisle_pr5_" + tag + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void writeTextFile(const std::filesystem::path& filePath, const std::string& content) {
    std::filesystem::create_directories(filePath.parent_path());
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void testMultiMonitorDpiAndClamping() {
    using namespace island::multi_monitor;

    PlacementParams params;
    params.canvasWidth = 440.0;
    params.canvasHeight = 320.0;
    params.topOffset = 10.0;
    params.gap = 4.0;

    // 100% DPI (96) on 1920x1040 work area.
    const Rect r100 = computeMonitorPlacement({0, 0, 1920, 1040}, 96, params);
    CHECK(r100.valid());
    CHECK(r100.width() == 440);
    CHECK(r100.height() == 320);
    CHECK(r100.left == (1920 - 440) / 2);
    CHECK(r100.top == -6);

    // 150% DPI (144) on secondary monitor to the right (x=1920..4480, 2560x1400).
    const Rect r150 = computeMonitorPlacement({1920, 0, 4480, 1400}, 144, params);
    CHECK(r150.valid());
    CHECK(r150.width() == 660);
    CHECK(r150.height() == 480);
    CHECK(r150.left == 1920 + (2560 - 660) / 2);
    CHECK(r150.top == -9);

    // Negative coordinate monitor (left of primary) at 200% DPI (192).
    const Rect rLeft = computeMonitorPlacement({-1920, 0, 0, 1040}, 192, params);
    CHECK(rLeft.valid());
    CHECK(rLeft.width() == 880);
    CHECK(rLeft.left >= -1920 && rLeft.right <= 0);

    // Extreme narrow monitor after resolution change must clamp safely inside workArea.
    const Rect rSmall = computeMonitorPlacement({100, 50, 400, 400}, 96, params);
    CHECK(rSmall.valid());
    CHECK(rSmall.left == 100);
}

void testMultiMonitorZeroGhostIslandsAndFullscreenIsolation() {
    using namespace island::multi_monitor;

    const MonitorInfo m1{L"MON-1", L"\\\\.\\DISPLAY1", L"Display 1", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true, 1};
    const MonitorInfo m2{L"MON-2", L"\\\\.\\DISPLAY2", L"Display 2", {1920, 0, 4480, 1400}, {1920, 0, 4480, 1440}, 144, false, 2};
    const MonitorInfo m3{L"MON-3", L"\\\\.\\DISPLAY3", L"Display 3", {-1920, 0, 0, 1040}, {-1920, 0, 0, 1080}, 120, false, 3};

    PlacementParams params;

    // 1. Disabled multi-monitor => zero secondary islands.
    Config cfg;
    cfg.enabled = false;
    cfg.enabledDisplays = {L"MON-2", L"MON-3"};
    CHECK(planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-1", {}, params).empty());

    // 2. Single monitor even when enabled => zero ghost secondary islands.
    cfg.enabled = true;
    cfg.enabledDisplays = {L"MON-1", L"MON-2"};
    CHECK(planSecondaryIslands({m1}, L"MON-1", cfg, L"MON-1", {}, params).empty());

    // 3. Multi-monitor enabled but enabledDisplays empty => zero ghost islands.
    cfg.enabledDisplays.clear();
    CHECK(planSecondaryIslands({m1, m2}, L"MON-1", cfg, L"MON-1", {}, params).empty());

    // 4. Only MON-2 configured => only MON-2 planned, MON-3 is NOT created.
    cfg.enabledDisplays = {L"MON-2", L"MON-UNPLUGGED"};
    auto plans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-2", {}, params);
    CHECK(plans.size() == 1);
    CHECK(plans[0].monitor.id == L"MON-2");
    CHECK(plans[0].visible);
    CHECK(!plans[0].fullscreenHidden);
    CHECK(plans[0].routedActive);

    // 5. Per-monitor fullscreen isolation: fullscreen on MON-2 hides ONLY MON-2; MON-3 stays visible.
    cfg.enabledDisplays = {L"MON-2", L"MON-3"};
    cfg.perMonitorFullscreenHide = true;
    std::map<std::wstring, bool> fsMap{{L"MON-1", true}, {L"MON-2", true}, {L"MON-3", false}};
    plans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-3", fsMap, params);
    CHECK(plans.size() == 2);
    CHECK(plans[0].monitor.id == L"MON-2");
    CHECK(plans[0].fullscreenHidden);
    CHECK(!plans[0].visible);
    CHECK(plans[1].monitor.id == L"MON-3");
    CHECK(!plans[1].fullscreenHidden);
    CHECK(plans[1].visible);

    // 6. Routing mode ActiveMonitor routes active state only to foreground monitor.
    cfg.routingMode = RoutingMode::ActiveMonitor;
    plans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-3", {}, params);
    CHECK(plans.size() == 2);
    CHECK(!plans[0].routedActive);
    CHECK(plans[1].routedActive);

    // 7. Hotplug removal of MON-2 leaves only MON-3 (no stale/ghost MON-2).
    plans = planSecondaryIslands({m1, m3}, L"MON-1", cfg, L"MON-1", {}, params);
    CHECK(plans.size() == 1);
    CHECK(plans[0].monitor.id == L"MON-3");
}

void testMultiMonitorRoutingModeDecisions() {
    using namespace island::multi_monitor;

    const MonitorInfo m1{L"MON-1", L"\\\\.\\DISPLAY1", L"Display 1", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true, 1};
    const MonitorInfo m2{L"MON-2", L"\\\\.\\DISPLAY2", L"Display 2", {1920, 0, 4480, 1400}, {1920, 0, 4480, 1440}, 144, false, 2};
    const MonitorInfo m3{L"MON-3", L"\\\\.\\DISPLAY3", L"Display 3", {-1920, 0, 0, 1040}, {-1920, 0, 0, 1080}, 120, false, 3};

    PlacementParams params;
    Config cfg;
    cfg.enabled = true;
    cfg.enabledDisplays = {L"MON-2", L"MON-3"};

    // 1. Mirror: secondary mirrors both notices and expanded state.
    cfg.routingMode = RoutingMode::Mirror;
    auto mirrorPlans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-1", {}, params);
    CHECK(mirrorPlans.size() == 2);
    for (const auto& plan : mirrorPlans) {
        const auto noticeDecision = evaluateSecondaryRouting(plan, true, false);
        CHECK(noticeDecision.allowRender);
        CHECK(noticeDecision.allowNotice);
        CHECK(noticeDecision.allowExpanded);
        CHECK(!noticeDecision.clampToCompact);

        const auto expandedDecision = evaluateSecondaryRouting(plan, false, true);
        CHECK(expandedDecision.allowRender);
        CHECK(expandedDecision.allowExpanded);
        CHECK(!expandedDecision.clampToCompact);
    }

    // 2. PrimaryOnly: secondary suppresses notices and clamps expanded state to compact pill.
    cfg.routingMode = RoutingMode::PrimaryOnly;
    auto primaryOnlyPlans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-2", {}, params);
    CHECK(primaryOnlyPlans.size() == 2);
    for (const auto& plan : primaryOnlyPlans) {
        CHECK(!plan.routedActive);
        const auto noticeDecision = evaluateSecondaryRouting(plan, true, false);
        CHECK(!noticeDecision.allowRender);
        CHECK(!noticeDecision.allowNotice);

        const auto expandedDecision = evaluateSecondaryRouting(plan, false, true);
        CHECK(expandedDecision.allowRender);
        CHECK(!expandedDecision.allowExpanded);
        CHECK(expandedDecision.clampToCompact);

        const auto compactDecision = evaluateSecondaryRouting(plan, false, false);
        CHECK(compactDecision.allowRender);
        CHECK(!compactDecision.clampToCompact);
    }

    // 3. ActiveMonitor: only focused monitor (MON-3) receives notices and expanded state;
    // non-focused secondary (MON-2) suppresses notices and clamps expanded state.
    cfg.routingMode = RoutingMode::ActiveMonitor;
    auto activePlans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-3", {}, params);
    CHECK(activePlans.size() == 2);
    CHECK(activePlans[0].monitor.id == L"MON-2");
    CHECK(activePlans[1].monitor.id == L"MON-3");

    const auto inactiveNotice = evaluateSecondaryRouting(activePlans[0], true, false);
    CHECK(!inactiveNotice.allowRender);
    CHECK(!inactiveNotice.allowNotice);
    const auto inactiveExpanded = evaluateSecondaryRouting(activePlans[0], false, true);
    CHECK(inactiveExpanded.allowRender);
    CHECK(inactiveExpanded.clampToCompact);

    const auto focusedNotice = evaluateSecondaryRouting(activePlans[1], true, false);
    CHECK(focusedNotice.allowRender);
    CHECK(focusedNotice.allowNotice);
    const auto focusedExpanded = evaluateSecondaryRouting(activePlans[1], false, true);
    CHECK(focusedExpanded.allowRender);
    CHECK(focusedExpanded.allowExpanded);
    CHECK(!focusedExpanded.clampToCompact);

    // 4. Fullscreen-hidden secondary never renders regardless of routing mode.
    cfg.routingMode = RoutingMode::Mirror;
    auto fsPlans = planSecondaryIslands({m1, m2}, L"MON-1", cfg, L"MON-2", {{L"MON-2", true}}, params);
    CHECK(fsPlans.size() == 1);
    CHECK(!fsPlans[0].visible);
    const auto hiddenDecision = evaluateSecondaryRouting(fsPlans[0], false, false);
    CHECK(!hiddenDecision.allowRender);
}

void testPluginManifestValidationAdversarial() {
    using namespace island::plugin_cards;

    Manifest m;
    Diagnostic diag;

    // Valid manifest.
    const std::string validManifest = R"({
        "schemaVersion": 1,
        "id": "weather-mini",
        "name": "Weather Mini",
        "version": "1.2.0",
        "description": "Local weather card",
        "dataFile": "state.json",
        "card": {
            "title": "Weather",
            "subtitle": "Hangzhou",
            "accent": "#38BDF8",
            "icon": "weather",
            "maxLines": 3
        }
    })";
    CHECK(parseManifestJson(validManifest, "weather-mini", m, diag));
    CHECK(m.id == "weather-mini");
    CHECK(m.maxLines == 3);
    CHECK(m.accentColor == "#38BDF8");

    // Wrong schema version.
    CHECK(!parseManifestJson(R"({"schemaVersion":2,"id":"a","name":"A","version":"1.0.0","card":{"title":"T"}})", "a", m, diag));
    CHECK(diag.code == "UNSUPPORTED_SCHEMA");

    // Missing required fields.
    CHECK(!parseManifestJson(R"({"schemaVersion":1,"id":"a","version":"1.0.0","card":{"title":"T"}})", "a", m, diag));
    CHECK(diag.code == "MISSING_NAME");

    // Path traversal in dataFile.
    CHECK(!parseManifestJson(R"({"schemaVersion":1,"id":"a","name":"A","version":"1.0.0","dataFile":"../secret.json","card":{"title":"T"}})", "a", m, diag));
    CHECK(diag.code == "UNSAFE_DATA_FILE");

    CHECK(!parseManifestJson(R"({"schemaVersion":1,"id":"a","name":"A","version":"1.0.0","dataFile":"C:\\Windows\\win.ini","card":{"title":"T"}})", "a", m, diag));
    CHECK(diag.code == "UNSAFE_DATA_FILE");

    // Invalid plugin ID / directory mismatch.
    CHECK(!parseManifestJson(R"({"schemaVersion":1,"id":"../evil","name":"A","version":"1.0.0","card":{"title":"T"}})", "../evil", m, diag));
    CHECK(diag.code == "INVALID_PLUGIN_ID");

    CHECK(!parseManifestJson(R"({"schemaVersion":1,"id":"other-id","name":"A","version":"1.0.0","card":{"title":"T"}})", "folder-id", m, diag));
    CHECK(diag.code == "ID_DIRECTORY_MISMATCH");

    // Corrupted JSON.
    CHECK(!parseManifestJson("{not valid json", "bad", m, diag));
    CHECK(diag.code == "MANIFEST_INVALID_JSON");

    // Oversized manifest (> 32 KiB).
    std::string huge(kMaxManifestBytes + 128, ' ');
    CHECK(!parseManifestJson(huge, "huge", m, diag));
    CHECK(diag.code == "MANIFEST_TOO_LARGE");

    // Unsafe directory paths.
    CHECK(!isSafeDirectoryPath("C:\\Plugins\\..\\System32"));
    CHECK(!isSafeDirectoryPath("\\\\server\\share\\plugins"));
    CHECK(isSafeDirectoryPath("C:\\DotIsle\\Data\\PluginCards"));
}

void testPluginDirectoryScanAndZeroFakeCards() {
    using namespace island::plugin_cards;

    TempDir tmp("plugins");
    Config cfg;
    cfg.enabled = true;
    cfg.maxCards = 8;

    // 1. Empty plugin directory => zero cards, zero diagnostics.
    auto emptyRes = scanPluginDirectory(tmp.path, cfg);
    CHECK(emptyRes.cards.empty());
    CHECK(emptyRes.diagnostics.empty());
    CHECK(emptyRes.discoveredPlugins == 0);

    // 2. Valid active plugin.
    writeTextFile(tmp.path / "build-status" / "manifest.json", R"({
        "schemaVersion": 1,
        "id": "build-status",
        "name": "Build Status",
        "version": "1.0.0",
        "card": { "title": "CI Build", "icon": "code", "maxLines": 2 }
    })");
    writeTextFile(tmp.path / "build-status" / "state.json", R"({
        "active": true,
        "value": "PASS",
        "detail": "main @ 1c4681c",
        "lines": ["Line 1", "Line 2", "Line 3 should be truncated"],
        "progress": 0.75
    })");

    // 3. Valid plugin with inactive state => must NOT produce fake/placeholder card.
    writeTextFile(tmp.path / "inactive-card" / "manifest.json", R"({
        "schemaVersion": 1,
        "id": "inactive-card",
        "name": "Inactive Card",
        "version": "1.0.0",
        "card": { "title": "Idle" }
    })");
    writeTextFile(tmp.path / "inactive-card" / "state.json", R"({"active": false, "value": "Hidden"})");

    // 4. Valid plugin with missing state.json => zero cards, no crash.
    writeTextFile(tmp.path / "no-state" / "manifest.json", R"({
        "schemaVersion": 1,
        "id": "no-state",
        "name": "No State",
        "version": "1.0.0",
        "card": { "title": "No State" }
    })");

    // 5. Corrupted JSON plugin => isolated in diagnostics, does not affect valid plugin.
    writeTextFile(tmp.path / "broken-json" / "manifest.json", "{ corrupted_manifest");

    // 6. Path traversal plugin => rejected in diagnostics.
    writeTextFile(tmp.path / "evil-path" / "manifest.json", R"({
        "schemaVersion": 1,
        "id": "evil-path",
        "name": "Evil",
        "version": "1.0.0",
        "dataFile": "..\\outside.json",
        "card": { "title": "Evil" }
    })");

    auto res = scanPluginDirectory(tmp.path, cfg);
    CHECK(res.discoveredPlugins == 5);
    CHECK(res.validPlugins == 3);
    CHECK(res.rejectedPlugins == 2);
    CHECK(res.cards.size() == 1);
    CHECK(res.cards[0].pluginId == "build-status");
    CHECK(res.cards[0].value == "PASS");
    CHECK(res.cards[0].lines.size() == 2); // bounded by maxLines=2
    CHECK(res.cards[0].progress.has_value() && *res.cards[0].progress == 0.75);
    CHECK(res.diagnostics.size() == 2);

    // 7. Disabled config => zero cards even when valid plugins exist.
    cfg.enabled = false;
    auto disabledRes = scanPluginDirectory(tmp.path, cfg);
    CHECK(disabledRes.cards.empty());
}

void testMonitorIdentifyOverlayPlans() {
    using namespace island::multi_monitor;

    const MonitorInfo m1{L"MON-1", L"\\\\.\\DISPLAY1", L"显示器 1 · 主屏 (1920×1080)", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true, 1};
    const MonitorInfo m2{L"MON-2", L"\\\\.\\DISPLAY2", L"显示器 2 (2560×1440)", {1920, 0, 4480, 1400}, {1920, 0, 4480, 1440}, 144, false, 2};
    const MonitorInfo invalid{L"MON-BAD", L"\\\\.\\DISPLAY3", L"Invalid", {0, 0, 0, 0}, {0, 0, 0, 0}, 96, false, 3};

    const auto plans = planMonitorIdentifyOverlays({m1, m2, invalid});
    CHECK(plans.size() == 2);
    CHECK(plans[0].number == 1);
    CHECK(plans[0].monitorId == L"MON-1");
    CHECK(plans[0].bounds.valid());
    CHECK(plans[0].bounds.left >= m1.workArea.left && plans[0].bounds.right <= m1.workArea.right);
    CHECK(plans[0].bounds.top >= m1.workArea.top && plans[0].bounds.bottom <= m1.workArea.bottom);

    CHECK(plans[1].number == 2);
    CHECK(plans[1].monitorId == L"MON-2");
    CHECK(plans[1].bounds.valid());
    CHECK(plans[1].bounds.left >= m2.workArea.left && plans[1].bounds.right <= m2.workArea.right);
    CHECK(plans[1].bounds.width() > plans[0].bounds.width()); // 144 DPI scales larger than 96 DPI
}

void testCursorMonitorRoutingMode() {
    using namespace island::multi_monitor;

    bool valid = false;
    CHECK(routingModeFromString(L"CursorMonitor", &valid) == RoutingMode::CursorMonitor);
    CHECK(valid);
    CHECK(routingModeToString(RoutingMode::CursorMonitor) == L"CursorMonitor");

    const MonitorInfo m1{L"MON-1", L"\\\\.\\DISPLAY1", L"Primary", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, 96, true, 1};
    const MonitorInfo m2{L"MON-2", L"\\\\.\\DISPLAY2", L"Secondary", {1920, 0, 3840, 1040}, {1920, 0, 3840, 1080}, 96, false, 2};
    const MonitorInfo m3{L"MON-3", L"\\\\.\\DISPLAY3", L"Third", {3840, 0, 5760, 1040}, {3840, 0, 5760, 1080}, 96, false, 3};

    Config cfg;
    cfg.enabled = true;
    cfg.routingMode = RoutingMode::CursorMonitor;
    cfg.enabledDisplays = {L"MON-2", L"MON-3"};

    PlacementParams params{};
    const auto plans = planSecondaryIslands({m1, m2, m3}, L"MON-1", cfg, L"MON-3", {}, params);
    CHECK(plans.size() == 2);
    CHECK(plans[0].monitor.id == L"MON-2" && !plans[0].routedActive);
    CHECK(plans[1].monitor.id == L"MON-3" && plans[1].routedActive);
}

} // namespace

int main() {
    testMultiMonitorDpiAndClamping();
    testMultiMonitorZeroGhostIslandsAndFullscreenIsolation();
    testMultiMonitorRoutingModeDecisions();
    testPluginManifestValidationAdversarial();
    testPluginDirectoryScanAndZeroFakeCards();
    testMonitorIdentifyOverlayPlans();
    testCursorMonitorRoutingMode();

    if (gFailures > 0) {
        std::fprintf(stderr, "multi_monitor_plugin_test FAILED with %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("multi_monitor_plugin_test PASSED\n");
    return 0;
}
