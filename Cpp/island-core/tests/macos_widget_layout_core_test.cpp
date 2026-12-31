#include "macos_widget_layout_core.h"

#include <cstdio>
#include <cstring>

namespace {

int gFailures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++gFailures;                                                                 \
        }                                                                                \
    } while (0)

void testClassifyMacosWidgetTier() {
    using namespace island::macos_layout;

    // 1x1 极简方格
    CHECK(classifyMacosWidgetTier(76.f, 76.f) == MacosWidgetTier::CompactSquare);
    CHECK(classifyMacosWidgetTier(96.f, 80.f) == MacosWidgetTier::CompactSquare);

    // 2x1 / 4x1 矮条形
    CHECK(classifyMacosWidgetTier(164.f, 76.f) == MacosWidgetTier::CompactBar);
    CHECK(classifyMacosWidgetTier(340.f, 76.f) == MacosWidgetTier::CompactBar);

    // 2x2 / 4x2 / 4x4 标准尺寸
    CHECK(classifyMacosWidgetTier(164.f, 164.f) == MacosWidgetTier::Standard);
    CHECK(classifyMacosWidgetTier(340.f, 164.f) == MacosWidgetTier::Standard);
    CHECK(classifyMacosWidgetTier(340.f, 340.f) == MacosWidgetTier::Standard);
}

void testWeatherForecastMediumBudget() {
    using namespace island::macos_layout;

    // 4x2 标准宽度 340 DIP：横向严格不溢出
    const auto b340 = computeWeatherForecastMediumBudget(340.f);
    CHECK(b340.fitsWithinCard);
    CHECK(b340.barWidth >= 24.f);
    CHECK(b340.leftWidth > 100.f);
    CHECK(b340.rightWidth > 150.f);

    // 更宽 4x2（360 DIP）：同样不溢出且温条更宽裕
    const auto b360 = computeWeatherForecastMediumBudget(360.f);
    CHECK(b360.fitsWithinCard);
    CHECK(b360.barWidth >= b340.barWidth);
}

void testCompactVolumeLayout() {
    using namespace island::macos_layout;

    // 1x1 竖向单柱带 slider:volume:v 命中标签
    const auto v1x1 = computeCompactVolumeLayout(76.f, 76.f);
    CHECK(v1x1.isVertical);
    CHECK(std::strcmp(v1x1.hitTag, "slider:volume:v") == 0);
    CHECK(v1x1.fitsWithinCard);
    CHECK(v1x1.trackWidth >= 24.f);
    CHECK(v1x1.trackHeight >= 24.f);

    // 2x1 横向条带 slider:volume:h 命中标签
    const auto v2x1 = computeCompactVolumeLayout(164.f, 76.f);
    CHECK(!v2x1.isVertical);
    CHECK(std::strcmp(v2x1.hitTag, "slider:volume:h") == 0);
    CHECK(v2x1.fitsWithinCard);
    CHECK(v2x1.showPercentText);

    // 4x1 横向条带 slider:volume:h 且轨道更宽
    const auto v4x1 = computeCompactVolumeLayout(340.f, 76.f);
    CHECK(!v4x1.isVertical);
    CHECK(std::strcmp(v4x1.hitTag, "slider:volume:h") == 0);
    CHECK(v4x1.fitsWithinCard);
    CHECK(v4x1.trackWidth > v2x1.trackWidth);
}

void testCompactHeightBudget() {
    using namespace island::macos_layout;

    const auto sq = computeCompactHeightBudget(76.f, 76.f);
    CHECK(sq.padY * 2.f + sq.maxContentHeight <= 76.5f);
    CHECK(!sq.showSecondaryLine);

    const auto bar2x1 = computeCompactHeightBudget(164.f, 76.f);
    CHECK(bar2x1.padY * 2.f + bar2x1.maxContentHeight <= 76.5f);
    CHECK(bar2x1.showSecondaryLine);

    const auto bar4x1 = computeCompactHeightBudget(340.f, 76.f);
    CHECK(bar4x1.padY * 2.f + bar4x1.maxContentHeight <= 76.5f);
    CHECK(bar4x1.showSecondaryLine);
}

} // namespace

int main() {
    testClassifyMacosWidgetTier();
    testWeatherForecastMediumBudget();
    testCompactVolumeLayout();
    testCompactHeightBudget();
    if (gFailures != 0) {
        std::fprintf(stderr, "macos_widget_layout_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("macos_widget_layout_core_test PASS\n");
    return 0;
}
