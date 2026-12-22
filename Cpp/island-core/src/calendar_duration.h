#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace island::calendar {

inline constexpr int64_t kDurationSecondsPerMinute = 60;
inline constexpr int64_t kDurationSecondsPerHour = 3600;
inline constexpr int64_t kDurationSecondsPerDay = 86400;
inline constexpr int64_t kDurationSecondsPerWeek = 7 * kDurationSecondsPerDay;

// 安全持续时间上限（约 1000 年，31,622,400,000 秒）：
// 既覆盖合法日历事件跨度，又保证与 Unix 时间戳相加及取负均远离 int64_t 溢出边界。
inline constexpr int64_t kMaxIcsDurationSeconds = 1000LL * 366 * kDurationSecondsPerDay;
inline constexpr size_t kMaxIcsDurationInputLength = 4096;

namespace detail {

constexpr bool isAsciiSpace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

constexpr bool isAsciiDigit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

constexpr char toAsciiUpper(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - ('a' - 'A')) : ch;
}

constexpr std::string_view trimAsciiView(std::string_view input) noexcept {
    size_t start = 0;
    while (start < input.size() && isAsciiSpace(input[start])) {
        ++start;
    }
    size_t end = input.size();
    while (end > start && isAsciiSpace(input[end - 1])) {
        --end;
    }
    return input.substr(start, end - start);
}

} // namespace detail

/// 按 RFC 5545 dur-value 文法解析 ICS DURATION 值（纯 C++23、无 Win32 依赖、零堆分配）：
/// - 周（dur-week: 1*DIGIT "W"）与日/时间互斥，不得组合 P1W1D / P1WT1H；
/// - 时间部分（dur-time）严格按 RFC 5545 嵌套文法（dur-hour = 1*DIGIT "H" [dur-minute]，
///   dur-minute = 1*DIGIT "M" [dur-second]），有 H 无 M 时禁止直接跟 S（如拒绝 PT1H30S，接受 PT1H0M30S）；
/// - 支持任意前导零（在 DoS 长度上限内），并在乘法与累加前严格检查边界；
/// - 任何非法或越界输入均返回 false 且不修改 outSec。
inline bool parseIcsDuration(std::string_view raw, int64_t& outSec) noexcept {
    const std::string_view sv = detail::trimAsciiView(raw);
    if (sv.empty() || sv.size() > kMaxIcsDurationInputLength) {
        return false;
    }

    bool negative = false;
    size_t idx = 0;
    if (sv[idx] == '+') {
        ++idx;
    } else if (sv[idx] == '-') {
        negative = true;
        ++idx;
    }

    if (idx >= sv.size() || detail::toAsciiUpper(sv[idx]) != 'P') {
        return false;
    }
    ++idx;
    if (idx >= sv.size()) {
        return false;
    }

    int64_t total = 0;

    auto parseDigits = [&](int64_t& valOut) noexcept -> bool {
        const size_t numStart = idx;
        while (idx < sv.size() && sv[idx] == '0') {
            ++idx;
        }
        int64_t val = 0;
        while (idx < sv.size() && detail::isAsciiDigit(sv[idx])) {
            const int64_t digit = static_cast<int64_t>(sv[idx] - '0');
            if (val > (kMaxIcsDurationSeconds - digit) / 10) {
                return false;
            }
            val = val * 10 + digit;
            ++idx;
        }
        if (idx == numStart || idx >= sv.size()) {
            return false;
        }
        valOut = val;
        return true;
    };

    auto addTerm = [&](int64_t val, int64_t multiplier) noexcept -> bool {
        if (val > kMaxIcsDurationSeconds / multiplier) {
            return false;
        }
        const int64_t term = val * multiplier;
        if (term > kMaxIcsDurationSeconds - total) {
            return false;
        }
        total += term;
        return true;
    };

    // dur-week / dur-date 前缀
    if (detail::toAsciiUpper(sv[idx]) != 'T') {
        int64_t val = 0;
        if (!parseDigits(val)) {
            return false;
        }
        const char unit = detail::toAsciiUpper(sv[idx++]);
        if (unit == 'W') {
            // RFC 5545 dur-week = 1*DIGIT "W"，不可与 D 或 T 组合
            if (idx != sv.size()) {
                return false;
            }
            if (!addTerm(val, kDurationSecondsPerWeek)) {
                return false;
            }
            outSec = negative ? -total : total;
            return true;
        }
        if (unit == 'D') {
            if (!addTerm(val, kDurationSecondsPerDay)) {
                return false;
            }
            if (idx == sv.size()) {
                outSec = negative ? -total : total;
                return true;
            }
            // dur-date = dur-day [dur-time]：后续只能紧跟 'T'
            if (detail::toAsciiUpper(sv[idx]) != 'T') {
                return false;
            }
        } else {
            return false;
        }
    }

    // dur-time = "T" (严格按 H -> M -> S 顺序，至少一个时间单位)
    if (idx >= sv.size() || detail::toAsciiUpper(sv[idx]) != 'T') {
        return false;
    }
    ++idx;
    if (idx >= sv.size()) {
        return false;
    }

    int lastTimeRank = 0;
    bool sawTimeUnit = false;
    while (idx < sv.size()) {
        int64_t val = 0;
        if (!parseDigits(val)) {
            return false;
        }
        const char unit = detail::toAsciiUpper(sv[idx++]);
        int rank = 0;
        int64_t multiplier = 0;
        if (unit == 'H') {
            rank = 1;
            multiplier = kDurationSecondsPerHour;
        } else if (unit == 'M') {
            rank = 2;
            multiplier = kDurationSecondsPerMinute;
        } else if (unit == 'S') {
            rank = 3;
            multiplier = 1;
        } else {
            return false;
        }
        if (lastTimeRank != 0 && rank != lastTimeRank + 1) {
            // RFC 5545: dur-hour = 1*DIGIT "H" [dur-minute], dur-minute = 1*DIGIT "M" [dur-second]
            // 禁止乱序、重复以及有 H 无 M 时直接跳到 S（如 PT1H30S / P1DT2H3S）。
            return false;
        }
        lastTimeRank = rank;
        sawTimeUnit = true;
        if (!addTerm(val, multiplier)) {
            return false;
        }
    }

    if (!sawTimeUnit) {
        return false;
    }

    outSec = negative ? -total : total;
    return true;
}

} // namespace island::calendar
