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
inline constexpr size_t kMaxIcsDurationComponents = 5;
inline constexpr size_t kMaxIcsDurationInputLength = 128;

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

/// 解析 RFC 5545 ICS DURATION 值（纯 C++23、无 Win32 依赖、零堆分配）。
/// 严格执行长度上限、单位去重、乘法与累加前溢出检查；任何非法或越界输入返回 false 且不修改 outSec。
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

    bool inTime = false;
    bool sawAny = false;
    bool sawTimeUnit = false;
    uint32_t seenUnits = 0;
    size_t componentCount = 0;
    int64_t total = 0;

    while (idx < sv.size()) {
        const char ch = detail::toAsciiUpper(sv[idx]);
        if (ch == 'T') {
            if (inTime) {
                return false;
            }
            inTime = true;
            ++idx;
            if (idx >= sv.size()) {
                return false;
            }
            continue;
        }

        if (componentCount >= kMaxIcsDurationComponents) {
            return false;
        }

        const size_t numStart = idx;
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

        const char unit = detail::toAsciiUpper(sv[idx++]);
        uint32_t unitBit = 0;
        int64_t multiplier = 0;

        if (!inTime) {
            if (unit == 'W') {
                unitBit = 1u << 0;
                multiplier = kDurationSecondsPerWeek;
            } else if (unit == 'D') {
                unitBit = 1u << 1;
                multiplier = kDurationSecondsPerDay;
            } else {
                return false;
            }
        } else {
            if (unit == 'H') {
                unitBit = 1u << 2;
                multiplier = kDurationSecondsPerHour;
            } else if (unit == 'M') {
                unitBit = 1u << 3;
                multiplier = kDurationSecondsPerMinute;
            } else if (unit == 'S') {
                unitBit = 1u << 4;
                multiplier = 1;
            } else {
                return false;
            }
            sawTimeUnit = true;
        }

        if ((seenUnits & unitBit) != 0) {
            return false;
        }
        seenUnits |= unitBit;
        ++componentCount;
        sawAny = true;

        if (val > kMaxIcsDurationSeconds / multiplier) {
            return false;
        }
        const int64_t term = val * multiplier;
        if (term > kMaxIcsDurationSeconds - total) {
            return false;
        }
        total += term;
    }

    if (!sawAny || (inTime && !sawTimeUnit)) {
        return false;
    }

    outSec = negative ? -total : total;
    return true;
}

} // namespace island::calendar
