#include "center/app_controller.h"
#include "center/ipc_protocol.h"
#include "center/json_util.h"
#include "center/settings_model.h"
#include "center/theme.h"
#include "center/ui_primitives.h"
#include "center/yoga_layout.h"
#include "squircle.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void expect(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
        ++gFailures;
    }
}

void expectNear(double actual, double expected, double eps, const char* expr, int line) {
    if (std::abs(actual - expected) > eps) {
        std::fprintf(stderr, "FAIL [line %d]: %s (actual=%.4f expected=%.4f)\n", line, expr, actual, expected);
        ++gFailures;
    }
}

#define EXPECT(cond) expect((cond), #cond, __LINE__)
#define EXPECT_NEAR(a, b, eps) expectNear((a), (b), (eps), #a " ~= " #b, __LINE__)

using namespace dotisle::center;

void testThemeTokensAndContrast() {
    const Theme light = makeColorOS17Theme(false, false);
    const Theme dark = makeColorOS17Theme(true, true);

    EXPECT(!light.isDark);
    EXPECT(dark.isDark);
    EXPECT(dark.motion.reducedMotion);
    EXPECT(light.radii.card >= 16.f && light.radii.heroCard >= light.radii.card);
    EXPECT(light.spacing.sidebarWidth >= 200.f);

    // High-clarity typography contrast checks (WCAG AA/AAA)
    EXPECT(Color::contrastRatio(light.colors.textPrimary, light.colors.cardSurface) >= 10.0f);
    EXPECT(Color::contrastRatio(light.colors.textSecondary, light.colors.cardSurface) >= 4.5f);
    EXPECT(Color::contrastRatio(light.colors.textOnAccent, light.colors.accent) >= 4.5f);

    EXPECT(Color::contrastRatio(dark.colors.textPrimary, dark.colors.cardSurface) >= 10.0f);
    EXPECT(Color::contrastRatio(dark.colors.textSecondary, dark.colors.cardSurface) >= 4.5f);
    EXPECT(Color::contrastRatio(dark.colors.textOnAccent, dark.colors.accent) >= 4.5f);

    EXPECT(parseThemeMode("Dark") == ThemeMode::Dark);
    EXPECT(parseThemeMode("Light") == ThemeMode::Light);
    EXPECT(parseThemeMode("System") == ThemeMode::System);
    EXPECT(themeModeToString(ThemeMode::Dark) == "Dark");
}

void testSharedSquircleGeometry() {
    const auto m = island::computeSquircleMetrics(10.f, 20.f, 210.f, 120.f, 20.f);
    EXPECT_NEAR(m.radius, 20.f, 0.01);
    EXPECT_NEAR(m.extX, 25.6f, 0.05);
    EXPECT_NEAR(m.extY, 25.6f, 0.05);
    EXPECT_NEAR(m.ctrlX, m.extX * 0.36f, 0.01);

    // Radius clamped to half of min(width, height)
    const auto pill = island::computeSquircleMetrics(0.f, 0.f, 120.f, 36.f, 999.f);
    EXPECT_NEAR(pill.radius, 18.f, 0.01);
    EXPECT(pill.extY <= 18.01f);
}

