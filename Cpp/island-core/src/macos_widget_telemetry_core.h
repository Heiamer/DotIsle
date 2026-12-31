#pragma once

// 纯 C++23 macOS 桌面小组件真实遥测归一化与日历时间轴核心（零 Win32/Skia 依赖，严禁虚构曲线/读数）。

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace island::macos_telemetry {

/// 归一化后的历史曲线采样点集合：若真实样本不足 2 个，hasCurve 为 false，调用方必须呈现诚实空态。
struct NormalizedSeries {
    bool hasCurve = false;
    std::vector<float> points; // 每个点已严格夹紧到 [0.0f, 1.0f]
};

/// 将利用率历史样本归一化为 [0, 1] 曲线（自动兼容 [0, 1] 与 [0, 100] 两种量纲，绝不二次 /100 压扁，也不编造正弦波）。
[[nodiscard]] inline NormalizedSeries normalizePercentHistory(
    std::span<const float> rawSamples,
    float minClamp = 0.04f,
    float maxClamp = 0.96f) {
    NormalizedSeries out{};
    if (rawSamples.size() < 2u) return out;

    bool usesHundredScale = false;
    for (float v : rawSamples) {
        if (std::isfinite(v) && v > 1.05f) {
            usesHundredScale = true;
            break;
        }
    }

    out.points.reserve(rawSamples.size());
    for (float v : rawSamples) {
        if (!std::isfinite(v) || v < 0.0f) continue;
        const float norm = usesHundredScale ? (v / 100.0f) : v;
        out.points.push_back(std::clamp(norm, minClamp, maxClamp));
    }
    if (out.points.size() < 2u) {
        out.points.clear();
        return out;
    }
    out.hasCurve = true;
    return out;
}

/// 将温度历史样本（摄氏度）按真实温区 [minTempC, maxTempC] 映射到 [0, 1] 曲线；样本不足 2 个时返回空态。
[[nodiscard]] inline NormalizedSeries normalizeTemperatureHistory(
    std::span<const float> tempCelsiusSamples,
    float minTempC = 25.0f,
    float maxTempC = 95.0f) {
    NormalizedSeries out{};
    if (tempCelsiusSamples.size() < 2u || maxTempC <= minTempC) return out;
    const float span = maxTempC - minTempC;
    out.points.reserve(tempCelsiusSamples.size());
    for (float t : tempCelsiusSamples) {
        if (!std::isfinite(t) || t < 0.0f) continue;
        const float norm = (t - minTempC) / span;
        out.points.push_back(std::clamp(norm, 0.06f, 0.96f));
    }
    if (out.points.size() < 2u) {
        out.points.clear();
        return out;
    }
    out.hasCurve = true;
    return out;
}

/// 音量/亮度读数诚实状态：当底层返回 < 0（未采集/不支持）时，标记 available=false、填充 0、文本 "—"，绝不伪造 68%/80%。
struct SliderReadingState {
    bool available = false;
    int percent = 0;
    float fraction = 0.0f;
    std::string label;
};

[[nodiscard]] inline SliderReadingState resolveSliderReading(int rawPct, bool muted = false) {
    SliderReadingState st{};
    if (rawPct < 0) {
        st.available = false;
        st.percent = 0;
        st.fraction = 0.0f;
        st.label = "—";
        return st;
    }
    st.available = true;
    st.percent = std::clamp(rawPct, 0, 100);
    st.fraction = muted ? 0.0f : (static_cast<float>(st.percent) / 100.0f);
    st.label = std::to_string(st.percent) + "%";
    return st;
}

/// 专注计时圆环真实进度：非激活态返回 0.0f（空轨道），绝不画 25% 装饰假弧。
[[nodiscard]] constexpr float resolveFocusRingFraction(bool focusActive, float focusProgress) noexcept {
    if (!focusActive) return 0.0f;
    const float left = 1.0f - std::clamp(focusProgress, 0.0f, 1.0f);
    return std::clamp(left, 0.02f, 1.0f);
}

/// 日历时间轴窗口（全天 00:00–23:59 覆盖，不硬编码 8..16 截断）。
struct CalendarTimelineWindow {
    int startHour = 0;
    int slotCount = 7;
    float nowFraction = 0.0f; // 相对窗口 [0, slotCount] 的归一化比例 [0, 1]
};

[[nodiscard]] constexpr CalendarTimelineWindow computeCalendarTimelineWindow(
    int nowHour,
    int nowMinute,
    int slotCount = 7) noexcept {
    CalendarTimelineWindow win{};
    win.slotCount = std::max(2, slotCount);
    const int h = std::clamp(nowHour, 0, 23);
    const int m = std::clamp(nowMinute, 0, 59);
    // 让当前小时落在窗口顶部偏下 1 格处，并严格夹紧在 [0, 24 - slotCount]
    const int maxStart = std::max(0, 24 - win.slotCount);
    win.startHour = std::clamp(h - 1, 0, maxStart);
    const float elapsedHours = static_cast<float>(h - win.startHour) + static_cast<float>(m) / 60.0f;
    win.nowFraction = std::clamp(elapsedHours / static_cast<float>(win.slotCount), 0.0f, 1.0f);
    return win;
}

/// 解析待办/日程中的真实时间文本（支持 "HH:MM"、"HH:MM-HH:MM"、"YYYY-MM-DD HH:MM" 等）。
struct ParsedEventTimeRange {
    int startMin = 0; // 0..1439
    int endMin = 60;  // startMin+15 .. 1440
};

[[nodiscard]] inline std::optional<ParsedEventTimeRange> parseEventTimeText(std::string_view text) noexcept {
    auto parseHHMM = [](std::string_view sv, std::size_t pos, int& outMin, std::size_t& outEnd) noexcept -> bool {
        if (pos + 4u > sv.size()) return false;
        std::size_t p = pos;
        if (!std::isdigit(static_cast<unsigned char>(sv[p]))) return false;
        int hh = sv[p++] - '0';
        if (p < sv.size() && std::isdigit(static_cast<unsigned char>(sv[p]))) {
            hh = hh * 10 + (sv[p++] - '0');
        }
        if (p >= sv.size() || sv[p] != ':') return false;
        ++p;
        if (p + 2u > sv.size() ||
            !std::isdigit(static_cast<unsigned char>(sv[p])) ||
            !std::isdigit(static_cast<unsigned char>(sv[p + 1u]))) {
            return false;
        }
        const int mm = (sv[p] - '0') * 10 + (sv[p + 1u] - '0');
        p += 2u;
        if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
        outMin = hh * 60 + mm;
        outEnd = p;
        return true;
    };

    int startMin = -1;
    std::size_t afterStart = 0;
    for (std::size_t i = 0; i + 4u <= text.size(); ++i) {
        if (i > 0 && std::isdigit(static_cast<unsigned char>(text[i - 1]))) continue;
        if (parseHHMM(text, i, startMin, afterStart)) {
            break;
        }
    }
    if (startMin < 0) return std::nullopt;

    int endMin = std::min(1440, startMin + 60);
    for (std::size_t i = afterStart; i + 4u <= text.size(); ++i) {
        if (i > afterStart && std::isdigit(static_cast<unsigned char>(text[i - 1]))) continue;
        int parsedEnd = -1;
        std::size_t dummyEnd = 0;
        if (parseHHMM(text, i, parsedEnd, dummyEnd) && parsedEnd > startMin) {
            endMin = std::min(1440, std::max(startMin + 15, parsedEnd));
            break;
        }
    }
    return ParsedEventTimeRange{startMin, endMin};
}

struct TimelineEventInput {
    std::string title;
    std::string timeText;
};

struct PlacedTimelineEvent {
    std::string title;
    std::string timeText;
    float topFrac = 0.0f;    // 相对窗口 [0, 1]
    float heightFrac = 0.1f; // 相对窗口 [0, 1]
    int column = 0;
    int columnCount = 1;
};

struct CalendarTimelineLayout {
    CalendarTimelineWindow window{};
    std::vector<PlacedTimelineEvent> timedEvents;
    std::vector<std::string> untimedTitles;
};

/// 将真实日程列表布局到日历时间轴：仅按真实解析时间落位，无时间戳项归入 untimedTitles，永不编造假时间块。
[[nodiscard]] inline CalendarTimelineLayout layoutCalendarTimeline(
    std::span<const TimelineEventInput> events,
    int nowHour,
    int nowMinute,
    int slotCount = 7) {
    CalendarTimelineLayout out{};
    out.window = computeCalendarTimelineWindow(nowHour, nowMinute, slotCount);
    const float winStartMin = static_cast<float>(out.window.startHour * 60);
    const float winSpanMin = static_cast<float>(out.window.slotCount * 60);
    const float winEndMin = winStartMin + winSpanMin;

    struct RawTimed {
        std::string title;
        std::string timeText;
        int startMin = 0;
        int endMin = 0;
    };
    std::vector<RawTimed> timed;
    for (const auto& ev : events) {
        if (ev.title.empty()) continue;
        if (auto parsed = parseEventTimeText(ev.timeText)) {
            if (static_cast<float>(parsed->endMin) <= winStartMin ||
                static_cast<float>(parsed->startMin) >= winEndMin) {
                continue;
            }
            timed.push_back(RawTimed{ev.title, ev.timeText, parsed->startMin, parsed->endMin});
        } else {
            out.untimedTitles.push_back(ev.title);
        }
    }

    std::sort(timed.begin(), timed.end(), [](const RawTimed& a, const RawTimed& b) {
        if (a.startMin != b.startMin) return a.startMin < b.startMin;
        return a.endMin < b.endMin;
    });

    // 简单两列重叠防遮挡分配
    for (std::size_t i = 0; i < timed.size(); ++i) {
        const auto& t = timed[i];
        const float clampedStart = std::max(static_cast<float>(t.startMin), winStartMin);
        const float clampedEnd = std::min(static_cast<float>(t.endMin), winEndMin);
        PlacedTimelineEvent pe{};
        pe.title = t.title;
        pe.timeText = t.timeText;
        pe.topFrac = std::clamp((clampedStart - winStartMin) / winSpanMin, 0.0f, 1.0f);
        pe.heightFrac = std::clamp((clampedEnd - clampedStart) / winSpanMin, 0.12f, 1.0f - pe.topFrac);
        pe.column = 0;
        pe.columnCount = 1;
        for (std::size_t j = 0; j < i; ++j) {
            if (timed[j].endMin > t.startMin && timed[j].startMin < t.endMin) {
                out.timedEvents[j].columnCount = 2;
                pe.column = (out.timedEvents[j].column == 0) ? 1 : 0;
                pe.columnCount = 2;
                break;
            }
        }
        out.timedEvents.push_back(std::move(pe));
    }
    return out;
}

} // namespace island::macos_telemetry
