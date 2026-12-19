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

    std::cout << "widget_catalog_test PASSED\n";
    return 0;
}