void testYogaFlexboxLayout() {
    // 1. Row layout with fixed sidebar + flexGrow content
    auto root = std::make_shared<yoga::Node>();
    root->setFlexDirection(yoga::FlexDirection::Row);
    root->setWidth(1000.f);
    root->setHeight(600.f);

    auto sidebar = std::make_shared<yoga::Node>();
    sidebar->setWidth(220.f);
    auto mainArea = std::make_shared<yoga::Node>();
    mainArea->setFlexGrow(1.f);
    mainArea->setPadding(yoga::Edge::All, 20.f);
    mainArea->setGap(12.f);

    auto card1 = std::make_shared<yoga::Node>();
    card1->setHeight(100.f);
    auto card2 = std::make_shared<yoga::Node>();
    card2->setHeight(140.f);
    mainArea->addChild(card1);
    mainArea->addChild(card2);

    root->addChild(sidebar);
    root->addChild(mainArea);
    root->calculateLayout(1000.f, 600.f);

    EXPECT_NEAR(sidebar->layoutLeft(), 0.f, 0.01);
    EXPECT_NEAR(sidebar->layoutWidth(), 220.f, 0.01);
    EXPECT_NEAR(sidebar->layoutHeight(), 600.f, 0.01);
    EXPECT_NEAR(mainArea->layoutLeft(), 220.f, 0.01);
    EXPECT_NEAR(mainArea->layoutWidth(), 780.f, 0.01);
    EXPECT_NEAR(card1->layoutLeft(), 20.f, 0.01);
    EXPECT_NEAR(card1->layoutTop(), 20.f, 0.01);
    EXPECT_NEAR(card1->layoutWidth(), 740.f, 0.01);
    EXPECT_NEAR(card2->layoutTop(), 132.f, 0.01); // 20 + 100 + 12

    // 2. Justify::SpaceBetween + Align::Center
    auto bar = std::make_shared<yoga::Node>();
    bar->setFlexDirection(yoga::FlexDirection::Row);
    bar->setJustifyContent(yoga::Justify::SpaceBetween);
    bar->setAlignItems(yoga::Align::Center);
    bar->setWidth(400.f);
    bar->setHeight(60.f);

    auto left = std::make_shared<yoga::Node>();
    left->setWidth(80.f);
    left->setHeight(20.f);
    auto right = std::make_shared<yoga::Node>();
    right->setWidth(100.f);
    right->setHeight(30.f);
    bar->addChild(left);
    bar->addChild(right);
    bar->calculateLayout(400.f, 60.f);

    EXPECT_NEAR(left->layoutLeft(), 0.f, 0.01);
    EXPECT_NEAR(left->layoutTop(), 20.f, 0.01);
    EXPECT_NEAR(right->layoutLeft(), 300.f, 0.01);
    EXPECT_NEAR(right->layoutTop(), 15.f, 0.01);

    // 3. FlexWrap + MeasureFunc
    auto wrapBox = std::make_shared<yoga::Node>();
    wrapBox->setFlexDirection(yoga::FlexDirection::Row);
    wrapBox->setFlexWrap(yoga::FlexWrap::Wrap);
    wrapBox->setGap(10.f);
    wrapBox->setWidth(210.f);
    for (int i = 0; i < 3; ++i) {
        auto chip = std::make_shared<yoga::Node>();
        chip->setMeasureFunc([](float, yoga::MeasureMode, float, yoga::MeasureMode) {
            return yoga::Size{100.f, 30.f};
        });
        wrapBox->addChild(chip);
    }
    wrapBox->calculateLayout(210.f, yoga::kUndefined);
    EXPECT_NEAR(wrapBox->children()[0]->layoutTop(), 0.f, 0.01);
    EXPECT_NEAR(wrapBox->children()[1]->layoutLeft(), 110.f, 0.01);
    EXPECT_NEAR(wrapBox->children()[2]->layoutTop(), 40.f, 0.01);
    EXPECT_NEAR(wrapBox->layoutHeight(), 70.f, 0.01);
}

