#pragma once
// 跨平台纯 C++23 每日 24 小时活跃/专注分时桶累计与跨小时/跨午夜切分核心逻辑。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace island::tracking_hourly {

inline constexpr std::size_t kHoursPerDay = 24;
inline constexpr double kMsPerHour = 3600000.0;
inline constexpr double kMsPerDay = kMsPerHour * static_cast<double>(kHoursPerDay);

using HourlyBuckets = std::array<double, kHoursPerDay>;

// 将在本地时间 [endSinceMidnightMs - durationMs, endSinceMidnightMs) 区间内累计的毫秒数
// 按小时边界切分并累加到 24 个本地小时桶中。若区间跨越前一日午夜（start < 0），
// 落在前一日的毫秒数会被写入 prevDayOut（当 prevDayOut != nullptr 时），当日部分写入 todayOut。
inline void addIntervalToHourlyBuckets(double endSinceMidnightMs,
                                       double durationMs,
                                       HourlyBuckets& todayOut,
                                       HourlyBuckets* prevDayOut = nullptr) noexcept {
    if (!std::isfinite(endSinceMidnightMs) || !std::isfinite(durationMs) || durationMs <= 0.0) {
        return;
    }
    const double clampedEnd = std::clamp(endSinceMidnightMs, 0.0, kMsPerDay);
    const double startMs = clampedEnd - durationMs;

    auto distributeWithinDay = [](double segStart, double segEnd, HourlyBuckets& dst) noexcept {
        segStart = std::clamp(segStart, 0.0, kMsPerDay);
        segEnd = std::clamp(segEnd, 0.0, kMsPerDay);
        if (segEnd <= segStart) {
            return;
        }
        double cursor = segStart;
        while (cursor < segEnd) {
            std::size_t hour = static_cast<std::size_t>(cursor / kMsPerHour);
            if (hour >= kHoursPerDay) {
                hour = kHoursPerDay - 1;
            }
            const double hourEnd = static_cast<double>(hour + 1) * kMsPerHour;
            const double next = std::min(segEnd, hourEnd);
            const double slice = next - cursor;
            if (slice > 0.0) {
                dst[hour] += slice;
            }
            if (next <= cursor) {
                break;
            }
            cursor = next;
        }
    };

    if (startMs < 0.0) {
        if (prevDayOut != nullptr) {
            const double prevDuration = std::min(-startMs, kMsPerDay);
            distributeWithinDay(kMsPerDay - prevDuration, kMsPerDay, *prevDayOut);
        }
        distributeWithinDay(0.0, clampedEnd, todayOut);
    } else {
        distributeWithinDay(startMs, clampedEnd, todayOut);
    }
}

// 校验从持久化 JSON 读取的分时桶数值是否合法（非 NaN/Inf 且非负且不超过单小时上限的合理范围）。
inline bool isValidHourlyBucketValue(double v) noexcept {
    return std::isfinite(v) && v >= 0.0 && v <= kMsPerDay;
}

} // namespace island::tracking_hourly
