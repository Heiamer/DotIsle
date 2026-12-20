#pragma once

#include "i18n.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <format>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace island::widget_i18n {

struct SimpleDateTime {
    int year = 2026;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
};

inline std::wstring formatTemplate(std::wstring_view templ,
                                   std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> args) {
    std::wstring out;
    out.reserve(templ.size() + 32);
    size_t i = 0;
    while (i < templ.size()) {
        if (templ[i] == L'{') {
            const size_t close = templ.find(L'}', i + 1);
            if (close != std::wstring_view::npos) {
                const std::wstring_view name = templ.substr(i + 1, close - i - 1);
                bool replaced = false;
                for (const auto& [k, v] : args) {
                    if (k == name) {
                        out.append(v);
                        replaced = true;
                        break;
                    }
                }
                if (replaced) {
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(templ[i]);
        ++i;
    }
    return out;
}

inline std::wstring trFormat(std::string_view key,
                             std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> args,
                             std::wstring_view fallback = {}) {
    return formatTemplate(island::i18n::tr(key, fallback), args);
}

inline std::wstring weekdayShort(uint16_t dow) {
    static constexpr std::array<const char*, 7> kKeys{
        "widgets.weekday.sun", "widgets.weekday.mon", "widgets.weekday.tue", "widgets.weekday.wed",
        "widgets.weekday.thu", "widgets.weekday.fri", "widgets.weekday.sat",
    };
    return island::i18n::tr(kKeys[dow % 7]);
}

inline std::wstring weekdayTiny(uint16_t dow) {
    static constexpr std::array<const char*, 7> kKeys{
        "widgets.weekday.tiny.sun", "widgets.weekday.tiny.mon", "widgets.weekday.tiny.tue", "widgets.weekday.tiny.wed",
        "widgets.weekday.tiny.thu", "widgets.weekday.tiny.fri", "widgets.weekday.tiny.sat",
    };
    return island::i18n::tr(kKeys[dow % 7]);
}

inline std::wstring weekdayTinyMonFirst(size_t index) {
    // 0 = Monday .. 6 = Sunday
    return weekdayTiny(static_cast<uint16_t>((index + 1) % 7));
}

inline std::wstring monthLabel(uint16_t month) {
    static constexpr std::array<const char*, 12> kKeys{
        "widgets.month.1", "widgets.month.2",  "widgets.month.3",  "widgets.month.4",
        "widgets.month.5", "widgets.month.6",  "widgets.month.7",  "widgets.month.8",
        "widgets.month.9", "widgets.month.10", "widgets.month.11", "widgets.month.12",
    };
    const size_t idx = static_cast<size_t>(std::clamp<int>(static_cast<int>(month) - 1, 0, 11));
    return island::i18n::tr(kKeys[idx]);
}

inline std::wstring formatMonthDay(uint16_t month, uint16_t day) {
    const auto m = monthLabel(month);
    const auto d = std::to_wstring(day);
    return trFormat("widgets.date.monthDay", {{L"month", m}, {L"day", d}});
}

inline std::wstring formatMonthDayDotWeekday(uint16_t month, uint16_t day, uint16_t dow) {
    const auto m = monthLabel(month);
    const auto d = std::to_wstring(day);
    const auto w = weekdayShort(dow);
    return trFormat("widgets.date.monthDayDotWeekday", {{L"month", m}, {L"day", d}, {L"weekday", w}});
}

inline std::wstring formatMonthDaySpaceWeekday(uint16_t month, uint16_t day, uint16_t dow) {
    const auto m = monthLabel(month);
    const auto d = std::to_wstring(day);
    const auto w = weekdayShort(dow);
    return trFormat("widgets.date.monthDaySpaceWeekday", {{L"month", m}, {L"day", d}, {L"weekday", w}});
}

inline std::wstring formatMonthDayWideWeekday(uint16_t month, uint16_t day, uint16_t dow) {
    const auto m = monthLabel(month);
    const auto d = std::to_wstring(day);
    const auto w = weekdayShort(dow);
    return trFormat("widgets.date.monthDayWideWeekday", {{L"month", m}, {L"day", d}, {L"weekday", w}});
}

inline std::wstring formatYearMonth(uint16_t year, uint16_t month) {
    const auto y = std::to_wstring(year);
    const auto m = monthLabel(month);
    return trFormat("widgets.date.yearMonth", {{L"year", y}, {L"month", m}});
}

inline std::wstring weatherConditionText(int wmoCode) {
    switch (wmoCode) {
    case 0:
        return island::i18n::tr("widgets.weather.cond.clear");
    case 3:
        return island::i18n::tr("widgets.weather.cond.cloudy");
    case 45:
        return island::i18n::tr("widgets.weather.cond.fog");
    case 61:
        return island::i18n::tr("widgets.weather.cond.rain");
    case 71:
        return island::i18n::tr("widgets.weather.cond.snow");
    case 80:
        return island::i18n::tr("widgets.weather.cond.showers");
    case 95:
        return island::i18n::tr("widgets.weather.cond.thunderstorm");
    default:
        return island::i18n::tr("widgets.weather.cond.cloudy");
    }
}

struct WorldCityInfo {
    const wchar_t* canonicalId = L"";
    const wchar_t* windowsTz = L"";
    const char* localeKey = "";
    bool isUtc = false;
};

inline std::wstring trimWhitespace(std::wstring_view in) {
    size_t start = 0;
    while (start < in.size() && (in[start] == L' ' || in[start] == L'\t' || in[start] == L'\r' || in[start] == L'\n')) {
        ++start;
    }
    size_t end = in.size();
    while (end > start &&
           (in[end - 1] == L' ' || in[end - 1] == L'\t' || in[end - 1] == L'\r' || in[end - 1] == L'\n')) {
        --end;
    }
    return std::wstring(in.substr(start, end - start));
}

inline std::wstring asciiLower(std::wstring_view in) {
    std::wstring out;
    out.reserve(in.size());
    for (wchar_t ch : in) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

inline const std::array<WorldCityInfo, 9>& worldCityPresets() noexcept {
    static constexpr std::array<WorldCityInfo, 9> kPresets{{
        {L"beijing", L"China Standard Time", "widgets.city.beijing", false},
        {L"tokyo", L"Tokyo Standard Time", "widgets.city.tokyo", false},
        {L"london", L"GMT Standard Time", "widgets.city.london", false},
        {L"newYork", L"Eastern Standard Time", "widgets.city.newYork", false},
        {L"paris", L"Romance Standard Time", "widgets.city.paris", false},
        {L"singapore", L"Singapore Standard Time", "widgets.city.singapore", false},
        {L"sydney", L"AUS Eastern Standard Time", "widgets.city.sydney", false},
        {L"losAngeles", L"Pacific Standard Time", "widgets.city.losAngeles", false},
        {L"utc", L"UTC", "widgets.city.utc", true},
    }};
    return kPresets;
}

inline std::optional<WorldCityInfo> resolveWorldCity(std::wstring_view input) {
    static constexpr WorldCityInfo kBeijing{L"beijing", L"China Standard Time", "widgets.city.beijing", false};
    static constexpr WorldCityInfo kTokyo{L"tokyo", L"Tokyo Standard Time", "widgets.city.tokyo", false};
    static constexpr WorldCityInfo kLondon{L"london", L"GMT Standard Time", "widgets.city.london", false};
    static constexpr WorldCityInfo kNewYork{L"newYork", L"Eastern Standard Time", "widgets.city.newYork", false};
    static constexpr WorldCityInfo kSydney{L"sydney", L"AUS Eastern Standard Time", "widgets.city.sydney", false};
    static constexpr WorldCityInfo kUtc{L"utc", L"UTC", "widgets.city.utc", true};
    static constexpr WorldCityInfo kSingapore{L"singapore", L"Singapore Standard Time", "widgets.city.singapore",
                                              false};
    static constexpr WorldCityInfo kParis{L"paris", L"Romance Standard Time", "widgets.city.paris", false};
    static constexpr WorldCityInfo kBerlin{L"berlin", L"W. Europe Standard Time", "widgets.city.berlin", false};
    static constexpr WorldCityInfo kLosAngeles{L"losAngeles", L"Pacific Standard Time", "widgets.city.losAngeles",
                                               false};
    static constexpr WorldCityInfo kSeoul{L"seoul", L"Korea Standard Time", "widgets.city.seoul", false};
    static constexpr WorldCityInfo kHongKong{L"hongKong", L"China Standard Time", "widgets.city.hongKong", false};
    static constexpr WorldCityInfo kDubai{L"dubai", L"Arabian Standard Time", "widgets.city.dubai", false};
    static constexpr WorldCityInfo kChicago{L"chicago", L"Central Standard Time", "widgets.city.chicago", false};
    static constexpr WorldCityInfo kToronto{L"toronto", L"Eastern Standard Time", "widgets.city.toronto", false};
    static constexpr WorldCityInfo kMumbai{L"mumbai", L"India Standard Time", "widgets.city.mumbai", false};

    const std::wstring trimmed = trimWhitespace(input);
    if (trimmed.empty()) return std::nullopt;
    const std::wstring low = asciiLower(trimmed);

    if (low == L"beijing" || low == L"bj" || low == L"shanghai" || low == L"sh" || trimmed == L"\u5317\u4eac" ||
        trimmed == L"\u4e0a\u6d77") {
        return kBeijing;
    }
    if (low == L"tokyo" || low == L"tyo" || trimmed == L"\u4e1c\u4eac") return kTokyo;
    if (low == L"london" || low == L"ldn" || trimmed == L"\u4f26\u6566") return kLondon;
    if (low == L"new york" || low == L"newyork" || low == L"nyc" || trimmed == L"\u7ebd\u7ea6") return kNewYork;
    if (low == L"sydney" || low == L"syd" || trimmed == L"\u6089\u5c3c") return kSydney;
    if (low == L"utc" || low == L"gmt") return kUtc;
    if (low == L"singapore" || low == L"sg" || low == L"sin" || trimmed == L"\u65b0\u52a0\u5761") return kSingapore;
    if (low == L"paris" || low == L"par" || trimmed == L"\u5df4\u9ece") return kParis;
    if (low == L"berlin" || low == L"ber" || trimmed == L"\u67cf\u6797") return kBerlin;
    if (low == L"los angeles" || low == L"losangeles" || low == L"la" || low == L"lax" || low == L"san francisco" ||
        low == L"sanfrancisco" || low == L"sf" || trimmed == L"\u6d1b\u6749\u77f6" ||
        trimmed == L"\u65e7\u91d1\u5c71") {
        return kLosAngeles;
    }
    if (low == L"seoul" || low == L"sel" || trimmed == L"\u9996\u5c14") return kSeoul;
    if (low == L"hong kong" || low == L"hongkong" || low == L"hk" || low == L"hkg" || trimmed == L"\u9999\u6e2f") {
        return kHongKong;
    }
    if (low == L"dubai" || low == L"dxb" || trimmed == L"\u8fea\u62dc") return kDubai;
    if (low == L"chicago" || low == L"chi" || low == L"ord" || trimmed == L"\u829d\u52a0\u54e5") return kChicago;
    if (low == L"toronto" || low == L"yyz" || trimmed == L"\u591a\u4f26\u591a") return kToronto;
    if (low == L"mumbai" || low == L"bom" || low == L"delhi" || trimmed == L"\u5b5f\u4e70") return kMumbai;
    return std::nullopt;
}

inline std::wstring worldCityDisplayName(std::wstring_view city) {
    if (const auto info = resolveWorldCity(city)) {
        return island::i18n::tr(info->localeKey);
    }
    return std::wstring(city);
}

inline bool isLeapYear(int year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

inline int calendarDaysInMonth(int year, int month) noexcept {
    static constexpr int kDays[12]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && isLeapYear(year)) return 29;
    return kDays[month - 1];
}

// Howard Hinnant's civil-to-days algorithm (days since 1970-01-01).
inline int64_t daysFromCivil(int y, int m, int d) noexcept {
    const int64_t yr = static_cast<int64_t>(y) - (m <= 2 ? 1 : 0);
    const int64_t era = (yr >= 0 ? yr : yr - 399) / 400;
    const uint64_t yoe = static_cast<uint64_t>(yr - era * 400);
    const uint64_t doy = (153 * static_cast<uint64_t>(m + (m > 2 ? -3 : 9)) + 2) / 5 + static_cast<uint64_t>(d) - 1;
    const uint64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

inline bool parseFixedDigits(std::wstring_view sv, int& out) noexcept {
    if (sv.empty()) return false;
    int val = 0;
    for (wchar_t ch : sv) {
        if (ch < L'0' || ch > L'9') return false;
        val = val * 10 + (ch - L'0');
    }
    out = val;
    return true;
}

enum class TimeLeftStatus {
    InvalidFormat,
    InvalidDate,
    Today,
    PastDays,
    FutureDays,
    Ended,
    Countdown,
};

struct TimeLeftResult {
    TimeLeftStatus status = TimeLeftStatus::InvalidFormat;
    int64_t days = 0;
    int64_t hours = 0;
    int64_t minutes = 0;

    bool isValid() const noexcept {
        return status != TimeLeftStatus::InvalidFormat && status != TimeLeftStatus::InvalidDate;
    }
};

inline TimeLeftResult classifyTimeLeft(std::wstring_view rawDate, const SimpleDateTime& now, bool timed) noexcept {
    const size_t expectedLen = timed ? 16u : 10u;
    if (rawDate.size() != expectedLen) return {TimeLeftStatus::InvalidFormat};
    if (rawDate[4] != L'-' || rawDate[7] != L'-') return {TimeLeftStatus::InvalidFormat};
    if (timed && (rawDate[10] != L' ' || rawDate[13] != L':')) return {TimeLeftStatus::InvalidFormat};

    int y = 0, m = 0, d = 0, hh = 0, mm = 0;
    if (!parseFixedDigits(rawDate.substr(0, 4), y) || !parseFixedDigits(rawDate.substr(5, 2), m) ||
        !parseFixedDigits(rawDate.substr(8, 2), d)) {
        return {TimeLeftStatus::InvalidFormat};
    }
    if (timed) {
        if (!parseFixedDigits(rawDate.substr(11, 2), hh) || !parseFixedDigits(rawDate.substr(14, 2), mm)) {
            return {TimeLeftStatus::InvalidFormat};
        }
    }
    if (y < 1601 || y > 9999 || m < 1 || m > 12 || d < 1 || d > calendarDaysInMonth(y, m)) {
        return {TimeLeftStatus::InvalidDate};
    }
    if (timed && (hh < 0 || hh > 23 || mm < 0 || mm > 59)) {
        return {TimeLeftStatus::InvalidDate};
    }

    const int64_t startDays = daysFromCivil(now.year, now.month, now.day);
    const int64_t endDays = daysFromCivil(y, m, d);
    const int64_t startMins = startDays * 1440 + (timed ? (static_cast<int64_t>(now.hour) * 60 + now.minute) : 0);
    const int64_t endMins = endDays * 1440 + (timed ? (static_cast<int64_t>(hh) * 60 + mm) : 0);
    const int64_t diffMins = endMins - startMins;

    if (!timed) {
        if (diffMins == 0) return {TimeLeftStatus::Today, 0, 0, 0};
        const int64_t absDays = std::abs(diffMins) / 1440;
        return {diffMins < 0 ? TimeLeftStatus::PastDays : TimeLeftStatus::FutureDays, absDays, 0, 0};
    }
    if (diffMins < 0) return {TimeLeftStatus::Ended, 0, 0, 0};
    return {TimeLeftStatus::Countdown, diffMins / 1440, (diffMins / 60) % 24, diffMins % 60};
}

inline std::wstring formatTimeLeft(const TimeLeftResult& res) {
    switch (res.status) {
    case TimeLeftStatus::InvalidFormat:
        return island::i18n::tr("widgets.timeLeft.setDate");
    case TimeLeftStatus::InvalidDate:
        return island::i18n::tr("widgets.timeLeft.invalidDate");
    case TimeLeftStatus::Today:
        return island::i18n::tr("widgets.timeLeft.today");
    case TimeLeftStatus::PastDays:
        return trFormat("widgets.timeLeft.pastDays", {{L"days", std::to_wstring(res.days)}});
    case TimeLeftStatus::FutureDays:
        return trFormat("widgets.timeLeft.futureDays", {{L"days", std::to_wstring(res.days)}});
    case TimeLeftStatus::Ended:
        return island::i18n::tr("widgets.timeLeft.ended");
    case TimeLeftStatus::Countdown: {
        const auto dStr = std::to_wstring(res.days);
        const auto hStr = std::format(L"{:02}", res.hours);
        const auto mStr = std::format(L"{:02}", res.minutes);
        return trFormat("widgets.timeLeft.countdown", {{L"days", dStr}, {L"hours", hStr}, {L"minutes", mStr}});
    }
    }
    return island::i18n::tr("widgets.timeLeft.setDate");
}

inline std::wstring formatTimeLeft(std::wstring_view rawDate, const SimpleDateTime& now, bool timed) {
    return formatTimeLeft(classifyTimeLeft(rawDate, now, timed));
}

inline std::wstring widgetAccessibleName(std::wstring_view kind, std::wstring_view pluginName = {}) {
    if (kind == L"clock" || kind == L"analogClock") return island::i18n::tr("widgets.a11y.clock");
    if (kind == L"calendar" || kind == L"miniCalendar") return island::i18n::tr("widgets.a11y.calendar");
    if (kind == L"todos") return island::i18n::tr("widgets.a11y.todos");
    if (kind == L"focus" || kind == L"pomodoro") return island::i18n::tr("widgets.a11y.focus");
    if (kind == L"music") return island::i18n::tr("widgets.a11y.music");
    if (kind == L"system" || kind == L"systemPro") return island::i18n::tr("widgets.a11y.system");
    if (kind == L"note") return island::i18n::tr("widgets.a11y.note");
    if (kind == L"weather") return island::i18n::tr("widgets.a11y.weather");
    if (kind == L"battery") return island::i18n::tr("widgets.a11y.battery");
    if (kind == L"volumeSlider") return island::i18n::tr("widgets.a11y.volume");
    if (kind == L"hydration" || kind == L"waterGoal") return island::i18n::tr("widgets.a11y.hydration");
    if (kind == L"plugin") {
        return pluginName.empty() ? island::i18n::tr("widgets.a11y.pluginFallback")
                                  : trFormat("widgets.a11y.pluginNamed", {{L"name", pluginName}});
    }
    return trFormat("widgets.a11y.generic", {{L"kind", kind}});
}

inline std::wstring widgetMenuAccessibleName(std::wstring_view rootName) {
    return trFormat("widgets.a11y.menuAction", {{L"name", rootName}});
}

inline std::wstring widgetPopoverAccessibleName(std::wstring_view rootName) {
    return trFormat("widgets.a11y.popoverRoot", {{L"name", rootName}});
}

inline std::wstring classifyDeviceIcon(std::wstring_view lowerName) {
    if (lowerName.contains(L"airpods") || lowerName.contains(L"buds") || lowerName.contains(L"head") ||
        lowerName.contains(L"ear") || lowerName.contains(L"pod") || lowerName.contains(L"sony") ||
        lowerName.contains(L"wh-") || lowerName.contains(L"wf-") || lowerName.contains(L"audio") ||
        lowerName.contains(L"\u8033\u673a") || lowerName.contains(L"\u97f3\u9891")) {
        return L"earbuds";
    }
    if (lowerName.contains(L"mouse") || lowerName.contains(L"master") || lowerName.contains(L"\u9f20\u6807")) {
        return L"mouse";
    }
    if (lowerName.contains(L"key") || lowerName.contains(L"hhkb") || lowerName.contains(L"\u952e\u76d8")) {
        return L"keyboard";
    }
    if (lowerName.contains(L"book") || lowerName.contains(L"laptop") || lowerName.contains(L"pc") ||
        lowerName.contains(L"\u672c\u673a")) {
        return L"laptop";
    }
    return L"device";
}

} // namespace island::widget_i18n
