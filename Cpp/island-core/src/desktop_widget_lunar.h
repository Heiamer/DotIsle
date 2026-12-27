#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::desktop_astro {

/// 农历日期结构（纯 C++23，支持 2000–2100 年公历精准换算）。
struct LunarDate {
    int year = 2026;
    int month = 1;       ///< 1..12
    int day = 1;         ///< 1..30
    bool isLeap = false; ///< 是否闰月
    std::wstring monthName;   ///< 如 "十一月"、"闰六月"、"腊月"、"正月"
    std::wstring dayName;     ///< 如 "初一"、"十五"、"廿八"
    std::wstring gzYear;      ///< 如 "丙午"
    std::wstring zodiac;      ///< 如 "马"
    std::wstring shortLabel;  ///< 网格单日简标：初一显示月名，否则显示日名（或节气/节日）
};

/// 实时月相计算结果。
struct MoonPhaseInfo {
    double ageDays = 0.0;        ///< 当前月龄（0.0 ~ 29.53 天）
    double phaseFraction = 0.0;  ///< 周期相位 [0.0, 1.0)，0=新月，0.5=满月
    double illumination = 0.0;   ///< 月面照明率 [0.0, 1.0]
    double daysToFullMoon = 0.0; ///< 距离下次满月天数
    int phaseIndex = 0;          ///< 0..7 对应 8 个月相阶段
    std::wstring name;           ///< 中文月相名：新月/蛾眉月/上弦月/盈凸月/满月/亏凸月/下弦月/残月
    bool waxing = true;          ///< 是否盈月（上弦阶段右侧亮，下弦阶段左侧亮）
};

