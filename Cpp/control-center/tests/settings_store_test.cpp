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
    store.syncToRaw();
    CC_CHECK(store.settings().islandOpacity == 30);
    CC_CHECK(store.settings().compactWidth == 420);

    std::cout << "settings_store_test PASSED\n";
    return 0;
}