void testJsonAndSettingsPersistence() {
    // Parse with UTF-8 Chinese, escaped unicode, numbers, booleans, null
    const std::string raw = R"({
        "dockMode": "Side",
        "CompactWidth": 320,
        "FontSize": 99,
        "IslandOpacity": 10,
        "CapsuleCornerRadius": null,
        "IslandMaterial": "LiquidGlass",
        "SettingsTheme": "Dark",
        "DesktopWidgets": [{"kind": "clock", "name": "时钟"}],
        "CustomPreservedKey": "keep-me"
    })";

    const auto tempDir = std::filesystem::temp_directory_path() / "dotisle_center_phase1_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    const auto settingsPath = tempDir / "settings.json";
    {
        std::ofstream ofs(settingsPath, std::ios::binary);
        ofs << raw;
    }

    json::Object preserved;
    std::string err;
    IslandSettings loaded = loadSettingsFile(settingsPath, &preserved, &err);
    EXPECT(err.empty());
    EXPECT(loaded.dockMode == "Side");
    EXPECT_NEAR(loaded.compactWidth, 320.0, 0.01);
    EXPECT_NEAR(loaded.fontSize, 20.0, 0.01);            // Clamped to max 20
    EXPECT_NEAR(loaded.islandOpacity, 25.0, 0.01);       // Clamped to min 25
    EXPECT_NEAR(loaded.capsuleCornerRadius, 21.0, 0.01); // null -> default 21
    EXPECT(loaded.islandMaterial == "Acrylic");          // legacy LiquidGlass -> Acrylic
    EXPECT(loaded.settingsTheme == ThemeMode::Dark);

    // Modify one setting and save; ensure unknown keys are preserved
    loaded.hoverExpand = true;
    loaded.compactWidth = 280.0;
    EXPECT(saveSettingsFile(settingsPath, loaded, &preserved, &err));
    EXPECT(err.empty());

    json::Object afterSave;
    IslandSettings reloaded = loadSettingsFile(settingsPath, &afterSave, &err);
    EXPECT(err.empty());
    EXPECT(reloaded.hoverExpand == true);
    EXPECT_NEAR(reloaded.compactWidth, 280.0, 0.01);
    EXPECT(afterSave.contains("CustomPreservedKey"));
    EXPECT(afterSave["CustomPreservedKey"].asString() == "keep-me");
    EXPECT(afterSave.contains("DesktopWidgets"));
    EXPECT(afterSave["DesktopWidgets"].isArray());

    std::filesystem::remove_all(tempDir, ec);
}

void testIpcProtocolFraming() {
    const std::string req = encodeSettingUpdateRequest("CompactWidth", json::Value(300));
    EXPECT(req.ends_with("\n"));
    auto parsedReq = json::parse(req);
    EXPECT(parsedReq.has_value() && parsedReq->isObject());
    EXPECT_NEAR(parsedReq->find("version")->asNumber(), 1.0, 0.01);
    EXPECT(parsedReq->find("command")->asString() == "update");
    EXPECT(parsedReq->find("value")->find("key")->asString() == "CompactWidth");
    EXPECT_NEAR(parsedReq->find("value")->find("value")->asNumber(), 300.0, 0.01);

    const std::string stateLine = R"({
        "success": true,
        "version": "5.6.2",
        "renderer": "Direct2D 1.1 POC",
        "processId": 4242,
        "islandVisible": true,
        "expanded": false,
        "isPlaying": true,
        "title": "Afterglow",
        "artist": "DotIsle",
        "settings": {
            "dockMode": "Taskbar",
            "HoverExpand": true,
            "CompactWidth": 310,
            "FontSize": 15,
            "SettingsTheme": "Dark"
        }
    })";
    const IslandSnapshot snap = parseStateSnapshot(stateLine);
    EXPECT(snap.connected);
    EXPECT(snap.version == "5.6.2");
    EXPECT(snap.processId == 4242u);
    EXPECT(snap.isPlaying);
    EXPECT(snap.title == "Afterglow");
    EXPECT(snap.hasSettings);
    EXPECT(snap.settings.dockMode == "Taskbar");
    EXPECT(snap.settings.hoverExpand);
    EXPECT_NEAR(snap.settings.compactWidth, 310.0, 0.01);
    EXPECT(snap.settings.settingsTheme == ThemeMode::Dark);
}