namespace detail {

// 2000–2100 年农历压缩编码表（共 101 年）：
// bit 0..3: 闰月月份（0 表示无闰月，1..12）
// bit 4..15: 1..12 月大小月标志（1=30天，0=29天，bit 15 对应正月，bit 4 对应十二月）
// bit 16: 闰月大小（1=30天，0=29天）
inline constexpr std::array<std::uint32_t, 101> kLunarInfo2000To2100 = {
    0x0c960, 0x0d954, 0x0d4a0, 0x0da50, 0x07552, 0x056a0, 0x0abb7, 0x025d0, 0x092d0, 0x0cab5, // 2000-2009
    0x0a950, 0x0b4a0, 0x0baa4, 0x0ad50, 0x055d9, 0x04ba0, 0x0a5b0, 0x15176, 0x052b0, 0x0a930, // 2010-2019
    0x07954, 0x06aa0, 0x0ad50, 0x05b52, 0x04b60, 0x0a6e6, 0x0a4e0, 0x0d260, 0x0ea65, 0x0d530, // 2020-2029
    0x05aa0, 0x076a3, 0x096d0, 0x04afb, 0x04ad0, 0x0a4d0, 0x1d0b6, 0x0d250, 0x0d520, 0x0dd45, // 2030-2039
    0x0b5a0, 0x056d0, 0x055b2, 0x049b0, 0x0a577, 0x0a4b0, 0x0aa50, 0x1b255, 0x06d20, 0x0ada0, // 2040-2049
    0x14b63, 0x09370, 0x049f8, 0x04970, 0x064b0, 0x168a6, 0x0ea50, 0x06b20, 0x1a6c4, 0x0aae0, // 2050-2059
    0x092e0, 0x0d2e3, 0x0c960, 0x0d557, 0x0d4a0, 0x0da50, 0x05d55, 0x056a0, 0x0a6d0, 0x055d4, // 2060-2069
    0x052d0, 0x0a9b8, 0x0a950, 0x0b4a0, 0x0b6a6, 0x0ad50, 0x055a0, 0x0aba4, 0x0a5b0, 0x052b0, // 2070-2079
    0x0b273, 0x06930, 0x07337, 0x06aa0, 0x0ad50, 0x14b55, 0x04b60, 0x0a570, 0x054e4, 0x0d160, // 2080-2089
    0x0e968, 0x0d520, 0x0daa0, 0x16aa6, 0x056d0, 0x04ae0, 0x0a9d4, 0x0a2d0, 0x0d150, 0x0f252, // 2090-2099
    0x0d520, // 2100
};

constexpr int lunarLeapMonth(int year) noexcept {
    if (year < 2000 || year > 2100) return 0;
    return static_cast<int>(kLunarInfo2000To2100[static_cast<std::size_t>(year - 2000)] & 0xFu);
}

constexpr int lunarLeapDays(int year) noexcept {
    if (lunarLeapMonth(year) == 0) return 0;
    return (kLunarInfo2000To2100[static_cast<std::size_t>(year - 2000)] & 0x10000u) ? 30 : 29;
}

constexpr int lunarMonthDays(int year, int month) noexcept {
    if (year < 2000 || year > 2100 || month < 1 || month > 12) return 29;
    const std::uint32_t mask = 0x10000u >> month;
    return (kLunarInfo2000To2100[static_cast<std::size_t>(year - 2000)] & mask) ? 30 : 29;
}

constexpr int lunarYearDays(int year) noexcept {
    int sum = 348;
    const std::uint32_t info = kLunarInfo2000To2100[static_cast<std::size_t>(year - 2000)];
    for (std::uint32_t mask = 0x8000u; mask > 0x8u; mask >>= 1) {
        if ((info & mask) != 0u) sum += 1;
    }
    return sum + lunarLeapDays(year);
}

// 格里高利历转儒略日数（整数日，用于精确计算日期差）
constexpr std::int64_t gregorianToJdn(int y, int m, int d) noexcept {
    const int a = (14 - m) / 12;
    const int yy = y + 4800 - a;
    const int mm = m + 12 * a - 3;
    return static_cast<std::int64_t>(d) +
           static_cast<std::int64_t>((153 * mm + 2) / 5) +
           365LL * yy + yy / 4 - yy / 100 + yy / 400 - 32045LL;
}

inline std::wstring formatLunarMonth(int month, bool isLeap) {
    static constexpr const wchar_t* kMonths[12]{
        L"正月", L"二月", L"三月", L"四月", L"五月", L"六月",
        L"七月", L"八月", L"九月", L"十月", L"冬月", L"腊月"
    };
    const int idx = std::clamp(month, 1, 12) - 1;
    return isLeap ? (std::wstring(L"闰") + kMonths[idx]) : std::wstring(kMonths[idx]);
}

inline std::wstring formatLunarDay(int day) {
    static constexpr const wchar_t* kNum[10]{L"十", L"一", L"二", L"三", L"四", L"五", L"六", L"七", L"八", L"九"};
    const int d = std::clamp(day, 1, 30);
    if (d == 10) return L"初十";
    if (d == 20) return L"二十";
    if (d == 30) return L"三十";
    if (d < 10) return std::wstring(L"初") + kNum[d];
    if (d < 20) return std::wstring(L"十") + kNum[d - 10];
    return std::wstring(L"廿") + kNum[d - 20];
}

inline std::wstring lunarFestival(int month, int day, bool isLeap) {
    if (isLeap) return {};
    if (month == 1 && day == 1) return L"春节";
    if (month == 1 && day == 15) return L"元宵";
    if (month == 5 && day == 5) return L"端午";
    if (month == 7 && day == 7) return L"七夕";
    if (month == 8 && day == 15) return L"中秋";
    if (month == 9 && day == 9) return L"重阳";
    if (month == 12 && day == 8) return L"腊八";
    return {};
}

} // namespace detail

