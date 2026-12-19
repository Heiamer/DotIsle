#include "cc/widget_catalog.h"

#include "test_check.h"
#include <iostream>
#include <set>
#include <string>

int main() {
    using namespace dotisle::cc;

    // 1. All 42 DotIsle widgets present with unique serde camelCase kinds
    const auto& all = widgetCatalog();
    CC_CHECK(all.size() == 42);
    std::set<std::string> kinds;
    for (const auto& entry : all) {
        CC_CHECK(!entry.kind.empty());
        CC_CHECK(!entry.title.empty());
        CC_CHECK(!entry.description.empty());
        CC_CHECK(entry.defaultSize == "small" || entry.defaultSize == "medium");
        kinds.emplace(entry.kind);
    }
    CC_CHECK(kinds.size() == 42);

    // 2. Category partitioning sums to 42 with zero loss
    const std::size_t cClock = widgetCategoryCount(WidgetCategory::ClockCalendar);
    const std::size_t cMusic = widgetCategoryCount(WidgetCategory::MusicDesktop);
    const std::size_t cSys = widgetCategoryCount(WidgetCategory::SystemMonitor);
    const std::size_t cWeather = widgetCategoryCount(WidgetCategory::WeatherTools);
    CC_CHECK(cClock > 0 && cMusic > 0 && cSys > 0 && cWeather > 0);
    CC_CHECK(cClock + cMusic + cSys + cWeather == widgetCategoryCount(WidgetCategory::All));
    CC_CHECK(filterWidgetCatalog(WidgetCategory::SystemMonitor).size() == cSys);
    CC_CHECK(filterWidgetCatalog(WidgetCategory::All).size() == 42);

    // 3. Key lookup & display names
    CC_CHECK(findWidgetCatalogEntry("music") != nullptr);
    CC_CHECK(findWidgetCatalogEntry("systemPro") != nullptr);
    CC_CHECK(findWidgetCatalogEntry("nonexistent_kind") == nullptr);
    CC_CHECK(widgetKindDisplayName("clock") == "时钟");
    CC_CHECK(widgetKindDisplayName("hydration") == "饮水打卡");

    // 4. Size, material normalization & legacy compatibility
    CC_CHECK(normalizeWidgetSize("small") == "small");
    CC_CHECK(normalizeWidgetSize("4x4") == "large");
    CC_CHECK(normalizeWidgetSize("unknown") == "medium");
    CC_CHECK(widgetSizeGridLabel("small") == "2×2");
    CC_CHECK(widgetSizeGridLabel("medium") == "4×2");
    CC_CHECK(widgetSizeGridLabel("large") == "4×4");
    CC_CHECK(normalizeWidgetMaterial("lumen", true) == "solidDark");
    CC_CHECK(normalizeWidgetMaterial("acrylic", false) == "solidLight");
    CC_CHECK(normalizeWidgetMaterial("solidLight", true) == "solidLight");
    CC_CHECK(normalizeWidgetMaterial("couiLight", true) == "couiLight");
    CC_CHECK(normalizeWidgetMaterial("couiDark", false) == "couiDark");
    // Backward compatibility: legacy m3eLight / m3eDark seamlessly map to couiLight / couiDark
    CC_CHECK(normalizeWidgetMaterial("m3eLight", true) == "couiLight");
    CC_CHECK(normalizeWidgetMaterial("m3eDark", false) == "couiDark");
    CC_CHECK(!isCouiWidgetMaterial("solidDark") && !isCouiWidgetMaterial("solidLight"));
    CC_CHECK(isCouiWidgetMaterial("couiLight") && isCouiWidgetMaterial("couiDark"));
    CC_CHECK(widgetMaterialIndex("solidDark") == 0 && widgetMaterialIndex("solidLight") == 1 &&
             widgetMaterialIndex("couiLight") == 2 && widgetMaterialIndex("couiDark") == 3 &&
             widgetMaterialIndex("m3eLight") == 2 && widgetMaterialIndex("m3eDark") == 3);
    CC_CHECK(widgetMaterialFromIndex(0) == "solidDark" && widgetMaterialFromIndex(1) == "solidLight" &&
             widgetMaterialFromIndex(2) == "couiLight" && widgetMaterialFromIndex(3) == "couiDark");
    CC_CHECK(widgetMaterialDisplayLabel("solidDark") == "纯黑曜石");
    CC_CHECK(widgetMaterialDisplayLabel("solidLight") == "纯白极简");
    CC_CHECK(widgetMaterialDisplayLabel("couiLight") == "ColorOS 17 浅色");
    CC_CHECK(widgetMaterialDisplayLabel("couiDark") == "ColorOS 17 深色");
    CC_CHECK(widgetMaterialDisplayLabel("m3eLight") == "ColorOS 17 浅色");
    CC_CHECK(widgetMaterialDisplayLabel("m3eDark") == "ColorOS 17 深色");

    // 4b. ColorOS 17 theme JSON round-trip preserves couiLight / couiDark and migrates legacy m3eLight / m3eDark
    {
        JsonValue couiObj = JsonValue::object();
        couiObj.set("id", "w-coui-1");
        couiObj.set("kind", "music");
        couiObj.set("size", "large");
        couiObj.set("material", "couiLight");
        const auto couiItem = DesktopWidgetItem::fromJson(couiObj, true);
        CC_CHECK(couiItem.material == "couiLight");
        CC_CHECK(couiItem.size == "large");
        CC_CHECK(couiItem.toJson().find("material")->asString() == "couiLight");

        JsonValue couiDarkObj = JsonValue::object();
        couiDarkObj.set("id", "w-coui-2");
        couiDarkObj.set("kind", "system");
        couiDarkObj.set("size", "medium");
        couiDarkObj.set("material", "couiDark");
        const auto couiDarkItem = DesktopWidgetItem::fromJson(couiDarkObj, false);
        CC_CHECK(couiDarkItem.material == "couiDark");
        CC_CHECK(couiDarkItem.toJson().find("material")->asString() == "couiDark");

        // Legacy m3eLight / m3eDark JSON auto-migrates to couiLight / couiDark
        JsonValue legacyM3eLight = JsonValue::object();
        legacyM3eLight.set("id", "w-legacy-m3e-1");
        legacyM3eLight.set("kind", "clock");
        legacyM3eLight.set("size", "small");
        legacyM3eLight.set("material", "m3eLight");
        const auto migratedLight = DesktopWidgetItem::fromJson(legacyM3eLight, true);
        CC_CHECK(migratedLight.material == "couiLight");
        CC_CHECK(migratedLight.toJson().find("material")->asString() == "couiLight");

        JsonValue legacyM3eDark = JsonValue::object();
        legacyM3eDark.set("id", "w-legacy-m3e-2");
        legacyM3eDark.set("kind", "weather");
        legacyM3eDark.set("size", "medium");
        legacyM3eDark.set("material", "m3eDark");
        const auto migratedDark = DesktopWidgetItem::fromJson(legacyM3eDark, false);
        CC_CHECK(migratedDark.material == "couiDark");
        CC_CHECK(migratedDark.toJson().find("material")->asString() == "couiDark");
    }

    // 5. DesktopWidgetItem JSON round-trip preserves unknown & nested config keys
    const std::string rawJson = R"({
        "id": "w-weather-1",
        "kind": "weather",
        "size": "medium",
        "material": "lumen",
        "opacity": 0.88,
        "x": 120,
        "y": 84,
        "hidden": false,
        "locked": true,
        "stackId": "stack-a",
        "stackOrder": 2,
        "revision": 7,
        "displayPosition": { "display": "DISPLAY2", "anchor": "topRight" },
        "config": { "city": "杭州", "customUnit": "C" },
        "futureFlag": 42
    })";
    auto parsed = parseJson(rawJson);
    CC_CHECK(parsed && parsed->isObject());
    auto item = DesktopWidgetItem::fromJson(*parsed, true);
    CC_CHECK(item.id == "w-weather-1");
    CC_CHECK(item.material == "solidDark");
    CC_CHECK(item.opacity == 1.0); // Legacy 0.88 without scale migrates to 1.0
    CC_CHECK(item.displayId == "DISPLAY2");
    CC_CHECK(item.locked);
    CC_CHECK(item.stackId == "stack-a");

    // Mutate opacity and serialize back
    item.opacity = 0.75;
    const JsonValue out = item.toJson();
    CC_CHECK(out.find("opacity")->asNumber() == 0.75);
    CC_CHECK(out.find("revision")->asNumber() == 7.0);
    CC_CHECK(out.find("futureFlag")->asNumber() == 42.0);
    const auto* cfg = out.find("config");
    CC_CHECK(cfg && cfg->find("city")->asString() == "杭州");
    const auto* dp = out.find("displayPosition");
    CC_CHECK(dp && dp->find("display")->asString() == "DISPLAY2");
    CC_CHECK(dp->find("anchor")->asString() == "topRight");

    // 6. Display label resolution & corner snapping
    const std::vector<DisplayInfo> displays = {
        {"DISPLAY1", R"(\\.\DISPLAY1)", "主屏 4K", true},
        {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏 2K", false},
    };
    CC_CHECK(resolveWidgetDisplayLabel(displays, "") == "主屏 4K");
    CC_CHECK(resolveWidgetDisplayLabel(displays, "display2") == "副屏 2K");
    CC_CHECK(resolveWidgetDisplayLabel(displays, "MISSING") == "主显示器（回退）");

    const auto [tlx, tly] = computeSnapPosition(0, "small", 1.0, 1920, 1080);
    const auto [brx, bry] = computeSnapPosition(3, "small", 1.0, 1920, 1080);
    CC_CHECK(tlx < brx && tly < bry);

    // 7. DotIsle 5.6.3 per-kind large-size capability & size resolution parity
    {
        const std::set<std::string> expectedLarge = {
            "clock", "calendar", "weather",    "music",   "system",     "systemPro",
            "todos", "note",     "worldClock", "aiQuota", "photoFrame", "appFolder",
        };
        const std::set<std::string> expectedSmallDefault = {
            "clock", "calendar", "photoFrame", "analogClock", "activityRings", "appFolder", "volumeSlider",
        };
        std::size_t largeCount = 0;
        std::size_t smallDefaultCount = 0;
        for (const auto& entry : all) {
            const bool shouldSupportLarge = expectedLarge.count(std::string(entry.kind)) > 0;
            CC_CHECK(entry.supportsLarge == shouldSupportLarge);
            CC_CHECK(widgetSupportsLargeSize(entry.kind) == shouldSupportLarge);
            CC_CHECK(widgetSizeOptionCount(entry.kind) == (shouldSupportLarge ? 3 : 2));
            if (shouldSupportLarge) {
                ++largeCount;
                CC_CHECK(resolveWidgetSizeForKind(entry.kind, "large") == "large");
                CC_CHECK(resolveWidgetSizeForKind(entry.kind, "4x4") == "large");
            } else {
                CC_CHECK(resolveWidgetSizeForKind(entry.kind, "large") == "medium");
                CC_CHECK(resolveWidgetSizeForKind(entry.kind, "4x4") == "medium");
            }
            const bool shouldBeSmall = expectedSmallDefault.count(std::string(entry.kind)) > 0;
            CC_CHECK((entry.defaultSize == "small") == shouldBeSmall);
            if (shouldBeSmall) ++smallDefaultCount;
        }
        CC_CHECK(largeCount == 12);
        CC_CHECK(smallDefaultCount == 7);

        // Plugin widgets also support large size (matches desktop_bridge.cpp & pages_widgets.go)
        CC_CHECK(widgetSupportsLargeSize("plugin"));
        CC_CHECK(widgetSizeOptionCount("plugin") == 3);
        CC_CHECK(resolveWidgetSizeForKind("plugin", "large") == "large");
        CC_CHECK(!widgetSupportsLargeSize("nonexistent_kind"));

        // DesktopWidgetItem resolves unsupported "large" -> "medium" while keeping large-capable kinds
        JsonValue focusLarge = JsonValue::object();
        focusLarge.set("id", "w-focus-1");
        focusLarge.set("kind", "focus");
        focusLarge.set("size", "large");
        const auto focusItem = DesktopWidgetItem::fromJson(focusLarge, true);
        CC_CHECK(focusItem.size == "medium");
        CC_CHECK(focusItem.toJson().find("size")->asString() == "medium");

        JsonValue clockLarge = JsonValue::object();
        clockLarge.set("id", "w-clock-1");
        clockLarge.set("kind", "clock");
        clockLarge.set("size", "4x4");
        const auto clockItem = DesktopWidgetItem::fromJson(clockLarge, true);
        CC_CHECK(clockItem.size == "large");
        CC_CHECK(clockItem.toJson().find("size")->asString() == "large");

        // Dimensions match island::surface_layout (pitch=88, gap=12)
        CC_CHECK((widgetSizeDimensions("1x1") == std::pair<int, int>{76, 76}));
        CC_CHECK((widgetSizeDimensions("2x1") == std::pair<int, int>{164, 76}));
        CC_CHECK((widgetSizeDimensions("1x2") == std::pair<int, int>{76, 164}));
        CC_CHECK((widgetSizeDimensions("4x1") == std::pair<int, int>{340, 76}));
        CC_CHECK((widgetSizeDimensions("small") == std::pair<int, int>{164, 164}));
        CC_CHECK((widgetSizeDimensions("medium") == std::pair<int, int>{340, 164}));
        CC_CHECK((widgetSizeDimensions("large") == std::pair<int, int>{340, 340}));
    }

    std::cout << "widget_catalog_test PASSED\n";
    return 0;
}
