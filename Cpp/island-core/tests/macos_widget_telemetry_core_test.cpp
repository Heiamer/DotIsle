#include "macos_widget_telemetry_core.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int gFailures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++gFailures;                                                                 \
        }                                                                                \
    } while (0)

bool approxEq(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

void testNormalizePercentHistory() {
    using namespace island::macos_telemetry;

    // 样本不足 2 个：必须返回空态（绝不伪造正弦曲线）
    {
        const std::vector<float> empty{};
        const auto res = normalizePercentHistory(empty);
        CHECK(!res.hasCurve);
        CHECK(res.points.empty());
    }
    {
        const std::vector<float> single{0.42f};
        const auto res = normalizePercentHistory(single);
        CHECK(!res.hasCurve);
        CHECK(res.points.empty());
    }

    // [0, 1] 量纲：直接保留，绝不二次 /100 压扁成底部直线
    {
        const std::vector<float> unit{0.25f, 0.50f, 0.80f};
        const auto res = normalizePercentHistory(unit);
        CHECK(res.hasCurve);
        CHECK(res.points.size() == 3u);
        CHECK(approxEq(res.points[0], 0.25f));
        CHECK(approxEq(res.points[1], 0.50f));
        CHECK(approxEq(res.points[2], 0.80f));
    }

    // [0, 100] 量纲：自动按 /100 归一化
    {
        const std::vector<float> pct{20.f, 55.f, 90.f};
        const auto res = normalizePercentHistory(pct);
        CHECK(res.hasCurve);
        CHECK(res.points.size() == 3u);
        CHECK(approxEq(res.points[0], 0.20f));
        CHECK(approxEq(res.points[1], 0.55f));
        CHECK(approxEq(res.points[2], 0.90f));
    }

    // 含非法 NaN/负值样本时过滤，若有效样本 < 2 回到空态
    {
        const std::vector<float> bad{-1.f, std::nanf(""), 0.5f};
        const auto res = normalizePercentHistory(bad);
        CHECK(!res.hasCurve);
        CHECK(res.points.empty());
    }
}

void testNormalizeTemperatureHistory() {
    using namespace island::macos_telemetry;

    const std::vector<float> single{45.f};
    CHECK(!normalizeTemperatureHistory(single).hasCurve);

    const std::vector<float> temps{25.f, 60.f, 95.f};
    const auto res = normalizeTemperatureHistory(temps, 25.f, 95.f);
    CHECK(res.hasCurve);
    CHECK(res.points.size() == 3u);
    CHECK(approxEq(res.points[0], 0.06f)); // 底部夹紧 0.06
    CHECK(approxEq(res.points[1], 0.50f)); // (60-25)/70 = 0.5
    CHECK(approxEq(res.points[2], 0.96f)); // 顶部夹紧 0.96
}

void testResolveSliderReading() {
    using namespace island::macos_telemetry;

    // 底层返回 < 0（未采集/不支持）必须诚实显示 unavailable + "—" + 0 填充
    const auto unavail = resolveSliderReading(-1, false);
    CHECK(!unavail.available);
    CHECK(unavail.percent == 0);
    CHECK(approxEq(unavail.fraction, 0.0f));
    CHECK(unavail.label == "—");

    // 正常读数
    const auto normal = resolveSliderReading(64, false);
    CHECK(normal.available);
    CHECK(normal.percent == 64);
    CHECK(approxEq(normal.fraction, 0.64f));
    CHECK(normal.label == "64%");

    // 静音时保留文本但填充归零
    const auto muted = resolveSliderReading(75, true);
    CHECK(muted.available);
    CHECK(muted.percent == 75);
    CHECK(approxEq(muted.fraction, 0.0f));
    CHECK(muted.label == "75%");
}

void testResolveFocusRingFraction() {
    using namespace island::macos_telemetry;

    // 非激活态：0.0f（空轨道），绝不画 25% 装饰假弧
    CHECK(approxEq(resolveFocusRingFraction(false, 0.0f), 0.0f));
    CHECK(approxEq(resolveFocusRingFraction(false, 0.5f), 0.0f));

    // 激活态：剩余比例 1 - progress
    CHECK(approxEq(resolveFocusRingFraction(true, 0.0f), 1.0f));
    CHECK(approxEq(resolveFocusRingFraction(true, 0.4f), 0.6f));
    CHECK(approxEq(resolveFocusRingFraction(true, 1.0f), 0.02f));
}

void testCalendarTimelineWindowAndLayout() {
    using namespace island::macos_telemetry;

    // 凌晨 00:30：窗口从 0 点开始，覆盖 00:00..07:00
    const auto midnight = computeCalendarTimelineWindow(0, 30, 7);
    CHECK(midnight.startHour == 0);
    CHECK(midnight.slotCount == 7);
    CHECK(approxEq(midnight.nowFraction, 0.5f / 7.0f));

    // 深夜 23:30：窗口夹紧到 17..24，不截断在 16:00
    const auto lateNight = computeCalendarTimelineWindow(23, 30, 7);
    CHECK(lateNight.startHour == 17);
    CHECK(lateNight.slotCount == 7);
    CHECK(approxEq(lateNight.nowFraction, 6.5f / 7.0f));

    // 解析真实时间文本
    const auto range1 = parseEventTimeText("14:30-15:45");
    CHECK(range1.has_value());
    CHECK(range1->startMin == 14 * 60 + 30);
    CHECK(range1->endMin == 15 * 60 + 45);

    const auto range2 = parseEventTimeText("2026-05-01 09:00");
    CHECK(range2.has_value());
    CHECK(range2->startMin == 9 * 60);
    CHECK(range2->endMin == 10 * 60);

    CHECK(!parseEventTimeText("全天待办").has_value());
    CHECK(!parseEventTimeText("25:99").has_value());

    // 布局重叠与无时间戳事件：重叠事件分两列防遮挡，无时间事件进入 untimedTitles（不编造假时间块）
    const std::vector<TimelineEventInput> events{
        {"产品评审", "10:00-11:00"},
        {"设计同步", "10:30-11:30"},
        {"整理周报", ""},
        {"晚间发布", "22:00-23:00"},
    };
    const auto layout = layoutCalendarTimeline(events, 10, 15, 7);
    CHECK(layout.window.startHour == 9);
    CHECK(layout.timedEvents.size() == 2u);
    CHECK(layout.timedEvents[0].columnCount == 2);
    CHECK(layout.timedEvents[1].columnCount == 2);
    CHECK(layout.timedEvents[0].column != layout.timedEvents[1].column);
    CHECK(layout.untimedTitles.size() == 1u);
    CHECK(layout.untimedTitles[0] == "整理周报");
}

} // namespace

int main() {
    testNormalizePercentHistory();
    testNormalizeTemperatureHistory();
    testResolveSliderReading();
    testResolveFocusRingFraction();
    testCalendarTimelineWindowAndLayout();
    if (gFailures != 0) {
        std::fprintf(stderr, "macos_widget_telemetry_core_test FAILED (%d)\n", gFailures);
        return 1;
    }
    std::printf("macos_widget_telemetry_core_test PASS\n");
    return 0;
}
