#pragma once

// 纯 C++23 自然语言快速提醒解析核心（零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端单测）。
// 支持：
// 1. 相对时间（中英文）：N分钟后 / N分后 / N小时后 / N个小时后 / 半小时后 / N天后 / in Nm / in Nh / Nm later 等（上限 7 天 = 10080 分钟）
// 2. 日期前缀 + 时刻（自动跳过前导 ASCII/全角空格）：今天 / 明天 / 后天 / 今晚 / 今早 / 明早 / 明晚 / today / tomorrow / tonight / YYYY-MM-DD / YYYY/MM/DD
// 3. 裸时刻自动跨天：14:30 开会 / 9：00 站会 / 9am standup / 8点半 跑步（<= 当前时刻自动顺延至次日）
// 4. 全角冒号（：）、全角数字（０-９）、全角空格（\u3000）及中文口语时刻（8点 / 8点半 / 8点15分 / 8点一刻 / 8点三刻）
// 5. 灵活语序：时间在前（明天 9:00 开会）或时间在后（开会 明天 9:00 / 喝水 15分钟后 / standup in 20m）

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace island::quick_reminder {

using CivilMinute = std::chrono::duration<int64_t, std::ratio<60>>;
using CivilTimePoint = std::chrono::sys_time<CivilMinute>;

struct ParseResult {
    bool ok = false;
    std::wstring date;          // YYYY-MM-DD
    std::wstring time;          // HH:MM
    std::wstring title;         // 清洗后的提醒标题（<= 120 Unicode 码点/字符）
    std::wstring error;         // 中文错误说明
    const wchar_t* errorLiteral = nullptr; // 静态生命周期错误字面量，供 throw/require 直接使用
    bool rolledOverNextDay = false;        // 裸时刻因已过当前时刻而自动顺延至次日
};

namespace detail {

inline constexpr bool isSpaceChar(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\u3000';
}

inline constexpr bool isControlChar(wchar_t ch) noexcept {
    const auto code = static_cast<uint32_t>(ch);
    return (code < 0x20u && ch != L'\t' && ch != L'\r' && ch != L'\n') || code == 0x7Fu;
}

inline constexpr wchar_t normalizeDigitChar(wchar_t ch) noexcept {
    if (ch >= L'０' && ch <= L'９') {
        return static_cast<wchar_t>(L'0' + (ch - L'０'));
    }
    return ch;
}

inline constexpr bool isNormalizedDigit(wchar_t ch) noexcept {
    const wchar_t n = normalizeDigitChar(ch);
    return n >= L'0' && n <= L'9';
}

inline constexpr bool isColonChar(wchar_t ch) noexcept {
    return ch == L':' || ch == L'：';
}

inline constexpr wchar_t toAsciiLower(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

inline constexpr bool isAsciiAlpha(wchar_t ch) noexcept {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z');
}

inline std::wstring_view trimView(std::wstring_view sv) noexcept {
    while (!sv.empty() && isSpaceChar(sv.front())) sv.remove_prefix(1);
    while (!sv.empty() && isSpaceChar(sv.back())) sv.remove_suffix(1);
    return sv;
}

inline std::wstring_view skipLeadingSpaces(std::wstring_view sv) noexcept {
    while (!sv.empty() && isSpaceChar(sv.front())) sv.remove_prefix(1);
    return sv;
}

inline bool startsWithAsciiIgnoreCase(std::wstring_view sv, std::wstring_view prefix) noexcept {
    if (sv.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (toAsciiLower(sv[i]) != toAsciiLower(prefix[i])) return false;
    }
    return true;
}

inline bool hasWordBoundaryAfter(std::wstring_view sv, size_t len) noexcept {
    if (sv.size() <= len) return true;
    const wchar_t next = sv[len];
    return !isAsciiAlpha(next);
}

inline bool parseUnsignedDigits(std::wstring_view digits, uint64_t& out) noexcept {
    if (digits.empty() || digits.size() > 10) return false;
    uint64_t value = 0;
    for (wchar_t ch : digits) {
        const wchar_t n = normalizeDigitChar(ch);
        if (n < L'0' || n > L'9') return false;
        value = value * 10u + static_cast<uint64_t>(n - L'0');
    }
    out = value;
    return true;
}

inline size_t countDisplayChars(std::wstring_view sv) noexcept {
    size_t count = 0;
    for (wchar_t ch : sv) {
        const auto code = static_cast<uint32_t>(ch);
        if (code < 0xDC00u || code > 0xDFFFu) ++count;
    }
    return count;
}

inline ParseResult fail(const wchar_t* msg) {
    ParseResult r;
    r.ok = false;
    r.errorLiteral = msg;
    r.error = msg ? std::wstring(msg) : std::wstring(L"提醒解析失败");
    return r;
}

enum class PeriodHint {
    None,
    Morning,   // 0..11, 12 -> 0
    Noon,      // 11..12 stays, 1..5 -> +12
    Afternoon, // 1..11 -> +12
    Evening,   // 1..11 -> +12
};

struct TimeSpec {
    int hour = -1;
    int minute = -1;
    bool hasExplicitAmPm = false;
    size_t consumed = 0;
};

// 解析时刻：支持 H:mm / HH:mm / 全角冒号 / 9am / 9:30pm / 8点 / 8点半 / 8点15分 / 8点一刻 / 8点三刻
inline std::optional<TimeSpec> parseTimePrefix(std::wstring_view sv, PeriodHint period, const wchar_t*& errOut) {
    errOut = nullptr;
    if (sv.empty() || !isNormalizedDigit(sv[0])) return std::nullopt;

    size_t digitEnd = 0;
    while (digitEnd < sv.size() && isNormalizedDigit(sv[digitEnd])) ++digitEnd;
    if (digitEnd == 0 || digitEnd > 2) return std::nullopt;

    uint64_t hourVal = 0;
    if (!parseUnsignedDigits(sv.substr(0, digitEnd), hourVal)) return std::nullopt;

    size_t pos = digitEnd;
    int minuteVal = 0;
    bool matchedTime = false;
    bool explicitAmPm = false;
    bool isPm = false;
    bool isAm = false;

    if (pos < sv.size() && isColonChar(sv[pos])) {
        // H:mm / HH:mm
        ++pos;
        size_t minEnd = pos;
        while (minEnd < sv.size() && isNormalizedDigit(sv[minEnd])) ++minEnd;
        if (minEnd - pos != 2) {
            errOut = L"时间请使用 24 小时制";
            return std::nullopt;
        }
        uint64_t mVal = 0;
        if (!parseUnsignedDigits(sv.substr(pos, 2), mVal)) {
            errOut = L"日期时间无效";
            return std::nullopt;
        }
        minuteVal = static_cast<int>(mVal);
        pos = minEnd;
        matchedTime = true;

        // 可选后置 am/pm（允许中间有空格）
        size_t ampmPos = pos;
        while (ampmPos < sv.size() && isSpaceChar(sv[ampmPos])) ++ampmPos;
        if (startsWithAsciiIgnoreCase(sv.substr(ampmPos), L"am") && hasWordBoundaryAfter(sv.substr(ampmPos), 2)) {
            explicitAmPm = true;
            isAm = true;
            pos = ampmPos + 2;
        } else if (startsWithAsciiIgnoreCase(sv.substr(ampmPos), L"pm") && hasWordBoundaryAfter(sv.substr(ampmPos), 2)) {
            explicitAmPm = true;
            isPm = true;
            pos = ampmPos + 2;
        }
    } else if (pos < sv.size() && (sv[pos] == L'点' || sv[pos] == L'時' || sv[pos] == L'时')) {
        // 中文口语时刻：8点 / 8点半 / 8点15 / 8点15分 / 8点一刻 / 8点三刻
        ++pos;
        matchedTime = true;
        if (pos < sv.size() && sv[pos] == L'半') {
            minuteVal = 30;
            ++pos;
        } else if (sv.substr(pos).starts_with(L"一刻")) {
            minuteVal = 15;
            pos += 2;
        } else if (sv.substr(pos).starts_with(L"三刻")) {
            minuteVal = 45;
            pos += 2;
        } else if (pos < sv.size() && sv[pos] == L'整') {
            minuteVal = 0;
            ++pos;
        } else if (pos < sv.size() && isNormalizedDigit(sv[pos])) {
            size_t minEnd = pos;
            while (minEnd < sv.size() && isNormalizedDigit(sv[minEnd])) ++minEnd;
            if (minEnd - pos == 1 || minEnd - pos == 2) {
                uint64_t mVal = 0;
                if (!parseUnsignedDigits(sv.substr(pos, minEnd - pos), mVal)) {
                    errOut = L"日期时间无效";
                    return std::nullopt;
                }
                minuteVal = static_cast<int>(mVal);
                pos = minEnd;
                if (pos < sv.size() && sv[pos] == L'分') ++pos;
            }
        }
    } else {
        // 裸小时 + am/pm：9am / 9 pm
        size_t ampmPos = pos;
        while (ampmPos < sv.size() && isSpaceChar(sv[ampmPos])) ++ampmPos;
        if (startsWithAsciiIgnoreCase(sv.substr(ampmPos), L"am") && hasWordBoundaryAfter(sv.substr(ampmPos), 2)) {
            explicitAmPm = true;
            isAm = true;
            pos = ampmPos + 2;
            matchedTime = true;
        } else if (startsWithAsciiIgnoreCase(sv.substr(ampmPos), L"pm") && hasWordBoundaryAfter(sv.substr(ampmPos), 2)) {
            explicitAmPm = true;
            isPm = true;
            pos = ampmPos + 2;
            matchedTime = true;
        }
    }

    if (!matchedTime) return std::nullopt;

    if (minuteVal < 0 || minuteVal >= 60) {
        errOut = L"日期时间无效";
        return std::nullopt;
    }

    int hour = static_cast<int>(hourVal);
    if (explicitAmPm) {
        if (hour < 1 || hour > 12) {
            errOut = L"日期时间无效";
            return std::nullopt;
        }
        if (isAm) {
            hour = (hour == 12) ? 0 : hour;
        } else if (isPm) {
            hour = (hour == 12) ? 12 : (hour + 12);
        }
    } else {
        if (hour < 0 || hour >= 24) {
            errOut = L"日期时间无效";
            return std::nullopt;
        }
        if (period == PeriodHint::Evening || period == PeriodHint::Afternoon) {
            if (hour >= 1 && hour <= 11) {
                hour += 12;
            }
        } else if (period == PeriodHint::Noon) {
            if (hour >= 1 && hour <= 5) {
                hour += 12;
            }
        } else if (period == PeriodHint::Morning) {
            if (hour == 12) {
                hour = 0;
            }
        }
    }

    TimeSpec spec;
    spec.hour = hour;
    spec.minute = minuteVal;
    spec.hasExplicitAmPm = explicitAmPm;
    spec.consumed = pos;
    return spec;
}

struct RelativeMatch {
    int64_t minutesDelta = 0;
    size_t consumed = 0;
};

// 解析前置相对时间表达式（如 15分钟后 / 15 分钟后 / 2小时后 / 半小时后 / 1天后 / in 20m / 20m later）
inline std::optional<RelativeMatch> parseRelativePrefix(std::wstring_view sv, const wchar_t*& errOut) {
    errOut = nullptr;
    if (sv.empty()) return std::nullopt;

    if (sv.starts_with(L"半小时后") || sv.starts_with(L"半个小时后")) {
        const size_t len = sv.starts_with(L"半小时后") ? 4u : 5u;
        return RelativeMatch{30, len};
    }

    // 英文 "in <N> <unit>"
    if (startsWithAsciiIgnoreCase(sv, L"in") && sv.size() > 2 && isSpaceChar(sv[2])) {
        size_t pos = 2;
        while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
        size_t dStart = pos;
        while (pos < sv.size() && isNormalizedDigit(sv[pos])) ++pos;
        if (pos > dStart) {
            if (pos - dStart > 5) {
                errOut = L"相对提醒最多 7 天";
                return std::nullopt;
            }
            uint64_t amount = 0;
            if (!parseUnsignedDigits(sv.substr(dStart, pos - dStart), amount)) {
                errOut = L"相对提醒最多 7 天";
                return std::nullopt;
            }
            while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
            const std::wstring_view rest = sv.substr(pos);
            struct UnitDef { std::wstring_view label; int64_t mult; };
            static constexpr UnitDef kUnits[] = {
                {L"minutes", 1}, {L"minute", 1}, {L"mins", 1}, {L"min", 1}, {L"m", 1},
                {L"hours", 60}, {L"hour", 60}, {L"hrs", 60}, {L"hr", 60}, {L"h", 60},
                {L"days", 1440}, {L"day", 1440}, {L"d", 1440},
            };
            for (const auto& u : kUnits) {
                if (startsWithAsciiIgnoreCase(rest, u.label) && hasWordBoundaryAfter(rest, u.label.size())) {
                    const int64_t total = static_cast<int64_t>(amount) * u.mult;
                    if (total < 1 || total > 10080) {
                        errOut = L"相对提醒最多 7 天";
                        return std::nullopt;
                    }
                    return RelativeMatch{total, pos + u.label.size()};
                }
            }
        }
    }

    // 数字开头：中文相对时间（允许数字与单位间有空格）或英文 "<N>m later"
    if (isNormalizedDigit(sv[0])) {
        size_t dEnd = 0;
        while (dEnd < sv.size() && isNormalizedDigit(sv[dEnd])) ++dEnd;
        size_t pos = dEnd;
        while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
        const std::wstring_view rest = sv.substr(pos);

        struct CnUnit { std::wstring_view label; int64_t mult; };
        static constexpr CnUnit kCnUnits[] = {
            {L"分钟后", 1},
            {L"分后", 1},
            {L"个小时后", 60},
            {L"小时后", 60},
            {L"天后", 1440},
        };
        for (const auto& u : kCnUnits) {
            if (rest.starts_with(u.label)) {
                if (dEnd > 5) {
                    errOut = L"相对提醒最多 7 天";
                    return std::nullopt;
                }
                uint64_t amount = 0;
                if (!parseUnsignedDigits(sv.substr(0, dEnd), amount)) {
                    errOut = L"相对提醒最多 7 天";
                    return std::nullopt;
                }
                const int64_t total = static_cast<int64_t>(amount) * u.mult;
                if (total < 1 || total > 10080) {
                    errOut = L"相对提醒最多 7 天";
                    return std::nullopt;
                }
                return RelativeMatch{total, pos + u.label.size()};
            }
        }

        // 英文 "<N>m later" / "<N>h later" / "<N> mins later"
        struct EnUnit { std::wstring_view label; int64_t mult; };
        static constexpr EnUnit kEnUnits[] = {
            {L"minutes", 1}, {L"minute", 1}, {L"mins", 1}, {L"min", 1}, {L"m", 1},
            {L"hours", 60}, {L"hour", 60}, {L"hrs", 60}, {L"hr", 60}, {L"h", 60},
        };
        for (const auto& u : kEnUnits) {
            if (startsWithAsciiIgnoreCase(rest, u.label) && hasWordBoundaryAfter(rest, u.label.size())) {
                size_t afterUnit = pos + u.label.size();
                size_t sp = afterUnit;
                while (sp < sv.size() && isSpaceChar(sv[sp])) ++sp;
                if (sp > afterUnit && startsWithAsciiIgnoreCase(sv.substr(sp), L"later") &&
                    hasWordBoundaryAfter(sv.substr(sp), 5)) {
                    if (dEnd > 5) {
                        errOut = L"相对提醒最多 7 天";
                        return std::nullopt;
                    }
                    uint64_t amount = 0;
                    if (!parseUnsignedDigits(sv.substr(0, dEnd), amount)) {
                        errOut = L"相对提醒最多 7 天";
                        return std::nullopt;
                    }
                    const int64_t total = static_cast<int64_t>(amount) * u.mult;
                    if (total < 1 || total > 10080) {
                        errOut = L"相对提醒最多 7 天";
                        return std::nullopt;
                    }
                    return RelativeMatch{total, sp + 5};
                }
            }
        }
    }

    return std::nullopt;
}

struct PrefixDateTimeMatch {
    CivilTimePoint target{};
    size_t consumed = 0;
    bool rolledOverNextDay = false;
};

inline std::optional<std::chrono::sys_days> parseIsoDatePrefix(std::wstring_view sv, size_t& consumedOut, const wchar_t*& errOut) {
    errOut = nullptr;
    consumedOut = 0;
    if (sv.size() < 10) return std::nullopt;
    const wchar_t sep1 = sv[4];
    const wchar_t sep2 = sv[7];
    if (!((sep1 == L'-' && sep2 == L'-') || (sep1 == L'/' && sep2 == L'/'))) return std::nullopt;
    uint64_t y = 0, m = 0, d = 0;
    if (!parseUnsignedDigits(sv.substr(0, 4), y) ||
        !parseUnsignedDigits(sv.substr(5, 2), m) ||
        !parseUnsignedDigits(sv.substr(8, 2), d)) {
        return std::nullopt;
    }
    const auto ymd = std::chrono::year(static_cast<int>(y)) /
                     std::chrono::month(static_cast<unsigned>(m)) /
                     std::chrono::day(static_cast<unsigned>(d));
    if (!ymd.ok() || ymd.year() < std::chrono::year(1900)) {
        errOut = L"日期时间无效";
        return std::nullopt;
    }
    consumedOut = 10;
    return std::chrono::sys_days(ymd);
}

// 尝试在字符串开头解析完整时间表达式（相对时间 / 日期+时刻 / 时段+时刻 / 裸时刻）
inline std::optional<PrefixDateTimeMatch> parseLeadingExpression(
    std::wstring_view sv,
    CivilTimePoint nowTp,
    std::chrono::sys_days todayDays,
    const wchar_t*& errOut) {
    errOut = nullptr;
    if (sv.empty()) return std::nullopt;

    // 1. 相对时间
    const wchar_t* relErr = nullptr;
    if (auto rel = parseRelativePrefix(sv, relErr)) {
        PrefixDateTimeMatch m;
        m.target = nowTp + std::chrono::minutes(rel->minutesDelta);
        m.consumed = rel->consumed;
        return m;
    }
    if (relErr) {
        errOut = relErr;
        return std::nullopt;
    }

    // 2. 显式 ISO 日期 YYYY-MM-DD / YYYY/MM/DD + 时刻
    size_t isoConsumed = 0;
    const wchar_t* isoErr = nullptr;
    if (auto isoDay = parseIsoDatePrefix(sv, isoConsumed, isoErr)) {
        size_t pos = isoConsumed;
        while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
        const wchar_t* timeErr = nullptr;
        auto ts = parseTimePrefix(sv.substr(pos), PeriodHint::None, timeErr);
        if (!ts) {
            errOut = timeErr ? timeErr : L"时间请使用 24 小时制";
            return std::nullopt;
        }
        CivilTimePoint target = CivilTimePoint(*isoDay) + std::chrono::hours(ts->hour) + std::chrono::minutes(ts->minute);
        if (target <= nowTp) {
            errOut = L"提醒时间已经过去";
            return std::nullopt;
        }
        PrefixDateTimeMatch m;
        m.target = target;
        m.consumed = pos + ts->consumed;
        return m;
    }
    if (isoErr) {
        errOut = isoErr;
        return std::nullopt;
    }

    // 3. 自然语言日期/时段前缀（注意：消费前缀后必须跳过所有前导空白！）
    struct DayPrefix {
        std::wstring_view token;
        bool hasExplicitDay;
        int dayOffset;
        PeriodHint period;
        bool asciiWord;
    };
    static constexpr DayPrefix kPrefixes[] = {
        {L"今天晚上", true, 0, PeriodHint::Evening, false},
        {L"今天下午", true, 0, PeriodHint::Afternoon, false},
        {L"今天上午", true, 0, PeriodHint::Morning, false},
        {L"今天早上", true, 0, PeriodHint::Morning, false},
        {L"今天中午", true, 0, PeriodHint::Noon, false},
        {L"明天晚上", true, 1, PeriodHint::Evening, false},
        {L"明天下午", true, 1, PeriodHint::Afternoon, false},
        {L"明天上午", true, 1, PeriodHint::Morning, false},
        {L"明天早上", true, 1, PeriodHint::Morning, false},
        {L"明天中午", true, 1, PeriodHint::Noon, false},
        {L"今晚", true, 0, PeriodHint::Evening, false},
        {L"今早", true, 0, PeriodHint::Morning, false},
        {L"明晚", true, 1, PeriodHint::Evening, false},
        {L"明早", true, 1, PeriodHint::Morning, false},
        {L"今天", true, 0, PeriodHint::None, false},
        {L"今日", true, 0, PeriodHint::None, false},
        {L"明天", true, 1, PeriodHint::None, false},
        {L"明日", true, 1, PeriodHint::None, false},
        {L"后天", true, 2, PeriodHint::None, false},
        {L"tomorrow", true, 1, PeriodHint::None, true},
        {L"tonight", true, 0, PeriodHint::Evening, true},
        {L"today", true, 0, PeriodHint::None, true},
        {L"晚上", false, 0, PeriodHint::Evening, false},
        {L"下午", false, 0, PeriodHint::Afternoon, false},
        {L"上午", false, 0, PeriodHint::Morning, false},
        {L"早上", false, 0, PeriodHint::Morning, false},
        {L"中午", false, 0, PeriodHint::Noon, false},
    };

    for (const auto& p : kPrefixes) {
        const bool matched = p.asciiWord
            ? (startsWithAsciiIgnoreCase(sv, p.token) && hasWordBoundaryAfter(sv, p.token.size()))
            : sv.starts_with(p.token);
        if (!matched) continue;

        size_t pos = p.token.size();
        while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;

        // 支持叠加中文时段词（如 "明天 晚上 8点半" / "今天 下午 3:00"）
        PeriodHint effectivePeriod = p.period;
        if (effectivePeriod == PeriodHint::None) {
            static constexpr std::pair<std::wstring_view, PeriodHint> kSubPeriods[] = {
                {L"晚上", PeriodHint::Evening},
                {L"下午", PeriodHint::Afternoon},
                {L"上午", PeriodHint::Morning},
                {L"早上", PeriodHint::Morning},
                {L"中午", PeriodHint::Noon},
            };
            for (const auto& [sub, hint] : kSubPeriods) {
                if (sv.substr(pos).starts_with(sub)) {
                    effectivePeriod = hint;
                    pos += sub.size();
                    while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
                    break;
                }
            }
        }

        const wchar_t* timeErr = nullptr;
        auto ts = parseTimePrefix(sv.substr(pos), effectivePeriod, timeErr);
        if (!ts) {
            if (p.hasExplicitDay) {
                errOut = timeErr ? timeErr : L"时间请使用 24 小时制";
                return std::nullopt;
            }
            // 纯时段词（如 "晚上开会"）若无具体时刻则不误报，继续尝试其他解析
            continue;
        }

        std::chrono::sys_days targetDay = todayDays + std::chrono::days(p.dayOffset);
        CivilTimePoint target = CivilTimePoint(targetDay) + std::chrono::hours(ts->hour) + std::chrono::minutes(ts->minute);
        bool rolled = false;
        if (target <= nowTp) {
            if (!p.hasExplicitDay) {
                // 仅写了时段+时刻（未指定“今天”），已过今日则顺延至次日
                target += std::chrono::days(1);
                rolled = true;
            } else {
                errOut = L"提醒时间已经过去";
                return std::nullopt;
            }
        }
        PrefixDateTimeMatch m;
        m.target = target;
        m.consumed = pos + ts->consumed;
        m.rolledOverNextDay = rolled;
        return m;
    }

    // 4. 裸时刻（不带日期）：如 14:30 开会 / 9：00 站会 / 9am standup / 8点半 跑步
    const wchar_t* bareErr = nullptr;
    if (auto ts = parseTimePrefix(sv, PeriodHint::None, bareErr)) {
        CivilTimePoint target = CivilTimePoint(todayDays) + std::chrono::hours(ts->hour) + std::chrono::minutes(ts->minute);
        bool rolled = false;
        if (target <= nowTp) {
            target += std::chrono::days(1);
            rolled = true;
        }
        PrefixDateTimeMatch m;
        m.target = target;
        m.consumed = ts->consumed;
        m.rolledOverNextDay = rolled;
        return m;
    }
    if (bareErr) {
        errOut = bareErr;
        return std::nullopt;
    }

    return std::nullopt;
}

} // namespace detail

/// 解析严格 YYYY-MM-DD 与 HH:MM 为分钟精度时间点。
inline std::optional<CivilTimePoint> parseCivilDateTime(std::wstring_view date, std::wstring_view clock) noexcept {
    if (date.size() != 10 || date[4] != L'-' || date[7] != L'-' ||
        clock.size() != 5 || clock[2] != L':') {
        return std::nullopt;
    }
    uint64_t y = 0, mo = 0, d = 0, h = 0, mi = 0;
    if (!detail::parseUnsignedDigits(date.substr(0, 4), y) ||
        !detail::parseUnsignedDigits(date.substr(5, 2), mo) ||
        !detail::parseUnsignedDigits(date.substr(8, 2), d) ||
        !detail::parseUnsignedDigits(clock.substr(0, 2), h) ||
        !detail::parseUnsignedDigits(clock.substr(3, 2), mi)) {
        return std::nullopt;
    }
    const auto ymd = std::chrono::year(static_cast<int>(y)) /
                     std::chrono::month(static_cast<unsigned>(mo)) /
                     std::chrono::day(static_cast<unsigned>(d));
    if (!ymd.ok() || ymd.year() < std::chrono::year(1900) || h >= 24 || mi >= 60) {
        return std::nullopt;
    }
    return CivilTimePoint(std::chrono::sys_days(ymd)) +
           std::chrono::hours(static_cast<int>(h)) +
           std::chrono::minutes(static_cast<int>(mi));
}

/// 格式化分钟精度时间点为 (YYYY-MM-DD, HH:MM)。
inline std::pair<std::wstring, std::wstring> formatCivilDateTime(CivilTimePoint tp) {
    const auto dayPoint = std::chrono::floor<std::chrono::days>(tp);
    const std::chrono::year_month_day ymd(dayPoint);
    const auto minsOfDay = std::chrono::duration_cast<std::chrono::minutes>(tp - dayPoint).count();
    const int hour = static_cast<int>(minsOfDay / 60);
    const int minute = static_cast<int>(minsOfDay % 60);
    return {
        std::format(L"{:04}-{:02}-{:02}", static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day())),
        std::format(L"{:02}:{:02}", hour, minute)
    };
}

/// 纯 C++23 自然语言快速提醒主解析入口。
/// today: 当前本地日期 YYYY-MM-DD；now: 当前本地时刻 HH:MM。
inline ParseResult parseQuickReminder(std::wstring_view rawInput, std::wstring_view today, std::wstring_view now) {
    const auto nowOpt = parseCivilDateTime(today, now);
    if (!nowOpt) {
        return detail::fail(L"日期时间无效");
    }
    const CivilTimePoint nowTp = *nowOpt;
    const auto todayDays = std::chrono::floor<std::chrono::days>(nowTp);

    for (wchar_t ch : rawInput) {
        if (detail::isControlChar(ch)) {
            return detail::fail(L"包含无效字符");
        }
    }
    const std::wstring_view trimmed = detail::trimView(rawInput);
    if (trimmed.empty()) {
        return detail::fail(L"可用：N分钟后 / N小时后 / 今天H:mm / 明天H:mm / H:mm / YYYY-MM-DD H:mm");
    }
    if (detail::countDisplayChars(trimmed) > 512) {
        return detail::fail(L"内容过长");
    }

    auto finalize = [&](const detail::PrefixDateTimeMatch& match, std::wstring_view rawTitle) -> ParseResult {
        if (match.target >= std::chrono::sys_days(std::chrono::year(10000) / std::chrono::January / 1)) {
            return detail::fail(L"超出日期范围");
        }
        const std::wstring_view cleanTitle = detail::trimView(rawTitle);
        if (cleanTitle.empty()) {
            return detail::fail(L"请补充提醒标题");
        }
        if (detail::countDisplayChars(cleanTitle) > 120) {
            return detail::fail(L"内容过长");
        }
        auto [dStr, tStr] = formatCivilDateTime(match.target);
        ParseResult r;
        r.ok = true;
        r.date = std::move(dStr);
        r.time = std::move(tStr);
        r.title = std::wstring(cleanTitle);
        r.rolledOverNextDay = match.rolledOverNextDay;
        return r;
    };

    // 策略 1：时间表达式在开头（如 "明天 9:00 开会"、"14:30 站会"、"in 20m standup"、"今晚 8点半 健身"）
    const wchar_t* leadingErr = nullptr;
    if (auto lead = detail::parseLeadingExpression(trimmed, nowTp, todayDays, leadingErr)) {
        const std::wstring_view rest = trimmed.substr(lead->consumed);
        // 避免英文单词黏连（如 "9ammeeting" 不是合法词边界，但中文 "15分钟后开会" 允许紧接）
        return finalize(*lead, rest);
    }

    // 策略 2：灵活语序——时间表达式在结尾（以空格分隔的后缀片段，如 "开会 明天 9:00"、"standup in 20m"、"喝水 15分钟后"）
    // 从左到右扫描每个空白分隔起点，寻找能消费到整个字符串末尾的时间表达式，优先最长的合法时间后缀。
    const wchar_t* trailingErr = nullptr;
    for (size_t i = 0; i < trimmed.size(); ++i) {
        if (!detail::isSpaceChar(trimmed[i])) continue;
        size_t nextStart = i + 1;
        while (nextStart < trimmed.size() && detail::isSpaceChar(trimmed[nextStart])) ++nextStart;
        if (nextStart >= trimmed.size()) break;

        const std::wstring_view suffix = trimmed.substr(nextStart);
        const wchar_t* subErr = nullptr;
        if (auto m = detail::parseLeadingExpression(suffix, nowTp, todayDays, subErr)) {
            if (m->consumed == suffix.size()) {
                return finalize(*m, trimmed.substr(0, i));
            }
        } else if (subErr && !trailingErr) {
            trailingErr = subErr;
        }
    }

    if (leadingErr) return detail::fail(leadingErr);
    if (trailingErr) return detail::fail(trailingErr);
    return detail::fail(L"可用：N分钟后 / N小时后 / 今天H:mm / 明天H:mm / H:mm / YYYY-MM-DD H:mm");
}

} // namespace island::quick_reminder