void testShellLayoutAndInteractions() {
    AppController app;
    std::vector<std::pair<std::string, json::Value>> sent;
    int refreshCount = 0;
    app.setCommandSink(CommandSink{
        .sendCommand = [&](std::string_view cmd, const json::Value& val) {
            sent.emplace_back(std::string(cmd), val);
        },
        .requestRefresh = [&]() { ++refreshCount; },
    });

    IslandSnapshot snap;
    snap.connected = true;
    snap.version = "5.6.2";
    snap.renderer = "Direct2D 1.1";
    snap.processId = 1337;
    snap.islandVisible = true;
    snap.title = "晚风经过海岸";
    snap.artist = "DotIsle";
    snap.isPlaying = true;
    app.applySnapshot(snap);
    app.rebuildAndLayout(1080.f, 720.f);

    // Verify two-column shell bounds
    Widget* sidebar = app.uiTree().findById("sidebar");
    Widget* scroll = app.uiTree().findById("content-scroll");
    Widget* hero = app.uiTree().findById("overview-hero");
    EXPECT(sidebar != nullptr && scroll != nullptr && hero != nullptr);
    EXPECT_NEAR(sidebar->bounds.width, app.theme().spacing.sidebarWidth, 0.5);
    EXPECT_NEAR(scroll->bounds.x, sidebar->bounds.width, 0.5);
    EXPECT_NEAR(scroll->bounds.width, 1080.f - sidebar->bounds.width, 0.5);
    EXPECT(hero->bounds.x >= scroll->bounds.x);
    EXPECT(hero->bounds.right() <= scroll->bounds.right() + 0.5f);

    // Click quick switch on Overview -> emits IPC update
    Widget* swKeep = app.uiTree().findById("quick-keep-visible");
    EXPECT(swKeep != nullptr);
    const float swX = swKeep->bounds.x + swKeep->bounds.width * 0.5f;
    const float swY = swKeep->bounds.y + swKeep->bounds.height * 0.5f;
    EXPECT(app.uiTree().onPointerDown(swX, swY));
    EXPECT(app.uiTree().onPointerUp(swX, swY));
    EXPECT(app.settings().keepVisible == true);
    EXPECT(!sent.empty() && sent.back().first == "update");
    EXPECT(sent.back().second.find("key")->asString() == "IslandKeepVisibleEnabled");

    // Navigate to Core Island Settings via clicking sidebar nav item
    Widget* navIsland = app.uiTree().findById("nav-island");
    EXPECT(navIsland != nullptr);
    const float navX = navIsland->bounds.x + 40.f;
    const float navY = navIsland->bounds.y + navIsland->bounds.height * 0.5f;
    EXPECT(app.uiTree().onPointerDown(navX, navY));
    EXPECT(app.uiTree().onPointerUp(navX, navY));
    EXPECT(app.currentPage() == NavPage::IslandSettings);

    // Core Island Settings should overflow 720dp height and allow wheel scrolling
    scroll = app.uiTree().findById("content-scroll");
    EXPECT(scroll != nullptr);
    EXPECT(app.uiTree().maxScrollY > 100.f);
    EXPECT(app.uiTree().onWheel(scroll->bounds.x + 100.f, scroll->bounds.y + 100.f, -120.f));
    EXPECT(app.uiTree().targetScrollY > 0.f);
    EXPECT(app.uiTree().tickAnimations(0.05f, app.theme()));

    // SegmentedControl click to select "侧边吸附" (index 1 of 3)
    app.uiTree().scrollY = 0.f;
    app.uiTree().targetScrollY = 0.f;
    app.rebuildAndLayout(1080.f, 720.f);
    Widget* segDock = app.uiTree().findById("seg-dock-mode");
    EXPECT(segDock != nullptr);
    const float segMidX = segDock->bounds.x + segDock->bounds.width * 0.5f;
    const float segMidY = segDock->bounds.y + segDock->bounds.height - 12.f;
    EXPECT(app.uiTree().onPointerDown(segMidX, segMidY));
    EXPECT(app.uiTree().onPointerUp(segMidX, segMidY));
    EXPECT(app.settings().dockMode == "Side");

    // Keyboard Tab + Space on theme toggle
    EXPECT(app.uiTree().onKeyDown(KeyCode::Tab, false));
    EXPECT(!app.uiTree().focusedId.empty());
    app.toggleDarkLight();
    EXPECT(app.isDarkActive());

    // Placeholder pages load cleanly
    app.navigate(NavPage::Widgets);
    EXPECT(app.uiTree().findById("ph-hero") != nullptr);
    app.navigate(NavPage::SystemUpdates);
    EXPECT(app.uiTree().findById("ph-hero") != nullptr);
    EXPECT(refreshCount == 0);
}

} // namespace

int main() {
    testThemeTokensAndContrast();
    testSharedSquircleGeometry();
    testYogaFlexboxLayout();
    testJsonAndSettingsPersistence();
    testIpcProtocolFraming();
    testShellLayoutAndInteractions();

    if (gFailures > 0) {
        std::fprintf(stderr, "control_center_test FAILED with %d error(s)\n", gFailures);
        return 1;
    }
    std::printf("control_center_test PASSED (all 6 suites)\n");
    return 0;
}