/// 公历转农历（基准日：2000年2月5日 = 农历2000年正月初一）。
inline LunarDate solarToLunar(int year, int month, int day) {
    LunarDate out{};
    const int cy = std::clamp(year, 2000, 2100);
    const int cm = std::clamp(month, 1, 12);
    const int cd = std::clamp(day, 1, 31);

    constexpr std::int64_t kBaseJdn = detail::gregorianToJdn(2000, 2, 5);
    std::int64_t offset = detail::gregorianToJdn(cy, cm, cd) - kBaseJdn;

    if (offset < 0) {
        // 2000年1月1日~2月4日属于己卯年（1999年）冬月/腊月
        out.year = 1999;
        out.month = (offset < -30) ? 11 : 12;
        out.day = static_cast<int>(offset < -30 ? (30 + offset + 30) : (31 + offset));
        out.day = std::clamp(out.day, 1, 30);
    } else {
        int ly = 2000;
        while (ly < 2100) {
            const int yd = detail::lunarYearDays(ly);
            if (offset < yd) break;
            offset -= yd;
            ++ly;
        }
        const int leap = detail::lunarLeapMonth(ly);
        bool isLeap = false;
        int lm = 1;
        for (; lm <= 12; ++lm) {
            int md = detail::lunarMonthDays(ly, lm);
            if (offset < md) break;
            offset -= md;
            if (leap > 0 && lm == leap) {
                const int ld = detail::lunarLeapDays(ly);
                if (offset < ld) {
                    isLeap = true;
                    break;
                }
                offset -= ld;
            }
        }
        out.year = ly;
        out.month = std::clamp(lm, 1, 12);
        out.day = static_cast<int>(offset) + 1;
        out.isLeap = isLeap;
    }

    static constexpr const wchar_t* kGan[10]{L"甲", L"乙", L"丙", L"丁", L"戊", L"己", L"庚", L"辛", L"壬", L"癸"};
    static constexpr const wchar_t* kZhi[12]{L"子", L"丑", L"寅", L"卯", L"辰", L"巳", L"午", L"未", L"申", L"酉", L"戌", L"亥"};
    static constexpr const wchar_t* kZodiac[12]{L"鼠", L"牛", L"虎", L"兔", L"龙", L"蛇", L"马", L"羊", L"猴", L"鸡", L"狗", L"猪"};
    const int gzIdx = ((out.year - 1984) % 60 + 60) % 60;
    out.gzYear = std::wstring(kGan[gzIdx % 10]) + kZhi[gzIdx % 12];
    out.zodiac = kZodiac[gzIdx % 12];
    out.monthName = detail::formatLunarMonth(out.month, out.isLeap);
    out.dayName = detail::formatLunarDay(out.day);

    const std::wstring fest = detail::lunarFestival(out.month, out.day, out.isLeap);
    if (!fest.empty()) {
        out.shortLabel = fest;
    } else if (out.day == 1) {
        out.shortLabel = out.monthName;
    } else {
        out.shortLabel = out.dayName;
    }
    return out;
}

/// 根据本地年月日时分计算精确实时月相（基于 2000-01-06 18:14 UTC 朔日历元与 29.53058867 天朔望月）。
inline MoonPhaseInfo computeMoonPhase(int year, int month, int day, int hour = 12, int minute = 0) noexcept {
    constexpr double kSynodicMonth = 29.53058867;
    // JDN(2000-01-06) = 2451550，18:14 UTC 相对 12:00 偏移 +0.259722 天
    constexpr double kRefNewMoonJd = 2451550.259722;
    const double jd = static_cast<double>(detail::gregorianToJdn(year, month, day)) +
                      (static_cast<double>(hour) - 12.0 + static_cast<double>(minute) / 60.0) / 24.0;
    double age = std::fmod(jd - kRefNewMoonJd, kSynodicMonth);
    if (age < 0.0) age += kSynodicMonth;

    MoonPhaseInfo info{};
    info.ageDays = age;
    info.phaseFraction = age / kSynodicMonth;
    constexpr double kTwoPi = 6.28318530717958647692;
    info.illumination = 0.5 * (1.0 - std::cos(kTwoPi * info.phaseFraction));
    info.waxing = info.phaseFraction < 0.5;

    constexpr double kFullAge = kSynodicMonth * 0.5;
    info.daysToFullMoon = (age <= kFullAge) ? (kFullAge - age) : (kSynodicMonth - age + kFullAge);

    static constexpr const wchar_t* kNames[8]{
        L"新月", L"蛾眉月", L"上弦月", L"盈凸月",
        L"满月", L"亏凸月", L"下弦月", L"残月"
    };
    const int idx = static_cast<int>(std::floor(info.phaseFraction * 8.0 + 0.5)) & 7;
    info.phaseIndex = idx;
    info.name = kNames[idx];
    return info;
}

} // namespace island::desktop_astro
