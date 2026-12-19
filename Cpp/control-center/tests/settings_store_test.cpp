#include "cc/settings_store.h"

#include "test_check.h"
#include <filesystem>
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
    reloaded.settings().desktopWidgets[0].opacity = 0.72;
    reloaded.settings().desktopWidgets[0].locked = true;
    reloaded.settings().desktopWidgets[0].displayId = "DISPLAY2";
    const auto jsonOut = reloaded.toJsonString(false);
    SettingsStore round2;
    CC_CHECK(round2.loadFromJson(jsonOut));
    CC_CHECK(round2.settings().widgetSystemEnabled == false);
    CC_CHECK(round2.settings().desktopWidgets.size() == 1);
    CC_CHECK(round2.settings().desktopWidgets[0].locked == true);
    CC_CHECK(round2.settings().desktopWidgets[0].displayId == "DISPLAY2");
    CC_CHECK(round2.raw().find("WeatherCity")->asString() == "上海");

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

    std::cout << "settings_store_test PASSED\n";
    return 0;
}
