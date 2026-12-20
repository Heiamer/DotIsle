#include "calendar_sync.h"
#include "json_util.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <thread>

namespace island::calendar_sync {
namespace {

std::string asciiLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string asciiUpper(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string trimCopy(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return std::string(s.substr(a, b - a));
}

bool hasControlChars(std::string_view s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

constexpr int64_t kMaxDurationSeconds = 10LL * 366 * 86400; // 10 years
constexpr int kMaxUtcOffsetSeconds = 14 * 3600;
constexpr size_t kMaxUnfoldedLineBytes = 64u * 1024u;
constexpr size_t kMaxIcsLines = 100000u;
constexpr size_t kMaxComponentNestingDepth = 32u;
constexpr size_t kMaxParsedEvents = 4096u;
constexpr size_t kMaxParsedTodos = 2048u;
constexpr size_t kMaxCalDavXmlBlocks = 1024u;

bool checkedAddInt64(int64_t a, int64_t b, int64_t& out) noexcept {
    if (b > 0 && a > std::numeric_limits<int64_t>::max() - b) return false;
    if (b < 0 && a < std::numeric_limits<int64_t>::min() - b) return false;
    out = a + b;
    return true;
}

bool checkedMulInt64(int64_t a, int64_t b, int64_t& out) noexcept {
    if (a == 0 || b == 0) {
        out = 0;
        return true;
    }
    if (a > 0) {
        if (b > 0 && a > std::numeric_limits<int64_t>::max() / b) return false;
        if (b < 0 && b < std::numeric_limits<int64_t>::min() / a) return false;
    } else {
        if (b > 0 && a < std::numeric_limits<int64_t>::min() / b) return false;
        if (b < 0 && a < std::numeric_limits<int64_t>::max() / b) return false;
    }
    out = a * b;
    return true;
}

bool isLeapYear(int y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int daysInMonth(int y, int m) noexcept {
    static constexpr std::array<int, 12> kDays{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeapYear(y)) return 29;
    return kDays[static_cast<size_t>(m - 1)];
}

// Howard Hinnant's civil calendar algorithms (portable, thread-safe, zero CRT warnings).
int64_t daysFromCivil(int y, unsigned m, unsigned d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2 ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

// 0 = Sunday, 1 = Monday, ..., 6 = Saturday
int weekdayFromDays(int64_t z) noexcept {
    const int64_t w = (z + 4) % 7;
    return static_cast<int>(w < 0 ? w + 7 : w);
}

std::optional<int> parseDigits(std::string_view sv) noexcept {
    if (sv.empty()) return std::nullopt;
    int val = 0;
    for (unsigned char c : sv) {
        if (c < '0' || c > '9') return std::nullopt;
        if (val > (std::numeric_limits<int>::max() - 9) / 10) return std::nullopt;
        val = val * 10 + (c - '0');
    }
    return val;
}

std::optional<int> resolveTzidOffsetSeconds(std::string_view tzid) noexcept {
    std::string key = asciiUpper(trimCopy(tzid));
    if (key.size() >= 2 && key.front() == '"' && key.back() == '"') {
        key = key.substr(1, key.size() - 2);
    }
    if (key.empty()) return std::nullopt;
    if (key == "UTC" || key == "ETC/UTC" || key == "GMT" || key == "ETC/GMT" || key == "Z" ||
        key == "GREENWICH STANDARD TIME" || key == "EUROPE/LONDON" || key == "GMT STANDARD TIME") {
        return 0;
    }
    if (key == "ASIA/SHANGHAI" || key == "ASIA/CHONGQING" || key == "ASIA/HARBIN" || key == "ASIA/TAIPEI" ||
        key == "ASIA/HONG_KONG" || key == "ASIA/SINGAPORE" || key == "CHINA STANDARD TIME" ||
        key == "TAIPEI STANDARD TIME" || key == "SINGAPORE STANDARD TIME" || key == "CST") {
        return 8 * 3600;
    }
    if (key == "ASIA/TOKYO" || key == "ASIA/SEOUL" || key == "TOKYO STANDARD TIME" || key == "KOREA STANDARD TIME" ||
        key == "JST" || key == "KST") {
        return 9 * 3600;
    }
    if (key == "ASIA/KOLKATA" || key == "INDIA STANDARD TIME") {
        return 5 * 3600 + 1800;
    }
    if (key == "EUROPE/BERLIN" || key == "EUROPE/PARIS" || key == "EUROPE/AMSTERDAM" ||
        key == "W. EUROPE STANDARD TIME" || key == "CENTRAL EUROPEAN STANDARD TIME" || key == "CET") {
        return 1 * 3600;
    }
    if (key == "AMERICA/NEW_YORK" || key == "EASTERN STANDARD TIME" || key == "US/EASTERN" || key == "EST") {
        return -5 * 3600;
    }
    if (key == "EDT") return -4 * 3600;
    if (key == "AMERICA/CHICAGO" || key == "CENTRAL STANDARD TIME" || key == "US/CENTRAL") {
        return -6 * 3600;
    }
    if (key == "AMERICA/DENVER" || key == "MOUNTAIN STANDARD TIME" || key == "US/MOUNTAIN") {
        return -7 * 3600;
    }
    if (key == "AMERICA/LOS_ANGELES" || key == "PACIFIC STANDARD TIME" || key == "US/PACIFIC" || key == "PST") {
        return -8 * 3600;
    }
    if (key == "PDT") return -7 * 3600;
    if (key == "AUSTRALIA/SYDNEY" || key == "AUS EASTERN STANDARD TIME") {
        return 10 * 3600;
    }
    // Parse explicit UTC+HH:MM / UTC-HH:MM / GMT+08:00 / +0800
    std::string_view sv = key;
    if (sv.starts_with("UTC") || sv.starts_with("GMT")) sv.remove_prefix(3);
    if (!sv.empty() && (sv.front() == '+' || sv.front() == '-')) {
        const int sign = sv.front() == '-' ? -1 : 1;
        sv.remove_prefix(1);
        int hh = 0;
        int mm = 0;
        if (auto colon = sv.find(':'); colon != std::string_view::npos) {
            auto hOpt = parseDigits(sv.substr(0, colon));
            auto mOpt = parseDigits(sv.substr(colon + 1));
            if (hOpt && mOpt && *hOpt <= 14 && *mOpt < 60 && !(*hOpt == 14 && *mOpt > 0)) {
                hh = *hOpt;
                mm = *mOpt;
                return sign * (hh * 3600 + mm * 60);
            }
        } else if (sv.size() == 4) {
            auto hOpt = parseDigits(sv.substr(0, 2));
            auto mOpt = parseDigits(sv.substr(2, 2));
            if (hOpt && mOpt && *hOpt <= 14 && *mOpt < 60 && !(*hOpt == 14 && *mOpt > 0)) {
                return sign * (*hOpt * 3600 + *mOpt * 60);
            }
        } else if (sv.size() == 1 || sv.size() == 2) {
            auto hOpt = parseDigits(sv);
            if (hOpt && *hOpt <= 14) {
                return sign * (*hOpt * 3600);
            }
        }
    }
    return std::nullopt;
}

struct ParsedDateTime {
    int64_t utcSec = 0;
    bool allDay = false;
};

std::optional<ParsedDateTime> parseIcsDateTime(std::string_view rawVal,
                                               const std::unordered_map<std::string, std::string>& params,
                                               int localUtcOffsetSec) {
    std::string val = trimCopy(rawVal);
    if (val.size() < 8 || val.size() > 16) return std::nullopt;
    const int clampedLocalOffset = std::clamp(localUtcOffsetSec, -kMaxUtcOffsetSeconds, kMaxUtcOffsetSeconds);

    bool valueDate = false;
    if (auto it = params.find("VALUE"); it != params.end() && asciiUpper(it->second) == "DATE") {
        valueDate = true;
    }
    if (val.size() == 8) valueDate = true;

    auto yOpt = parseDigits(std::string_view(val).substr(0, 4));
    auto mOpt = parseDigits(std::string_view(val).substr(4, 2));
    auto dOpt = parseDigits(std::string_view(val).substr(6, 2));
    if (!yOpt || !mOpt || !dOpt || *yOpt < 1900 || *yOpt > 2999 || *mOpt < 1 || *mOpt > 12 || *dOpt < 1 ||
        *dOpt > daysInMonth(*yOpt, *mOpt)) {
        return std::nullopt;
    }

    const int64_t dayNum = daysFromCivil(*yOpt, static_cast<unsigned>(*mOpt), static_cast<unsigned>(*dOpt));
    if (valueDate) {
        if (val.size() != 8) return std::nullopt;
        // All-day date starts at 00:00:00 in local timezone
        return ParsedDateTime{dayNum * 86400 - clampedLocalOffset, true};
    }

    if (val.size() != 15 && !(val.size() == 16 && (val[15] == 'Z' || val[15] == 'z'))) return std::nullopt;
    if (val[8] != 'T' && val[8] != 't') return std::nullopt;
    auto hOpt = parseDigits(std::string_view(val).substr(9, 2));
    auto minOpt = parseDigits(std::string_view(val).substr(11, 2));
    auto sOpt = parseDigits(std::string_view(val).substr(13, 2));
    if (!hOpt || !minOpt || !sOpt || *hOpt > 23 || *minOpt > 59 || *sOpt > 60) {
        return std::nullopt;
    }

    const int64_t secOfDay = static_cast<int64_t>(*hOpt) * 3600 + static_cast<int64_t>(*minOpt) * 60 + *sOpt;
    const int64_t rawEpoch = dayNum * 86400 + secOfDay;

    if (val.size() == 16 && (val[15] == 'Z' || val[15] == 'z')) {
        return ParsedDateTime{rawEpoch, false};
    }

    int offsetSec = clampedLocalOffset;
    if (auto it = params.find("TZID"); it != params.end()) {
        if (auto tz = resolveTzidOffsetSeconds(it->second)) {
            offsetSec = *tz;
        }
    }
    return ParsedDateTime{rawEpoch - offsetSec, false};
}

// Parses RFC 5545 DURATION like PT30M, PT1H15M, P1D, -PT15M (overflow-safe & bounded)
std::optional<int64_t> parseIcsDurationSeconds(std::string_view raw) {
    std::string s = asciiUpper(trimCopy(raw));
    if (s.empty() || s.size() > 64) return std::nullopt;
    size_t i = 0;
    int64_t sign = 1;
    if (s[i] == '-') {
        sign = -1;
        ++i;
    } else if (s[i] == '+') {
        ++i;
    }
    if (i >= s.size() || s[i] != 'P') return std::nullopt;
    ++i;
    bool inTime = false;
    int64_t total = 0;
    bool any = false;
    while (i < s.size()) {
        if (s[i] == 'T') {
            if (inTime) return std::nullopt;
            inTime = true;
            ++i;
            continue;
        }
        size_t numStart = i;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])))
            ++i;
        if (i == numStart || i >= s.size()) return std::nullopt;
        auto nOpt = parseDigits(std::string_view(s).substr(numStart, i - numStart));
        if (!nOpt) return std::nullopt;
        const char unit = s[i++];
        int64_t unitSec = 0;
        if (!inTime) {
            if (unit == 'W')
                unitSec = 7 * 86400;
            else if (unit == 'D')
                unitSec = 86400;
            else
                return std::nullopt;
        } else {
            if (unit == 'H')
                unitSec = 3600;
            else if (unit == 'M')
                unitSec = 60;
            else if (unit == 'S')
                unitSec = 1;
            else
                return std::nullopt;
        }
        int64_t delta = 0;
        if (!checkedMulInt64(static_cast<int64_t>(*nOpt), unitSec, delta)) return std::nullopt;
        if (!checkedAddInt64(total, delta, total)) return std::nullopt;
        if (total > kMaxDurationSeconds) return std::nullopt;
        any = true;
    }
    if (!any) return std::nullopt;
    return sign * total;
}

std::string unescapeIcsText(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char next = s[++i];
            switch (next) {
            case 'n':
            case 'N':
                out.push_back('\n');
                break;
            case ',':
                out.push_back(',');
                break;
            case ';':
                out.push_back(';');
                break;
            case '\\':
                out.push_back('\\');
                break;
            default:
                out.push_back(next);
                break;
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// RFC 5545 section 3.1: CRLF/LF/CR followed by single space or HTAB unfolds lines (bounded against DoS).
std::vector<std::string> unfoldIcsLines(std::string_view text) {
    std::vector<std::string> lines;
    if (text.size() > kMaxFetchResponseBytes) {
        text = text.substr(0, kMaxFetchResponseBytes);
    }
    // Strip UTF-8 BOM if present
    while (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
           static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    auto appendBoundedSanitized = [](std::string& dst, std::string_view chunk) {
        if (dst.size() >= kMaxUnfoldedLineBytes) return;
        const size_t remaining = kMaxUnfoldedLineBytes - dst.size();
        const size_t toCopy = std::min(chunk.size(), remaining);
        for (size_t i = 0; i < toCopy; ++i) {
            if (chunk[i] != '\0') dst.push_back(chunk[i]);
        }
    };

    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find_first_of("\r\n", pos);
        std::string_view line;
        if (end == std::string_view::npos) {
            line = text.substr(pos);
            pos = text.size();
        } else {
            line = text.substr(pos, end - pos);
            if (text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n') {
                pos = end + 2;
            } else {
                pos = end + 1;
            }
        }
        if (!line.empty() && (line.front() == ' ' || line.front() == '\t') && !lines.empty()) {
            appendBoundedSanitized(lines.back(), line.substr(1));
        } else {
            if (lines.size() >= kMaxIcsLines) break;
            std::string clean;
            clean.reserve(std::min(line.size(), kMaxUnfoldedLineBytes));
            appendBoundedSanitized(clean, line);
            lines.push_back(std::move(clean));
        }
    }
    return lines;
}

struct IcsContentLine {
    std::string name;
    std::unordered_map<std::string, std::string> params;
    std::string value;
};

std::optional<IcsContentLine> parseContentLine(std::string_view line) {
    // Find first ':' outside double quotes
    bool inQuotes = false;
    size_t colon = std::string_view::npos;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') {
            inQuotes = !inQuotes;
        } else if (line[i] == ':' && !inQuotes) {
            colon = i;
            break;
        }
    }
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;

    IcsContentLine out;
    out.value = std::string(line.substr(colon + 1));

    const std::string_view header = line.substr(0, colon);
    size_t start = 0;
    bool first = true;
    inQuotes = false;
    for (size_t i = 0; i <= header.size(); ++i) {
        if (i < header.size() && header[i] == '"') {
            inQuotes = !inQuotes;
            continue;
        }
        if ((i == header.size() || (header[i] == ';' && !inQuotes))) {
            std::string_view token = header.substr(start, i - start);
            if (first) {
                out.name = asciiUpper(trimCopy(token));
                first = false;
            } else {
                if (auto eq = token.find('='); eq != std::string_view::npos) {
                    std::string pKey = asciiUpper(trimCopy(token.substr(0, eq)));
                    std::string pVal = trimCopy(token.substr(eq + 1));
                    if (pVal.size() >= 2 && pVal.front() == '"' && pVal.back() == '"') {
                        pVal = pVal.substr(1, pVal.size() - 2);
                    }
                    if (!pKey.empty()) out.params[std::move(pKey)] = std::move(pVal);
                }
            }
            start = i + 1;
        }
    }
    if (out.name.empty()) return std::nullopt;
    return out;
}

struct ParsedRRule {
    std::string freq; // DAILY / WEEKLY
    int interval = 1;
    int count = 0; // 0 = unlimited
    int64_t untilUtcSec = 0;
    bool hasUntil = false;
    std::array<bool, 7> byDay{}; // 0=SU..6=SA
    bool hasByDay = false;
};

int weekdayCodeToIndex(std::string_view code) noexcept {
    // Strip optional ordinal prefix like "1MO", "-1FR"
    if (code.size() >= 2) {
        code = code.substr(code.size() - 2);
    }
    if (code == "SU") return 0;
    if (code == "MO") return 1;
    if (code == "TU") return 2;
    if (code == "WE") return 3;
    if (code == "TH") return 4;
    if (code == "FR") return 5;
    if (code == "SA") return 6;
    return -1;
}

std::optional<ParsedRRule> parseRRule(std::string_view raw, int localUtcOffsetSec) {
    if (raw.empty() || raw.size() > 1024) return std::nullopt;
    ParsedRRule rule;
    size_t pos = 0;
    size_t partCount = 0;
    while (pos < raw.size()) {
        if (++partCount > 32) return std::nullopt;
        size_t semi = raw.find(';', pos);
        std::string_view part = (semi == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, semi - pos);
        pos = (semi == std::string_view::npos) ? raw.size() : semi + 1;

        auto eq = part.find('=');
        if (eq == std::string_view::npos) continue;
        std::string key = asciiUpper(trimCopy(part.substr(0, eq)));
        std::string val = asciiUpper(trimCopy(part.substr(eq + 1)));

        if (key == "FREQ") {
            rule.freq = val;
        } else if (key == "INTERVAL") {
            auto n = parseDigits(val);
            if (!n || *n < 1 || *n > 366) return std::nullopt;
            rule.interval = *n;
        } else if (key == "COUNT") {
            auto n = parseDigits(val);
            if (!n || *n < 1) return std::nullopt;
            rule.count = std::min(*n, 1000);
        } else if (key == "UNTIL") {
            std::unordered_map<std::string, std::string> emptyParams;
            auto dt = parseIcsDateTime(val, emptyParams, localUtcOffsetSec);
            if (!dt) return std::nullopt;
            int64_t untilEnd = dt->utcSec;
            if (dt->allDay && !checkedAddInt64(dt->utcSec, 86399, untilEnd)) return std::nullopt;
            rule.untilUtcSec = untilEnd;
            rule.hasUntil = true;
        } else if (key == "BYDAY") {
            size_t bpos = 0;
            size_t dayTokens = 0;
            bool anyDay = false;
            while (bpos < val.size()) {
                if (++dayTokens > 14) return std::nullopt;
                size_t comma = val.find(',', bpos);
                std::string_view dayTok = (comma == std::string_view::npos)
                                              ? std::string_view(val).substr(bpos)
                                              : std::string_view(val).substr(bpos, comma - bpos);
                bpos = (comma == std::string_view::npos) ? val.size() : comma + 1;
                const int idx = weekdayCodeToIndex(trimCopy(dayTok));
                if (idx < 0 || idx >= 7) return std::nullopt;
                rule.byDay[static_cast<size_t>(idx)] = true;
                anyDay = true;
            }
            if (!anyDay) return std::nullopt;
            rule.hasByDay = true;
        }
    }
    if (rule.freq != "DAILY" && rule.freq != "WEEKLY") return std::nullopt;
    return rule;
}

std::vector<int64_t> expandRecurrenceStarts(int64_t baseStartUtcSec, const ParsedRRule& rule,
                                            const IcsParseOptions& options) {
    std::vector<int64_t> starts;
    const size_t maxOcc = std::clamp<size_t>(options.maxOccurrencesPerEvent, 1, 256);
    const int clampedOffset = std::clamp(options.localUtcOffsetSec, -kMaxUtcOffsetSeconds, kMaxUtcOffsetSeconds);

    const int64_t winStart = options.windowStartUtcSec > 0 ? options.windowStartUtcSec : baseStartUtcSec;
    int64_t defaultWinEnd = winStart;
    if (!checkedAddInt64(winStart, 14LL * 86400, defaultWinEnd)) {
        defaultWinEnd = std::numeric_limits<int64_t>::max();
    }
    const int64_t winEnd = options.windowEndUtcSec > 0 ? options.windowEndUtcSec : defaultWinEnd;
    const int64_t effectiveEnd = rule.hasUntil ? std::min(winEnd, rule.untilUtcSec) : winEnd;
    if (effectiveEnd < baseStartUtcSec || effectiveEnd < winStart) return starts;

    int64_t localBase = 0;
    if (!checkedAddInt64(baseStartUtcSec, clampedOffset, localBase)) return starts;
    const int64_t baseDay = localBase >= 0 ? (localBase / 86400) : ((localBase - 86399) / 86400);
    const int64_t timeOfDay = localBase - baseDay * 86400;

    if (rule.freq == "DAILY") {
        const int64_t stepSec = static_cast<int64_t>(rule.interval) * 86400;
        int64_t occIdx = 0;
        if (winStart > baseStartUtcSec && rule.count == 0) {
            int64_t span = 0;
            if (!checkedAddInt64(winStart, -baseStartUtcSec, span)) return starts;
            occIdx = span / stepSec;
            int64_t advance = 0;
            int64_t checkCur = 0;
            if (!checkedMulInt64(occIdx, stepSec, advance) || !checkedAddInt64(baseStartUtcSec, advance, checkCur)) {
                return starts;
            }
            if (checkCur < winStart) ++occIdx;
        }
        int generatedCount = 0;
        for (int iter = 0; iter < 4096 && starts.size() < maxOcc; ++iter, ++occIdx) {
            if (rule.count > 0 && occIdx >= rule.count) break;
            int64_t advance = 0;
            int64_t cur = 0;
            if (!checkedMulInt64(occIdx, stepSec, advance) || !checkedAddInt64(baseStartUtcSec, advance, cur)) {
                break;
            }
            if (cur > effectiveEnd) break;
            ++generatedCount;
            if (cur >= winStart) {
                starts.push_back(cur);
            }
            if (rule.count > 0 && generatedCount >= rule.count) break;
        }
        return starts;
    }

    // WEEKLY
    std::array<bool, 7> days = rule.byDay;
    if (!rule.hasByDay) {
        days.fill(false);
        days[static_cast<size_t>(weekdayFromDays(baseDay))] = true;
    }

    // Align week anchor to Sunday of baseDay's week
    const int64_t baseWeekSunday = baseDay - weekdayFromDays(baseDay);
    int64_t weekIndex = 0;
    if (winStart > baseStartUtcSec && rule.count == 0) {
        int64_t winLocal = 0;
        if (!checkedAddInt64(winStart, clampedOffset, winLocal)) return starts;
        const int64_t winDay = winLocal >= 0 ? (winLocal / 86400) : ((winLocal - 86399) / 86400);
        const int64_t deltaWeeks = (winDay - baseWeekSunday) / (7LL * rule.interval);
        if (deltaWeeks > 0) weekIndex = deltaWeeks;
    }

    int totalCount = 0;
    for (int iter = 0; iter < 1024 && starts.size() < maxOcc; ++iter, ++weekIndex) {
        int64_t weekOffsetDays = 0;
        int64_t weekSun = 0;
        int64_t weekSunSec = 0;
        int64_t weekStartUtc = 0;
        if (!checkedMulInt64(weekIndex, 7LL * rule.interval, weekOffsetDays) ||
            !checkedAddInt64(baseWeekSunday, weekOffsetDays, weekSun) || !checkedMulInt64(weekSun, 86400, weekSunSec) ||
            !checkedAddInt64(weekSunSec, -clampedOffset, weekStartUtc)) {
            break;
        }
        int64_t endPlusDay = effectiveEnd;
        if (!checkedAddInt64(effectiveEnd, 86400, endPlusDay)) {
            endPlusDay = std::numeric_limits<int64_t>::max();
        }
        if (weekStartUtc > endPlusDay) break;

        for (int dow = 0; dow < 7; ++dow) {
            if (!days[static_cast<size_t>(dow)]) continue;
            int64_t candDay = 0;
            int64_t candDaySec = 0;
            int64_t candLocalSec = 0;
            int64_t candUtc = 0;
            if (!checkedAddInt64(weekSun, dow, candDay) || !checkedMulInt64(candDay, 86400, candDaySec) ||
                !checkedAddInt64(candDaySec, timeOfDay, candLocalSec) ||
                !checkedAddInt64(candLocalSec, -clampedOffset, candUtc)) {
                return starts;
            }
            if (candUtc < baseStartUtcSec) continue;
            if (candUtc > effectiveEnd) return starts;
            ++totalCount;
            if (rule.count > 0 && totalCount > rule.count) return starts;
            if (candUtc >= winStart) {
                starts.push_back(candUtc);
                if (starts.size() >= maxOcc) return starts;
            }
        }
    }
    return starts;
}

// ---------- Lossless JSON helpers (shared via json_util.h) ----------

using island::json_util::appendJsonString;
using JsonScan = island::json_util::JsonCursor;

bool parseCalendarSourceObject(JsonScan& sc, CalendarSource& out) {
    if (!sc.consume('{')) return false;
    sc.skipWs();
    if (sc.consume('}')) return true;
    while (sc.pos < sc.src.size()) {
        std::string key;
        if (!sc.parseString(key)) return false;
        if (!sc.consume(':')) return false;
        if (key == "id") {
            if (!sc.parseString(out.id)) return false;
        } else if (key == "name") {
            if (!sc.parseString(out.name)) return false;
        } else if (key == "type") {
            std::string t;
            if (!sc.parseString(t)) return false;
            out.type = sourceTypeFromString(t);
        } else if (key == "url") {
            if (!sc.parseString(out.url)) return false;
        } else if (key == "enabled") {
            if (!sc.parseBool(out.enabled)) return false;
        } else if (key == "colorHex") {
            if (!sc.parseString(out.colorHex)) return false;
        } else if (key == "refreshIntervalMinutes") {
            int64_t v = 30;
            if (!sc.parseInt64(v)) return false;
            out.refreshIntervalMinutes = static_cast<int>(v);
        } else if (key == "username") {
            if (!sc.parseString(out.username)) return false;
        } else if (key == "credentialRef") {
            if (!sc.parseString(out.credentialRef)) return false;
        } else if (key == "lastSyncTime") {
            if (!sc.parseInt64(out.lastSyncTime)) return false;
        } else if (key == "lastError") {
            if (!sc.parseString(out.lastError)) return false;
        } else if (key == "eventCount") {
            int64_t v = 0;
            if (!sc.parseInt64(v)) return false;
            out.eventCount = v > 0 ? static_cast<uint32_t>(v) : 0u;
        } else if (key == "todoCount") {
            int64_t v = 0;
            if (!sc.parseInt64(v)) return false;
            out.todoCount = v > 0 ? static_cast<uint32_t>(v) : 0u;
        } else {
            if (!sc.skipValue()) return false;
        }
        if (sc.consume('}')) break;
        if (!sc.consume(',')) return false;
    }
    out.clamp();
    return true;
}

bool parseCalendarConfigObject(JsonScan& sc, CalendarSyncConfig& cfg) {
    if (!sc.consume('{')) return false;
    sc.skipWs();
    if (sc.consume('}')) return true;
    while (sc.pos < sc.src.size()) {
        std::string key;
        if (!sc.parseString(key)) return false;
        if (!sc.consume(':')) return false;
        if (key == "enabled") {
            if (!sc.parseBool(cfg.enabled)) return false;
        } else if (key == "reminderLeadMinutes") {
            int64_t v = 10;
            if (!sc.parseInt64(v)) return false;
            cfg.reminderLeadMinutes = static_cast<int>(v);
        } else if (key == "syncIntervalMinutes") {
            int64_t v = 30;
            if (!sc.parseInt64(v)) return false;
            cfg.syncIntervalMinutes = static_cast<int>(v);
        } else if (key == "todayOnly") {
            if (!sc.parseBool(cfg.todayOnly)) return false;
        } else if (key == "showTodos") {
            if (!sc.parseBool(cfg.showTodos)) return false;
        } else if (key == "oneClickJoinEnabled") {
            if (!sc.parseBool(cfg.oneClickJoinEnabled)) return false;
        } else if (key == "sources") {
            if (!sc.consume('[')) return false;
            cfg.sources.clear();
            sc.skipWs();
            if (!sc.consume(']')) {
                while (sc.pos < sc.src.size()) {
                    CalendarSource s;
                    if (!parseCalendarSourceObject(sc, s)) return false;
                    const bool hasCreds = !s.username.empty() || !s.credentialRef.empty();
                    const bool credsRequireHttps = !hasCreds || s.type == SourceType::LocalIcsFile ||
                                                   (s.url.size() > 8 && asciiLower(s.url.substr(0, 8)) == "https://");
                    if (!s.id.empty() && credsRequireHttps && isValidSourceUrl(s.type, s.url)) {
                        cfg.sources.push_back(std::move(s));
                    }
                    if (sc.consume(']')) break;
                    if (!sc.consume(',')) return false;
                }
            }
        } else {
            if (!sc.skipValue()) return false;
        }
        if (sc.consume('}')) break;
        if (!sc.consume(',')) return false;
    }
    cfg.clamp();
    return true;
}

std::string serializeCalendarConfigJson(const CalendarSyncConfig& rawCfg) {
    CalendarSyncConfig cfg = rawCfg;
    cfg.clamp();
    std::string out;
    out.reserve(512);
    out += "{\n";
    out += "    \"enabled\": ";
    out += cfg.enabled ? "true" : "false";
    out += ",\n    \"reminderLeadMinutes\": " + std::to_string(cfg.reminderLeadMinutes);
    out += ",\n    \"syncIntervalMinutes\": " + std::to_string(cfg.syncIntervalMinutes);
    out += ",\n    \"todayOnly\": ";
    out += cfg.todayOnly ? "true" : "false";
    out += ",\n    \"showTodos\": ";
    out += cfg.showTodos ? "true" : "false";
    out += ",\n    \"oneClickJoinEnabled\": ";
    out += cfg.oneClickJoinEnabled ? "true" : "false";
    out += ",\n    \"sources\": [";
    for (size_t i = 0; i < cfg.sources.size(); ++i) {
        const auto& s = cfg.sources[i];
        if (i > 0) out += ",";
        out += "\n      {\n        \"id\": ";
        appendJsonString(out, s.id);
        out += ",\n        \"name\": ";
        appendJsonString(out, s.name);
        out += ",\n        \"type\": ";
        appendJsonString(out, sourceTypeToString(s.type));
        out += ",\n        \"url\": ";
        appendJsonString(out, s.url);
        out += ",\n        \"enabled\": ";
        out += s.enabled ? "true" : "false";
        out += ",\n        \"colorHex\": ";
        appendJsonString(out, s.colorHex);
        out += ",\n        \"refreshIntervalMinutes\": " + std::to_string(s.refreshIntervalMinutes);
        if (!s.username.empty()) {
            out += ",\n        \"username\": ";
            appendJsonString(out, s.username);
        }
        if (!s.credentialRef.empty()) {
            out += ",\n        \"credentialRef\": ";
            appendJsonString(out, s.credentialRef);
        }
        out += "\n      }";
    }
    if (!cfg.sources.empty()) out += "\n    ";
    out += "]\n  }";
    return out;
}

bool parseCanonicalIpv4(std::string_view host, std::array<uint8_t, 4>& out) noexcept {
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (pos >= host.size()) return false;
        const size_t dot = host.find('.', pos);
        if (part < 3 && dot == std::string_view::npos) return false;
        if (part == 3 && dot != std::string_view::npos) return false;
        const std::string_view seg = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (seg.empty() || seg.size() > 3) return false;
        if (seg.size() > 1 && seg[0] == '0') return false;
        int val = 0;
        for (unsigned char c : seg) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        if (val > 255) return false;
        out[static_cast<size_t>(part)] = static_cast<uint8_t>(val);
        pos = (dot == std::string_view::npos) ? host.size() : dot + 1;
    }
    return true;
}

bool isBlockedIpv4(const std::array<uint8_t, 4>& ip) noexcept {
    const uint8_t a = ip[0];
    const uint8_t b = ip[1];
    const uint8_t c = ip[2];
    if (a == 0) return true;                                   // 0.0.0.0/8 unspecified
    if (a == 10) return true;                                  // 10.0.0.0/8 RFC 1918 private
    if (a == 100 && (b & 0xC0u) == 64u) return true;           // 100.64.0.0/10 CGNAT
    if (a == 127) return true;                                 // 127.0.0.0/8 loopback
    if (a == 169 && b == 254) return true;                     // 169.254.0.0/16 link-local / cloud metadata
    if (a == 172 && b >= 16 && b <= 31) return true;           // 172.16.0.0/12 RFC 1918 private
    if (a == 192 && b == 0 && (c == 0 || c == 2)) return true; // 192.0.0.0/24, 192.0.2.0/24 TEST-NET-1
    if (a == 192 && b == 168) return true;                     // 192.168.0.0/16 RFC 1918 private
    if (a == 198 && (b == 18 || b == 19)) return true;         // 198.18.0.0/15 benchmarking
    if (a == 198 && b == 51 && c == 100) return true;          // 198.51.100.0/24 TEST-NET-2
    if (a == 203 && b == 0 && c == 113) return true;           // 203.0.113.0/24 TEST-NET-3
    if (a >= 224) return true;                                 // 224.0.0.0/4 multicast & 240.0.0.0/4 reserved
    return false;
}

bool isAllNumericHostLabels(std::string_view host) noexcept {
    if (host.empty()) return false;
    size_t pos = 0;
    while (pos < host.size()) {
        const size_t dot = host.find('.', pos);
        const std::string_view seg = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (seg.empty()) return true;
        if (seg.size() >= 2 && seg[0] == '0' && (seg[1] == 'x' || seg[1] == 'X')) {
            if (seg.size() == 2) return true;
            for (size_t i = 2; i < seg.size(); ++i) {
                if (!std::isxdigit(static_cast<unsigned char>(seg[i]))) return false;
            }
        } else {
            for (unsigned char c : seg) {
                if (c < '0' || c > '9') return false;
            }
        }
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return true;
}

bool parseIpv6Bytes(std::string_view raw, std::array<uint8_t, 16>& out) noexcept {
    out.fill(0);
    // Reject zone identifiers (e.g. fe80::1%25eth0) in URLs as non-public
    if (raw.empty() || raw.size() > 64 || raw.contains('%')) return false;

    const size_t doubleColon = raw.find("::");
    if (doubleColon != std::string_view::npos && doubleColon + 2 <= raw.size() &&
        std::string_view(raw).substr(doubleColon + 2).contains("::")) {
        return false; // at most one "::"
    }

    auto parseSide = [](std::string_view side, std::array<uint16_t, 8>& groups, size_t& count,
                        bool allowTrailingIpv4) -> bool {
        count = 0;
        if (side.empty()) return true;
        size_t pos = 0;
        while (pos < side.size()) {
            const size_t colon = side.find(':', pos);
            const std::string_view tok =
                (colon == std::string_view::npos) ? side.substr(pos) : side.substr(pos, colon - pos);
            if (tok.empty()) return false;
            if (allowTrailingIpv4 && colon == std::string_view::npos && tok.contains('.')) {
                std::array<uint8_t, 4> v4{};
                if (!parseCanonicalIpv4(tok, v4) || count + 2 > 8) return false;
                groups[count++] = static_cast<uint16_t>((static_cast<uint16_t>(v4[0]) << 8) | v4[1]);
                groups[count++] = static_cast<uint16_t>((static_cast<uint16_t>(v4[2]) << 8) | v4[3]);
                return true;
            }
            if (tok.size() > 4 || count >= 8) return false;
            uint16_t val = 0;
            for (unsigned char c : tok) {
                val = static_cast<uint16_t>(val << 4);
                if (c >= '0' && c <= '9') {
                    val |= static_cast<uint16_t>(c - '0');
                } else if (c >= 'a' && c <= 'f') {
                    val |= static_cast<uint16_t>(c - 'a' + 10);
                } else if (c >= 'A' && c <= 'F') {
                    val |= static_cast<uint16_t>(c - 'A' + 10);
                } else {
                    return false;
                }
            }
            groups[count++] = val;
            if (colon == std::string_view::npos) break;
            pos = colon + 1;
            if (pos == side.size()) return false; // trailing ':'
        }
        return true;
    };

    std::array<uint16_t, 8> left{};
    std::array<uint16_t, 8> right{};
    size_t leftCount = 0;
    size_t rightCount = 0;

    if (doubleColon == std::string_view::npos) {
        if (!parseSide(raw, left, leftCount, true) || leftCount != 8) return false;
    } else {
        const std::string_view leftPart = raw.substr(0, doubleColon);
        const std::string_view rightPart = raw.substr(doubleColon + 2);
        if (!parseSide(leftPart, left, leftCount, false)) return false;
        if (!parseSide(rightPart, right, rightCount, true)) return false;
        if (leftCount + rightCount > 7) return false;
    }

    std::array<uint16_t, 8> full{};
    for (size_t i = 0; i < leftCount; ++i) {
        full[i] = left[i];
    }
    const size_t rightStart = 8 - rightCount;
    for (size_t i = 0; i < rightCount; ++i) {
        full[rightStart + i] = right[i];
    }
    for (size_t i = 0; i < 8; ++i) {
        out[i * 2] = static_cast<uint8_t>((full[i] >> 8) & 0xFFu);
        out[i * 2 + 1] = static_cast<uint8_t>(full[i] & 0xFFu);
    }
    return true;
}

bool isBlockedIpv6(const std::array<uint8_t, 16>& b) noexcept {
    // :: (unspecified) and ::1 (loopback)
    bool first15Zero = true;
    for (size_t i = 0; i < 15; ++i) {
        if (b[i] != 0) {
            first15Zero = false;
            break;
        }
    }
    if (first15Zero && (b[15] == 0 || b[15] == 1)) return true;

    // fe80::/10 (link-local) and fec0::/10 (site-local)
    if (b[0] == 0xFE && (b[1] & 0xC0u) == 0x80u) return true;
    if (b[0] == 0xFE && (b[1] & 0xC0u) == 0xC0u) return true;

    // fc00::/7 (unique local: fc00::/8 and fd00::/8)
    if ((b[0] & 0xFEu) == 0xFCu) return true;

    // ff00::/8 (multicast)
    if (b[0] == 0xFFu) return true;

    // ::ffff:0:0/96 (IPv4-mapped IPv6)
    bool isV4Mapped = true;
    for (size_t i = 0; i < 10; ++i) {
        if (b[i] != 0) {
            isV4Mapped = false;
            break;
        }
    }
    if (isV4Mapped && b[10] == 0xFF && b[11] == 0xFF) {
        const std::array<uint8_t, 4> mapped{b[12], b[13], b[14], b[15]};
        if (isBlockedIpv4(mapped)) return true;
    }

    // ::a.b.c.d (IPv4-compatible IPv6)
    bool isV4Compat = true;
    for (size_t i = 0; i < 12; ++i) {
        if (b[i] != 0) {
            isV4Compat = false;
            break;
        }
    }
    if (isV4Compat) {
        const std::array<uint8_t, 4> compat{b[12], b[13], b[14], b[15]};
        if (isBlockedIpv4(compat)) return true;
    }

    // 2002::/16 (6to4)
    if (b[0] == 0x20 && b[1] == 0x02) {
        const std::array<uint8_t, 4> embedded{b[2], b[3], b[4], b[5]};
        if (isBlockedIpv4(embedded)) return true;
    }

    // 64:ff9b::/96 (NAT64 well-known prefix, RFC 6052)
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xFF && b[3] == 0x9B) {
        bool midZero = true;
        for (size_t i = 4; i < 12; ++i) {
            if (b[i] != 0) {
                midZero = false;
                break;
            }
        }
        if (midZero) {
            const std::array<uint8_t, 4> embedded{b[12], b[13], b[14], b[15]};
            if (isBlockedIpv4(embedded)) return true;
        }
    }

    return false;
}

bool isBlockedSsrfHost(std::string_view rawHost, bool isIpv6Bracketed) noexcept {
    std::string host = asciiLower(rawHost);
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    if (host.empty() || host.size() > 253) return true;

    if (isIpv6Bracketed) {
        std::array<uint8_t, 16> v6{};
        if (!parseIpv6Bytes(host, v6)) return true;
        return isBlockedIpv6(v6);
    }

    if (host.front() == '.') return true;
    bool prevDot = false;
    for (char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) return true;
        if (c == '.') {
            if (prevDot) return true; // empty label (e.g. a..b)
            prevDot = true;
        } else {
            prevDot = false;
        }
    }

    if (host == "localhost" || host.ends_with(".localhost") || host == "local" || host.ends_with(".local") ||
        host == "internal" || host.ends_with(".internal") || host == "metadata.google.internal" ||
        host == "metadata.goog" || host == "instance-data") {
        return true;
    }

    std::array<uint8_t, 4> v4{};
    if (parseCanonicalIpv4(host, v4)) {
        return isBlockedIpv4(v4);
    }

    // Reject non-canonical numeric/hex/octal IPv4 obfuscations (e.g. 2130706433, 0x7f000001, 0177.0.0.1, 127.1)
    if (isAllNumericHostLabels(host)) {
        return true;
    }

    return false;
}

bool isValidPortDigits(std::string_view portStr) noexcept {
    if (portStr.empty() || portStr.size() > 5) return false;
    auto portOpt = parseDigits(portStr);
    return portOpt.has_value() && *portOpt >= 1 && *portOpt <= 65535;
}

bool isHttpsUrl(std::string_view url) noexcept {
    return url.size() > 8 && asciiLower(url.substr(0, 8)) == "https://";
}

bool isValidCalendarSource(const CalendarSource& source) noexcept {
    if (!isValidSourceUrl(source.type, source.url)) return false;
    if (source.type != SourceType::LocalIcsFile && (!source.username.empty() || !source.credentialRef.empty())) {
        if (!isHttpsUrl(source.url)) return false;
    }
    return true;
}

} // namespace

// ---------- Struct Methods ----------

void CalendarSource::clamp() noexcept {
    refreshIntervalMinutes = std::clamp(refreshIntervalMinutes, kMinSyncIntervalMinutes, kMaxSyncIntervalMinutes);
    colorHex = normalizeHexColor(colorHex, "#2563EB");
    if (name.size() > 128) name.resize(128);
    if (id.size() > 128) id.resize(128);
    if (username.size() > 128) username.resize(128);
    if (credentialRef.size() > 128) credentialRef.resize(128);
    lastError = redactSensitiveText(lastError);
    if (lastError.size() > 256) lastError.resize(256);
}

void CalendarSyncConfig::clamp() noexcept {
    reminderLeadMinutes = std::clamp(reminderLeadMinutes, kMinReminderLeadMinutes, kMaxReminderLeadMinutes);
    syncIntervalMinutes = std::clamp(syncIntervalMinutes, kMinSyncIntervalMinutes, kMaxSyncIntervalMinutes);
    if (sources.size() > kMaxSources) sources.resize(kMaxSources);
    for (auto& s : sources) {
        s.clamp();
    }
}

// ---------- Helpers ----------

std::string_view sourceTypeToString(SourceType type) noexcept {
    switch (type) {
    case SourceType::IcsUrl:
        return "IcsUrl";
    case SourceType::LocalIcsFile:
        return "LocalIcsFile";
    case SourceType::CalDav:
        return "CalDav";
    }
    return "IcsUrl";
}

SourceType sourceTypeFromString(std::string_view text) noexcept {
    const std::string lower = asciiLower(trimCopy(text));
    if (lower == "localicsfile" || lower == "local" || lower == "file") return SourceType::LocalIcsFile;
    if (lower == "caldav") return SourceType::CalDav;
    return SourceType::IcsUrl;
}

std::string normalizeHexColor(std::string_view raw, std::string_view fallback) {
    std::string s = trimCopy(raw);
    if (s.size() == 7 && s[0] == '#') {
        bool ok = true;
        for (size_t i = 1; i < 7; ++i) {
            if (!std::isxdigit(static_cast<unsigned char>(s[i]))) {
                ok = false;
                break;
            }
        }
        if (ok) return asciiUpper(s);
    }
    return std::string(fallback);
}

bool isValidSourceUrl(SourceType type, std::string_view rawUrl) noexcept {
    if (rawUrl.empty() || rawUrl.size() > 2048 || hasControlChars(rawUrl)) return false;

    if (type == SourceType::IcsUrl || type == SourceType::CalDav) {
        // Strictly require public https:// (reject http://, file://, ftp://, data://, etc.)
        if (rawUrl.size() <= 8 || asciiLower(rawUrl.substr(0, 8)) != "https://") {
            return false;
        }
        constexpr size_t prefixLen = 8;

        for (char c : rawUrl) {
            if (c == ' ' || c == '\t' || c == '\\' || c == '"' || c == '\'' || c == '<' || c == '>') return false;
        }
        const std::string_view rest = rawUrl.substr(prefixLen);
        const size_t authEnd = rest.find_first_of("/?#");
        const std::string_view authority = (authEnd == std::string_view::npos) ? rest : rest.substr(0, authEnd);
        // Reject empty authority or embedded userinfo (user:pass@host)
        if (authority.empty() || authority.contains('@') || authority.contains('\\')) return false;

        const std::string_view hostPort = authority;
        std::string_view host;
        bool isIpv6Bracketed = false;
        if (hostPort.front() == '[') {
            const size_t closeBracket = hostPort.find(']');
            if (closeBracket == std::string_view::npos) return false;
            host = hostPort.substr(1, closeBracket - 1);
            isIpv6Bracketed = true;
            if (closeBracket + 1 < hostPort.size()) {
                if (hostPort[closeBracket + 1] != ':') return false;
                if (!isValidPortDigits(hostPort.substr(closeBracket + 2))) return false;
            }
        } else {
            if (hostPort.contains('[') || hostPort.contains(']')) {
                return false;
            }
            if (auto colon = hostPort.find(':'); colon != std::string_view::npos) {
                if (colon + 1 <= hostPort.size() && std::string_view(hostPort).substr(colon + 1).contains(':'))
                    return false;
                if (!isValidPortDigits(hostPort.substr(colon + 1))) return false;
                host = hostPort.substr(0, colon);
            } else {
                host = hostPort;
            }
        }

        if (host.empty()) return false;
        return !isBlockedSsrfHost(host, isIpv6Bracketed);
    }

    // LocalIcsFile: must end with .ics (case-insensitive), no URL scheme, no UNC/device path, no ".." traversal.
    if (rawUrl.size() < 5) return false;
    const std::string lowerTail = asciiLower(rawUrl.substr(rawUrl.size() - 4));
    if (lowerTail != ".ics") return false;
    if (rawUrl.contains("://")) return false;
    if (rawUrl.starts_with("\\\\") || rawUrl.starts_with("//") || rawUrl.starts_with("\\\\?\\")) return false;

    // Reject illegal colon positions (only allow Windows drive letter at index 1, e.g. C:\...)
    for (size_t i = 0; i < rawUrl.size(); ++i) {
        if (rawUrl[i] == ':') {
            if (i != 1 || !std::isalpha(static_cast<unsigned char>(rawUrl[0]))) return false;
        }
    }

    // Check every path segment for ".." traversal
    size_t segStart = 0;
    for (size_t i = 0; i <= rawUrl.size(); ++i) {
        if (i == rawUrl.size() || rawUrl[i] == '/' || rawUrl[i] == '\\') {
            const std::string_view seg = rawUrl.substr(segStart, i - segStart);
            if (seg == "..") return false;
            segStart = i + 1;
        }
    }
    return true;
}

bool isSafeMeetingUrl(std::string_view url) noexcept {
    if (url.size() <= 8 || url.size() > 2048 || hasControlChars(url)) return false;
    if (asciiLower(url.substr(0, 8)) != "https://") return false;
    for (char c : url) {
        if (c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '<' || c == '>') return false;
    }
    const std::string_view rest = url.substr(8);
    const size_t slash = rest.find('/');
    const std::string_view authority = (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    if (authority.empty() || authority.contains('@')) return false;
    return authority.contains('.');
}

std::optional<MeetingLinkInfo> extractMeetingLink(std::string_view text) {
    if (text.empty()) return std::nullopt;

    auto detectPlatform = [](std::string_view url) -> std::string {
        const std::string lower = asciiLower(url);
        if (!lower.starts_with("https://")) return {};
        const size_t slash = lower.find('/', 8);
        const std::string_view host = (slash == std::string_view::npos) ? std::string_view(lower).substr(8)
                                                                        : std::string_view(lower).substr(8, slash - 8);
        auto hostMatches = [&](std::string_view domain) {
            return host == domain || (host.size() > domain.size() && host.ends_with(domain) &&
                                      host[host.size() - domain.size() - 1] == '.');
        };
        if (hostMatches("zoom.us") || hostMatches("zoom.com.cn")) return "Zoom";
        if (hostMatches("teams.microsoft.com") || hostMatches("teams.live.com")) return "Teams";
        if (hostMatches("meeting.tencent.com") || hostMatches("voovmeeting.com")) return "腾讯会议";
        if (hostMatches("vc.feishu.cn") || hostMatches("meetings.feishu.cn") || hostMatches("vc.larksuite.com"))
            return "飞书会议";
        if (hostMatches("meeting.dingtalk.com") || hostMatches("alimeeting.com")) return "钉钉会议";
        if (hostMatches("meet.google.com")) return "Google Meet";
        return {};
    };

    size_t pos = 0;
    while (pos < text.size()) {
        // Case-insensitive search for "https://"
        size_t found = std::string_view::npos;
        for (size_t i = pos; i + 8 <= text.size(); ++i) {
            if ((text[i] == 'h' || text[i] == 'H') && asciiLower(text.substr(i, 8)) == "https://") {
                found = i;
                break;
            }
        }
        if (found == std::string_view::npos) break;

        size_t end = found + 8;
        while (end < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[end]);
            if (c <= 0x20 || c == '"' || c == '\'' || c == '<' || c == '>' || c == ')' || c == ']' || c == '}') break;
            ++end;
        }
        std::string candidate(text.substr(found, end - found));
        while (!candidate.empty() && (candidate.back() == '.' || candidate.back() == ',' || candidate.back() == ';')) {
            candidate.pop_back();
        }
        if (isSafeMeetingUrl(candidate)) {
            std::string platform = detectPlatform(candidate);
            if (!platform.empty()) {
                return MeetingLinkInfo{std::move(candidate), std::move(platform)};
            }
        }
        pos = end;
    }
    return std::nullopt;
}

std::string redactSensitiveText(std::string_view text) {
    if (text.empty()) return {};
    std::string out(text);
    // Redact basic auth in URLs: https://user:pass@host -> https://***@host
    size_t pos = 0;
    while ((pos = out.find("://", pos)) != std::string::npos) {
        size_t start = pos + 3;
        size_t slash = out.find('/', start);
        size_t at = out.find('@', start);
        if (at != std::string::npos && (slash == std::string::npos || at < slash)) {
            out.replace(start, at - start, "***");
            pos = start + 4;
        } else {
            pos = start;
        }
    }
    // Redact password= / passwd= / token= / secret= / authorization: fragments
    const std::array<std::string_view, 5> keys{"password=", "passwd=", "token=", "secret=", "authorization:"};
    std::string lower = asciiLower(out);
    for (auto key : keys) {
        size_t p = 0;
        while ((p = lower.find(key, p)) != std::string::npos) {
            size_t valStart = p + key.size();
            if (key == "authorization:") {
                while (valStart < out.size() && (out[valStart] == ' ' || out[valStart] == '\t'))
                    ++valStart;
                size_t valEnd = valStart;
                while (valEnd < out.size() && out[valEnd] != '\r' && out[valEnd] != '\n' && out[valEnd] != ';') {
                    ++valEnd;
                }
                out.replace(valStart, valEnd - valStart, "***");
            } else {
                size_t valEnd = valStart;
                while (valEnd < out.size() && out[valEnd] != '&' && out[valEnd] != ' ' && out[valEnd] != '\r' &&
                       out[valEnd] != '\n' && out[valEnd] != ';') {
                    ++valEnd;
                }
                out.replace(valStart, valEnd - valStart, "***");
            }
            lower = asciiLower(out);
            p = valStart + 3;
        }
    }
    return out;
}

std::string formatCountdownMmSs(int64_t seconds) {
    if (seconds < 0) seconds = 0;
    const int64_t mins = seconds / 60;
    const int64_t secs = seconds % 60;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld", static_cast<long long>(mins), static_cast<long long>(secs));
    return std::string(buf);
}

std::string formatLocalHm(int64_t utcSec, int localUtcOffsetSec) {
    const int64_t localSec = utcSec + localUtcOffsetSec;
    int64_t modDay = localSec % 86400;
    if (modDay < 0) modDay += 86400;
    const int hh = static_cast<int>(modDay / 3600);
    const int mm = static_cast<int>((modDay % 3600) / 60);
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
    return std::string(buf);
}

// ---------- Local File Fetch Adapter ----------

FetchResult LocalFileCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes) {
    FetchResult res;
    if (source.type != SourceType::LocalIcsFile) {
        res.error = "本地文件适配器仅支持 LocalIcsFile 订阅源";
        return res;
    }
    if (!isValidSourceUrl(source.type, source.url)) {
        res.error = "非法的本地 .ics 文件路径";
        return res;
    }

    const size_t limit = std::min(maxBytes, kMaxFetchResponseBytes);
    const std::u8string u8Path(reinterpret_cast<const char8_t*>(source.url.data()), source.url.size());
    const std::filesystem::path filePath(u8Path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(filePath, ec) || ec) {
        res.error = "本地 .ics 文件不存在或不可读";
        return res;
    }
    const auto sz = std::filesystem::file_size(filePath, ec);
    if (ec || sz > limit) {
        res.error = "本地 .ics 文件超过大小上限 (4 MiB)";
        return res;
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        res.error = "无法打开本地 .ics 文件";
        return res;
    }
    res.body.reserve(static_cast<size_t>(sz));
    char buf[8192];
    while (ifs) {
        ifs.read(buf, sizeof(buf));
        const auto got = static_cast<size_t>(ifs.gcount());
        if (got == 0) break;
        if (res.body.size() + got > limit) {
            res.body.clear();
            res.error = "本地 .ics 文件超过大小上限 (4 MiB)";
            return res;
        }
        res.body.append(buf, got);
    }
    res.ok = true;
    return res;
}

// ---------- CalDAV XML Extraction & RFC 5545 ICS Parser ----------

namespace {

std::string unescapeXmlEntities(std::string_view input, size_t maxBytes) {
    std::string out;
    out.reserve(std::min(input.size(), maxBytes));
    size_t i = 0;
    while (i < input.size() && out.size() < maxBytes) {
        if (input[i] == '&') {
            const size_t semi = input.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                const std::string_view ent = input.substr(i + 1, semi - i - 1);
                if (ent == "amp") {
                    out.push_back('&');
                    i = semi + 1;
                    continue;
                }
                if (ent == "lt") {
                    out.push_back('<');
                    i = semi + 1;
                    continue;
                }
                if (ent == "gt") {
                    out.push_back('>');
                    i = semi + 1;
                    continue;
                }
                if (ent == "quot") {
                    out.push_back('"');
                    i = semi + 1;
                    continue;
                }
                if (ent == "apos") {
                    out.push_back('\'');
                    i = semi + 1;
                    continue;
                }
                if (ent.size() >= 2 && ent[0] == '#') {
                    uint32_t code = 0;
                    bool valid = true;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        if (ent.size() <= 2) valid = false;
                        for (size_t k = 2; k < ent.size() && valid; ++k) {
                            unsigned char ch = static_cast<unsigned char>(ent[k]);
                            code <<= 4;
                            if (ch >= '0' && ch <= '9')
                                code |= static_cast<uint32_t>(ch - '0');
                            else if (ch >= 'a' && ch <= 'f')
                                code |= static_cast<uint32_t>(ch - 'a' + 10);
                            else if (ch >= 'A' && ch <= 'F')
                                code |= static_cast<uint32_t>(ch - 'A' + 10);
                            else
                                valid = false;
                            if (code > 0x10FFFFu) valid = false;
                        }
                    } else {
                        for (size_t k = 1; k < ent.size() && valid; ++k) {
                            unsigned char ch = static_cast<unsigned char>(ent[k]);
                            if (ch < '0' || ch > '9') {
                                valid = false;
                            } else {
                                code = code * 10u + static_cast<uint32_t>(ch - '0');
                                if (code > 0x10FFFFu) valid = false;
                            }
                        }
                    }
                    if (valid && code > 0 && code <= 0x7Fu) {
                        out.push_back(static_cast<char>(code));
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        if (input[i] != '\0') out.push_back(input[i]);
        ++i;
    }
    return out;
}

std::string xmlLocalTagNameLower(std::string_view fullName) {
    if (const size_t colon = fullName.rfind(':'); colon != std::string_view::npos) {
        fullName = fullName.substr(colon + 1);
    }
    return asciiLower(fullName);
}

bool looksLikeXmlDocument(std::string_view text) noexcept {
    while (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
           static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }
    size_t i = 0;
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) {
        ++i;
    }
    return i < text.size() && text[i] == '<';
}

// Safely extracts <calendar-data> / <ns:calendar-data> ICS payloads from a CalDAV XML response.
// Immune to XXE / DOCTYPE entity expansion, deeply nested tags, unclosed tags, and empty/self-closing nodes.
std::vector<std::string> extractCalDavXmlCalendars(std::string_view xmlText) {
    std::vector<std::string> calendars;
    if (xmlText.size() > kMaxFetchResponseBytes) {
        xmlText = xmlText.substr(0, kMaxFetchResponseBytes);
    }
    while (xmlText.size() >= 3 && static_cast<unsigned char>(xmlText[0]) == 0xEF &&
           static_cast<unsigned char>(xmlText[1]) == 0xBB && static_cast<unsigned char>(xmlText[2]) == 0xBF) {
        xmlText.remove_prefix(3);
    }

    size_t pos = 0;
    size_t totalExtractedBytes = 0;
    while (pos < xmlText.size() && calendars.size() < kMaxCalDavXmlBlocks &&
           totalExtractedBytes < kMaxFetchResponseBytes) {
        const size_t lt = xmlText.find('<', pos);
        if (lt == std::string_view::npos) break;
        pos = lt;

        if (xmlText.substr(pos).starts_with("<!--")) {
            const size_t endComment = xmlText.find("-->", pos + 4);
            if (endComment == std::string_view::npos) break;
            pos = endComment + 3;
            continue;
        }
        if (xmlText.substr(pos).starts_with("<![CDATA[")) {
            const size_t endCdata = xmlText.find("]]>", pos + 9);
            if (endCdata == std::string_view::npos) break;
            pos = endCdata + 3;
            continue;
        }
        if (xmlText.substr(pos).starts_with("<?")) {
            const size_t endPi = xmlText.find("?>", pos + 2);
            if (endPi == std::string_view::npos) break;
            pos = endPi + 2;
            continue;
        }
        if (xmlText.substr(pos).starts_with("<!")) {
            // Skip DOCTYPE / ENTITY / declarations without expanding anything
            size_t scan = pos + 2;
            int bracketDepth = 0;
            while (scan < xmlText.size()) {
                if (xmlText[scan] == '[') {
                    ++bracketDepth;
                } else if (xmlText[scan] == ']' && bracketDepth > 0) {
                    --bracketDepth;
                } else if (xmlText[scan] == '>' && bracketDepth == 0) {
                    break;
                }
                ++scan;
            }
            if (scan >= xmlText.size()) break;
            pos = scan + 1;
            continue;
        }
        if (pos + 1 < xmlText.size() && xmlText[pos + 1] == '/') {
            const size_t gt = xmlText.find('>', pos + 2);
            if (gt == std::string_view::npos) break;
            pos = gt + 1;
            continue;
        }

        // Parse opening tag name and find matching '>' respecting quoted attribute values
        size_t nameStart = pos + 1;
        size_t nameEnd = nameStart;
        while (nameEnd < xmlText.size() && xmlText[nameEnd] != ' ' && xmlText[nameEnd] != '\t' &&
               xmlText[nameEnd] != '\r' && xmlText[nameEnd] != '\n' && xmlText[nameEnd] != '/' &&
               xmlText[nameEnd] != '>') {
            ++nameEnd;
        }
        const std::string_view rawTagName = xmlText.substr(nameStart, nameEnd - nameStart);
        size_t tagClose = nameEnd;
        char quoteChar = '\0';
        while (tagClose < xmlText.size()) {
            const char ch = xmlText[tagClose];
            if (quoteChar != '\0') {
                if (ch == quoteChar) quoteChar = '\0';
            } else {
                if (ch == '"' || ch == '\'') {
                    quoteChar = ch;
                } else if (ch == '>') {
                    break;
                }
            }
            ++tagClose;
        }
        if (tagClose >= xmlText.size()) break; // malformed unclosed tag

        bool selfClosing = false;
        size_t back = tagClose;
        while (back > nameEnd && (xmlText[back - 1] == ' ' || xmlText[back - 1] == '\t' || xmlText[back - 1] == '\r' ||
                                  xmlText[back - 1] == '\n')) {
            --back;
        }
        if (back > nameEnd && xmlText[back - 1] == '/') selfClosing = true;

        pos = tagClose + 1;
        if (selfClosing || xmlLocalTagNameLower(rawTagName) != "calendar-data") {
            continue;
        }

        // Collect content until matching </...calendar-data>
        const size_t budget = kMaxFetchResponseBytes - totalExtractedBytes;
        std::string payload;
        bool closed = false;
        while (pos < xmlText.size()) {
            const size_t nextLt = xmlText.find('<', pos);
            if (nextLt == std::string_view::npos) {
                pos = xmlText.size();
                break;
            }
            if (nextLt > pos && payload.size() < budget) {
                const std::string seg = unescapeXmlEntities(xmlText.substr(pos, nextLt - pos), budget - payload.size());
                payload.append(seg);
            }
            if (xmlText.substr(nextLt).starts_with("<![CDATA[")) {
                const size_t endCdata = xmlText.find("]]>", nextLt + 9);
                if (endCdata == std::string_view::npos) {
                    pos = xmlText.size();
                    break;
                }
                const std::string_view cdata = xmlText.substr(nextLt + 9, endCdata - (nextLt + 9));
                for (char ch : cdata) {
                    if (payload.size() >= budget) break;
                    if (ch != '\0') payload.push_back(ch);
                }
                pos = endCdata + 3;
                continue;
            }
            if (xmlText.substr(nextLt).starts_with("<!--")) {
                const size_t endComment = xmlText.find("-->", nextLt + 4);
                if (endComment == std::string_view::npos) {
                    pos = xmlText.size();
                    break;
                }
                pos = endComment + 3;
                continue;
            }
            if (nextLt + 1 < xmlText.size() && xmlText[nextLt + 1] == '/') {
                const size_t closeGt = xmlText.find('>', nextLt + 2);
                if (closeGt == std::string_view::npos) {
                    pos = xmlText.size();
                    break;
                }
                const std::string closeName = trimCopy(xmlText.substr(nextLt + 2, closeGt - (nextLt + 2)));
                pos = closeGt + 1;
                if (xmlLocalTagNameLower(closeName) == "calendar-data") {
                    closed = true;
                    break;
                }
                continue;
            }
            // Unexpected nested tag inside calendar-data: skip to its '>'
            const size_t innerGt = xmlText.find('>', nextLt + 1);
            if (innerGt == std::string_view::npos) {
                pos = xmlText.size();
                break;
            }
            pos = innerGt + 1;
        }

        if (closed && !payload.empty()) {
            totalExtractedBytes += payload.size();
            calendars.push_back(std::move(payload));
        }
    }
    return calendars;
}

void parseSingleIcsDocument(std::string_view icsText, const IcsParseOptions& options, IcsParseResult& result) {
    const auto lines = unfoldIcsLines(icsText);

    enum class ComponentKind { Other, VCalendar, VEvent, VTodo, VAlarm, VTimezone };
    auto kindFromName = [](std::string_view upperName) -> ComponentKind {
        if (upperName == "VCALENDAR") return ComponentKind::VCalendar;
        if (upperName == "VEVENT") return ComponentKind::VEvent;
        if (upperName == "VTODO") return ComponentKind::VTodo;
        if (upperName == "VALARM") return ComponentKind::VAlarm;
        if (upperName == "VTIMEZONE") return ComponentKind::VTimezone;
        return ComponentKind::Other;
    };

    struct RawAlarm {
        std::string action;
        std::optional<int64_t> relativeTriggerSec;
        std::optional<int64_t> absoluteTriggerUtcSec;
        bool relatedEnd = false;
        std::optional<int64_t> repeatDurationSec;
        int repeatCount = 0;
    };

    struct RawEvent {
        std::string uid;
        std::string summary;
        std::string description;
        std::string location;
        std::string status = "CONFIRMED";
        std::string url;
        std::string conference;
        std::string rrule;
        std::optional<ParsedDateTime> dtStart;
        std::optional<ParsedDateTime> dtEnd;
        std::optional<int64_t> durationSec;
        std::optional<int64_t> earliestAlarmTriggerUtcSec;
    };

    struct RawTodo {
        std::string uid;
        std::string summary;
        std::string description;
        std::string status = "NEEDS-ACTION";
        std::optional<ParsedDateTime> due;
        bool hasCompletedProp = false;
        int priority = 0;
    };

    std::vector<ComponentKind> stack;
    stack.reserve(8);
    size_t overflowDepth = 0;
    bool inEvent = false;
    bool inTodo = false;
    bool inAlarm = false;

    RawEvent curEvent;
    RawTodo curTodo;
    RawAlarm curAlarm;
    uint64_t autoUidSeq = 1;

    auto finalizeAlarmIntoEvent = [&]() {
        if (!inEvent || !curEvent.dtStart.has_value()) return;
        std::optional<int64_t> triggerUtc;
        if (curAlarm.absoluteTriggerUtcSec.has_value()) {
            triggerUtc = *curAlarm.absoluteTriggerUtcSec;
        } else if (curAlarm.relativeTriggerSec.has_value()) {
            int64_t anchorUtc = curEvent.dtStart->utcSec;
            if (curAlarm.relatedEnd) {
                if (curEvent.dtEnd.has_value() && curEvent.dtEnd->utcSec >= curEvent.dtStart->utcSec) {
                    anchorUtc = curEvent.dtEnd->utcSec;
                } else if (curEvent.durationSec.has_value() && *curEvent.durationSec > 0) {
                    int64_t endCand = 0;
                    if (checkedAddInt64(curEvent.dtStart->utcSec, *curEvent.durationSec, endCand)) {
                        anchorUtc = endCand;
                    }
                }
            }
            int64_t computed = 0;
            if (checkedAddInt64(anchorUtc, *curAlarm.relativeTriggerSec, computed) && computed >= 0) {
                triggerUtc = computed;
            }
        }
        if (triggerUtc.has_value()) {
            if (!curEvent.earliestAlarmTriggerUtcSec.has_value() ||
                *triggerUtc < *curEvent.earliestAlarmTriggerUtcSec) {
                curEvent.earliestAlarmTriggerUtcSec = *triggerUtc;
            }
        }
    };

    auto finalizeEvent = [&]() {
        if (!inEvent) return;
        inEvent = false;
        if (result.events.size() >= kMaxParsedEvents) return;
        if (asciiUpper(curEvent.status) == "CANCELLED" || !curEvent.dtStart.has_value()) {
            return;
        }
        if (curEvent.uid.empty()) {
            curEvent.uid = "event-" + std::to_string(autoUidSeq++);
        }

        int64_t durationSec = 3600;
        if (curEvent.dtEnd.has_value() && curEvent.dtEnd->utcSec >= curEvent.dtStart->utcSec) {
            const int64_t diff = curEvent.dtEnd->utcSec - curEvent.dtStart->utcSec;
            durationSec = std::min(diff, kMaxDurationSeconds);
        } else if (curEvent.durationSec.has_value() && *curEvent.durationSec > 0) {
            durationSec = std::min(*curEvent.durationSec, kMaxDurationSeconds);
        } else if (curEvent.dtStart->allDay) {
            durationSec = 86400;
        }

        // Extract meeting link across URL / CONFERENCE / LOCATION / DESCRIPTION
        std::optional<MeetingLinkInfo> link;
        for (const auto* candidate : {&curEvent.conference, &curEvent.url, &curEvent.location, &curEvent.description}) {
            if (!candidate->empty()) {
                link = extractMeetingLink(*candidate);
                if (link) break;
            }
        }

        std::vector<int64_t> starts;
        if (!curEvent.rrule.empty()) {
            if (auto rr = parseRRule(curEvent.rrule, options.localUtcOffsetSec)) {
                starts = expandRecurrenceStarts(curEvent.dtStart->utcSec, *rr, options);
            }
        }
        if (starts.empty()) {
            starts.push_back(curEvent.dtStart->utcSec);
        }

        for (int64_t st : starts) {
            if (result.events.size() >= kMaxParsedEvents) break;
            int64_t endUtc = st;
            if (!checkedAddInt64(st, durationSec, endUtc)) {
                endUtc = std::numeric_limits<int64_t>::max();
            }
            CalendarEvent ev;
            ev.uid = curEvent.uid;
            ev.occurrenceId = curEvent.uid + "@" + std::to_string(st);
            ev.summary = curEvent.summary.empty() ? "未命名日程" : curEvent.summary;
            ev.description = curEvent.description;
            ev.location = curEvent.location;
            ev.status = asciiUpper(curEvent.status);
            ev.startUtcSec = st;
            ev.endUtcSec = endUtc;
            ev.allDay = curEvent.dtStart->allDay;
            if (link) {
                ev.meetingUrl = link->url;
                ev.meetingPlatform = link->platform;
            }
            result.events.push_back(std::move(ev));
        }
    };

    auto finalizeTodo = [&]() {
        if (!inTodo) return;
        inTodo = false;
        if (result.todos.size() >= kMaxParsedTodos) return;
        const std::string stUpper = asciiUpper(curTodo.status);
        if (stUpper == "CANCELLED") return;
        if (curTodo.uid.empty()) {
            curTodo.uid = "todo-" + std::to_string(autoUidSeq++);
        }
        CalendarTodo td;
        td.uid = curTodo.uid;
        td.summary = curTodo.summary.empty() ? "未命名待办" : curTodo.summary;
        td.description = curTodo.description;
        td.status = stUpper;
        td.completed = (stUpper == "COMPLETED") || curTodo.hasCompletedProp;
        td.priority = curTodo.priority;
        if (curTodo.due.has_value()) {
            td.hasDue = true;
            td.dueUtcSec = curTodo.due->utcSec;
        }
        result.todos.push_back(std::move(td));
    };

    for (const auto& line : lines) {
        if (line.empty()) continue;
        auto parsed = parseContentLine(line);
        if (!parsed) continue;

        if (parsed->name == "BEGIN") {
            const ComponentKind kind = kindFromName(asciiUpper(trimCopy(parsed->value)));
            if (overflowDepth > 0 || stack.size() >= kMaxComponentNestingDepth) {
                ++overflowDepth;
                continue;
            }
            const ComponentKind parent = stack.empty() ? ComponentKind::Other : stack.back();
            stack.push_back(kind);
            if (kind == ComponentKind::VEvent && !inEvent && !inTodo && !inAlarm) {
                inEvent = true;
                curEvent = RawEvent{};
            } else if (kind == ComponentKind::VTodo && !inEvent && !inTodo && !inAlarm) {
                inTodo = true;
                curTodo = RawTodo{};
            } else if (kind == ComponentKind::VAlarm && !inAlarm &&
                       (parent == ComponentKind::VEvent || parent == ComponentKind::VTodo)) {
                inAlarm = true;
                curAlarm = RawAlarm{};
            }
            continue;
        }

        if (parsed->name == "END") {
            if (overflowDepth > 0) {
                --overflowDepth;
                continue;
            }
            if (stack.empty()) continue;
            const ComponentKind kind = kindFromName(asciiUpper(trimCopy(parsed->value)));
            if (stack.back() == kind) {
                stack.pop_back();
                if (kind == ComponentKind::VAlarm && inAlarm) {
                    finalizeAlarmIntoEvent();
                    inAlarm = false;
                } else if (kind == ComponentKind::VEvent && inEvent) {
                    finalizeEvent();
                } else if (kind == ComponentKind::VTodo && inTodo) {
                    finalizeTodo();
                }
            } else if (kind == ComponentKind::VEvent || kind == ComponentKind::VTodo) {
                // Recover gracefully if a nested component (e.g. truncated VALARM) was left unclosed
                auto it = std::find(stack.rbegin(), stack.rend(), kind);
                if (it != stack.rend()) {
                    const size_t targetSize = static_cast<size_t>(std::distance(it, stack.rend()) - 1);
                    while (stack.size() > targetSize) {
                        const ComponentKind popped = stack.back();
                        stack.pop_back();
                        if (popped == ComponentKind::VAlarm && inAlarm) {
                            finalizeAlarmIntoEvent();
                            inAlarm = false;
                        } else if (popped == ComponentKind::VEvent && inEvent) {
                            finalizeEvent();
                        } else if (popped == ComponentKind::VTodo && inTodo) {
                            finalizeTodo();
                        }
                    }
                }
            }
            continue;
        }

        if (overflowDepth > 0 || stack.empty()) continue;
        const ComponentKind top = stack.back();

        if (top == ComponentKind::VAlarm && inAlarm) {
            if (parsed->name == "ACTION") {
                curAlarm.action = asciiUpper(trimCopy(parsed->value));
            } else if (parsed->name == "TRIGGER") {
                bool isDateTime = false;
                if (auto it = parsed->params.find("VALUE");
                    it != parsed->params.end() && asciiUpper(it->second) == "DATE-TIME") {
                    isDateTime = true;
                }
                if (auto it = parsed->params.find("RELATED");
                    it != parsed->params.end() && asciiUpper(it->second) == "END") {
                    curAlarm.relatedEnd = true;
                } else {
                    curAlarm.relatedEnd = false;
                }
                if (isDateTime) {
                    if (auto dt = parseIcsDateTime(parsed->value, parsed->params, options.localUtcOffsetSec)) {
                        curAlarm.absoluteTriggerUtcSec = dt->utcSec;
                        curAlarm.relativeTriggerSec.reset();
                    }
                } else {
                    if (auto dur = parseIcsDurationSeconds(parsed->value)) {
                        curAlarm.relativeTriggerSec = *dur;
                        curAlarm.absoluteTriggerUtcSec.reset();
                    }
                }
            } else if (parsed->name == "DURATION") {
                if (auto dur = parseIcsDurationSeconds(parsed->value); dur && *dur > 0) {
                    curAlarm.repeatDurationSec = *dur;
                }
            } else if (parsed->name == "REPEAT") {
                if (auto rep = parseDigits(trimCopy(parsed->value))) {
                    curAlarm.repeatCount = std::clamp(*rep, 0, 1000);
                }
            }
        } else if (top == ComponentKind::VEvent && inEvent) {
            if (parsed->name == "UID") {
                curEvent.uid = trimCopy(parsed->value);
            } else if (parsed->name == "SUMMARY") {
                curEvent.summary = unescapeIcsText(parsed->value);
            } else if (parsed->name == "DESCRIPTION") {
                curEvent.description = unescapeIcsText(parsed->value);
            } else if (parsed->name == "LOCATION") {
                curEvent.location = unescapeIcsText(parsed->value);
            } else if (parsed->name == "STATUS") {
                curEvent.status = trimCopy(parsed->value);
            } else if (parsed->name == "URL") {
                curEvent.url = trimCopy(parsed->value);
            } else if (parsed->name == "CONFERENCE" || parsed->name == "X-GOOGLE-CONFERENCE") {
                curEvent.conference = trimCopy(parsed->value);
            } else if (parsed->name == "RRULE") {
                curEvent.rrule = trimCopy(parsed->value);
            } else if (parsed->name == "DTSTART") {
                curEvent.dtStart = parseIcsDateTime(parsed->value, parsed->params, options.localUtcOffsetSec);
            } else if (parsed->name == "DTEND") {
                curEvent.dtEnd = parseIcsDateTime(parsed->value, parsed->params, options.localUtcOffsetSec);
            } else if (parsed->name == "DURATION") {
                if (auto dur = parseIcsDurationSeconds(parsed->value); dur && *dur > 0) {
                    curEvent.durationSec = *dur;
                }
            }
        } else if (top == ComponentKind::VTodo && inTodo) {
            if (parsed->name == "UID") {
                curTodo.uid = trimCopy(parsed->value);
            } else if (parsed->name == "SUMMARY") {
                curTodo.summary = unescapeIcsText(parsed->value);
            } else if (parsed->name == "DESCRIPTION") {
                curTodo.description = unescapeIcsText(parsed->value);
            } else if (parsed->name == "STATUS") {
                curTodo.status = trimCopy(parsed->value);
            } else if (parsed->name == "DUE") {
                curTodo.due = parseIcsDateTime(parsed->value, parsed->params, options.localUtcOffsetSec);
            } else if (parsed->name == "COMPLETED") {
                curTodo.hasCompletedProp = !trimCopy(parsed->value).empty();
            } else if (parsed->name == "PRIORITY") {
                if (auto p = parseDigits(trimCopy(parsed->value))) {
                    curTodo.priority = std::clamp(*p, 0, 9);
                }
            }
        }
    }
}

} // namespace

IcsParseResult parseIcsContent(std::string_view icsText, const IcsParseOptions& options) {
    IcsParseResult result;
    if (icsText.empty()) return result;

    if (looksLikeXmlDocument(icsText)) {
        const auto calendars = extractCalDavXmlCalendars(icsText);
        for (const auto& cal : calendars) {
            if (result.events.size() >= kMaxParsedEvents && result.todos.size() >= kMaxParsedTodos) break;
            parseSingleIcsDocument(cal, options, result);
        }
        return result;
    }

    parseSingleIcsDocument(icsText, options, result);
    return result;
}

// ---------- Lossless settings.json Persistence ----------

bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, CalendarSyncConfig& outConfig) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(settingsPath, ec) || ec) return false;

    std::ifstream ifs(settingsPath, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string content = oss.str();
    if (content.empty()) return false;

    JsonScan sc{content, 0};
    if (!sc.consume('{')) return false;
    sc.skipWs();
    if (sc.consume('}')) return false;

    while (sc.pos < sc.src.size()) {
        std::string key;
        if (!sc.parseString(key)) return false;
        if (!sc.consume(':')) return false;
        if (key == "CalendarSync") {
            CalendarSyncConfig parsed = outConfig;
            if (!parseCalendarConfigObject(sc, parsed)) return false;
            outConfig = std::move(parsed);
            return true;
        }
        if (!sc.skipValue()) return false;
        if (sc.consume('}')) break;
        if (!sc.consume(',')) return false;
    }
    return false;
}

bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath, const CalendarSyncConfig& config) {
    std::error_code existsEc;
    const bool fileExists = std::filesystem::exists(settingsPath, existsEc);
    if (existsEc) return false;

    std::string content;
    if (fileExists) {
        std::ifstream ifs(settingsPath, std::ios::binary);
        if (!ifs) return false;
        std::ostringstream oss;
        oss << ifs.rdbuf();
        content = oss.str();
        if (content.empty()) return false;
    }

    const std::string serialized = serializeCalendarConfigJson(config);
    std::string updated;

    if (!fileExists) {
        updated = "{\n  \"CalendarSync\": " + serialized + "\n}\n";
    } else {
        JsonScan sc{content, 0};
        if (!sc.consume('{')) return false;
        sc.skipWs();
        bool found = false;
        size_t valStart = 0;
        size_t valEnd = 0;
        size_t closingBracePos = std::string::npos;
        bool hasAnyKey = false;

        if (sc.pos < sc.src.size() && sc.src[sc.pos] == '}') {
            closingBracePos = sc.pos;
        } else {
            while (sc.pos < sc.src.size()) {
                std::string key;
                if (!sc.parseString(key)) return false;
                if (!sc.consume(':')) return false;
                hasAnyKey = true;
                sc.skipWs();
                const size_t vs = sc.pos;
                if (!sc.skipValue()) return false;
                const size_t ve = sc.pos;
                if (key == "CalendarSync") {
                    found = true;
                    valStart = vs;
                    valEnd = ve;
                }
                sc.skipWs();
                if (sc.pos < sc.src.size() && sc.src[sc.pos] == '}') {
                    closingBracePos = sc.pos;
                    break;
                }
                if (!sc.consume(',')) return false;
            }
        }

        if (found) {
            updated.reserve(content.size() + serialized.size());
            updated.append(content, 0, valStart);
            updated.append(serialized);
            updated.append(content, valEnd, content.size() - valEnd);
        } else if (closingBracePos != std::string::npos) {
            updated.reserve(content.size() + serialized.size() + 32);
            updated.append(content, 0, closingBracePos);
            while (!updated.empty() && (updated.back() == ' ' || updated.back() == '\t' || updated.back() == '\r' ||
                                        updated.back() == '\n')) {
                updated.pop_back();
            }
            if (hasAnyKey) {
                updated += ",\n  \"CalendarSync\": " + serialized + "\n";
            } else {
                updated += "\n  \"CalendarSync\": " + serialized + "\n";
            }
            updated.append(content, closingBracePos, content.size() - closingBracePos);
        } else {
            return false;
        }
    }

    std::error_code ec;
    if (settingsPath.has_parent_path()) {
        std::filesystem::create_directories(settingsPath.parent_path(), ec);
    }
    const std::filesystem::path tmpPath = settingsPath.string() + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(updated.data(), static_cast<std::streamsize>(updated.size()));
        if (!ofs.good()) return false;
    }
    std::filesystem::rename(tmpPath, settingsPath, ec);
    if (ec) {
        std::filesystem::remove(settingsPath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, settingsPath, ec);
        if (ec) return false;
    }
    return true;
}

// ---------- CalendarSyncEngine ----------

CalendarSyncEngine::CalendarSyncEngine() : adapter_(std::make_shared<LocalFileCalendarFetchAdapter>()) {}

CalendarSyncEngine::CalendarSyncEngine(std::shared_ptr<ICalendarFetchAdapter> adapter)
    : adapter_(adapter ? std::move(adapter) : std::make_shared<LocalFileCalendarFetchAdapter>()) {}

void CalendarSyncEngine::setFetchAdapter(std::shared_ptr<ICalendarFetchAdapter> adapter) {
    adapter_ = adapter ? std::move(adapter) : std::make_shared<LocalFileCalendarFetchAdapter>();
}

void CalendarSyncEngine::setConfig(const CalendarSyncConfig& config) {
    CalendarSyncConfig next = config;
    next.clamp();
    // Filter out invalid sources and preserve runtime sync metrics for unchanged sources
    std::unordered_map<std::string, CalendarSource> prevById;
    for (const auto& s : config_.sources) {
        prevById[s.id] = s;
    }
    std::vector<CalendarSource> validSources;
    validSources.reserve(next.sources.size());
    std::unordered_set<std::string> activeIds;
    for (auto& s : next.sources) {
        if (!isValidCalendarSource(s)) continue;
        if (s.id.empty()) {
            s.id = "cal-" + std::to_string(nextAutoId_++);
        }
        if (s.name.empty()) {
            s.name = s.id;
        }
        if (auto it = prevById.find(s.id);
            it != prevById.end() && it->second.url == s.url && it->second.type == s.type) {
            if (s.lastSyncTime == 0) s.lastSyncTime = it->second.lastSyncTime;
            if (s.lastError.empty()) s.lastError = it->second.lastError;
            if (s.eventCount == 0) s.eventCount = it->second.eventCount;
            if (s.todoCount == 0) s.todoCount = it->second.todoCount;
        }
        activeIds.insert(s.id);
        validSources.push_back(std::move(s));
    }
    next.sources = std::move(validSources);

    // Prune caches and validators for removed or changed sources
    for (auto it = cacheBySource_.begin(); it != cacheBySource_.end();) {
        if (!activeIds.contains(it->first)) {
            it = cacheBySource_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = validatorsBySource_.begin(); it != validatorsBySource_.end();) {
        auto srcIt = std::find_if(next.sources.begin(), next.sources.end(),
                                  [&](const CalendarSource& s) { return s.id == it->first; });
        if (srcIt == next.sources.end()) {
            it = validatorsBySource_.erase(it);
        } else if (auto prevIt = prevById.find(it->first);
                   prevIt != prevById.end() &&
                   (prevIt->second.url != srcIt->url || prevIt->second.type != srcIt->type)) {
            it = validatorsBySource_.erase(it);
        } else {
            ++it;
        }
    }

    config_ = std::move(next);
    ++revision_;
}

bool CalendarSyncEngine::addOrUpdateSource(CalendarSource source, std::string* outError) {
    source.clamp();
    if (!isValidCalendarSource(source)) {
        if (outError) *outError = "无效的订阅源 URL 或本地 .ics 路径";
        return false;
    }
    if (source.id.empty()) {
        source.id = "cal-" + std::to_string(nextAutoId_++);
    }
    if (source.name.empty()) {
        source.name = source.id;
    }

    for (auto& existing : config_.sources) {
        if (existing.id == source.id) {
            if (existing.url != source.url || existing.type != source.type) {
                validatorsBySource_.erase(existing.id);
            }
            existing.name = source.name;
            existing.type = source.type;
            existing.url = source.url;
            existing.enabled = source.enabled;
            existing.colorHex = source.colorHex;
            existing.refreshIntervalMinutes = source.refreshIntervalMinutes;
            existing.username = source.username;
            existing.credentialRef = source.credentialRef;
            ++revision_;
            return true;
        }
    }

    if (config_.sources.size() >= kMaxSources) {
        if (outError) *outError = "日历订阅源数量已达上限";
        return false;
    }
    config_.sources.push_back(std::move(source));
    ++revision_;
    return true;
}

bool CalendarSyncEngine::removeSource(std::string_view sourceId) {
    const size_t before = config_.sources.size();
    std::erase_if(config_.sources, [&](const CalendarSource& s) { return s.id == sourceId; });
    cacheBySource_.erase(std::string(sourceId));
    validatorsBySource_.erase(std::string(sourceId));
    if (config_.sources.size() != before) {
        ++revision_;
        return true;
    }
    return false;
}

bool CalendarSyncEngine::setSourceEnabled(std::string_view sourceId, bool enabled) {
    for (auto& s : config_.sources) {
        if (s.id == sourceId) {
            if (s.enabled != enabled) {
                s.enabled = enabled;
                ++revision_;
            }
            return true;
        }
    }
    return false;
}

bool CalendarSyncEngine::shouldSync(int64_t nowUtcSec) const noexcept {
    if (!config_.enabled || syncing_) return false;
    bool hasEnabled = false;
    for (const auto& s : config_.sources) {
        if (s.enabled) {
            hasEnabled = true;
            break;
        }
    }
    if (!hasEnabled) return false;
    if (lastGlobalSyncTime_ <= 0) return true;
    const int64_t intervalSec = static_cast<int64_t>(config_.syncIntervalMinutes) * 60;
    return (nowUtcSec - lastGlobalSyncTime_) >= intervalSec;
}

std::optional<std::string> resolveAndValidateRedirectUrl(SourceType type, std::string_view currentUrl,
                                                         std::string_view locationHeader) {
    if (type == SourceType::LocalIcsFile) return std::nullopt;
    std::string loc = trimCopy(locationHeader);
    if (loc.empty() || loc.size() > 2048) return std::nullopt;
    for (unsigned char c : loc) {
        if (c < 0x20 || c == 0x7F || c == ' ' || c == '\\' || c == '"' || c == '\'' || c == '<' || c == '>') {
            return std::nullopt;
        }
    }
    if (const size_t hashPos = loc.find('#'); hashPos != std::string::npos) {
        loc.resize(hashPos);
    }
    if (loc.empty()) return std::nullopt;

    if (!isHttpsUrl(currentUrl)) return std::nullopt;
    const size_t curSchemeEnd = currentUrl.find("://");
    if (curSchemeEnd == std::string_view::npos) return std::nullopt;
    const std::string curScheme = asciiLower(currentUrl.substr(0, curSchemeEnd));
    if (curScheme != "https") return std::nullopt;

    const std::string_view curRest = currentUrl.substr(curSchemeEnd + 3);
    const size_t curPathPos = curRest.find_first_of("/?#");
    const std::string_view curAuthority =
        (curPathPos == std::string_view::npos) ? curRest : curRest.substr(0, curPathPos);
    if (curAuthority.empty() || curAuthority.contains('@')) return std::nullopt;
    const std::string origin = curScheme + "://" + std::string(curAuthority);

    std::string resolved;
    const std::string locLower = asciiLower(loc);
    if (locLower.starts_with("https://")) {
        resolved = std::move(loc);
    } else if (loc.starts_with("//")) {
        resolved = curScheme + ":" + loc;
    } else if (loc.front() == '/') {
        resolved = origin + loc;
    } else if (loc.find("://") != std::string::npos || loc.find(':') < loc.find_first_of("/?#")) {
        // Explicit non-HTTPS scheme such as http:, file:, javascript:, ftp:, data:
        return std::nullopt;
    } else if (loc.front() == '?') {
        std::string_view basePath = "/";
        if (curPathPos != std::string_view::npos && curRest[curPathPos] == '/') {
            const std::string_view pathAndMore = curRest.substr(curPathPos);
            const size_t qPos = pathAndMore.find_first_of("?#");
            basePath = (qPos == std::string_view::npos) ? pathAndMore : pathAndMore.substr(0, qPos);
        }
        resolved = origin + std::string(basePath) + loc;
    } else {
        std::string baseDir = "/";
        if (curPathPos != std::string_view::npos && curRest[curPathPos] == '/') {
            const std::string_view pathAndMore = curRest.substr(curPathPos);
            const size_t qPos = pathAndMore.find_first_of("?#");
            const std::string_view purePath =
                (qPos == std::string_view::npos) ? pathAndMore : pathAndMore.substr(0, qPos);
            const size_t lastSlash = purePath.rfind('/');
            if (lastSlash != std::string_view::npos) {
                baseDir = std::string(purePath.substr(0, lastSlash + 1));
            }
        }
        resolved = origin + baseDir + loc;
    }

    if (!isHttpsUrl(resolved)) {
        return std::nullopt;
    }
    if (!isValidSourceUrl(type, resolved)) {
        return std::nullopt;
    }
    return resolved;
}

std::vector<CalendarSyncEngine::SourceFetchPayload>
fetchAndParseSourcesConcurrent(const std::vector<CalendarSource>& sources,
                               const std::unordered_map<std::string, FetchCacheValidators>& validatorsBySource,
                               ICalendarFetchAdapter& adapter, int64_t nowUtcSec, int localUtcOffsetSec,
                               size_t maxConcurrency, std::stop_token stopToken) {
    std::vector<CalendarSyncEngine::SourceFetchPayload> results(sources.size());
    if (sources.empty() || stopToken.stop_requested()) return results;

    IcsParseOptions parseOpts;
    parseOpts.localUtcOffsetSec = localUtcOffsetSec;
    parseOpts.windowStartUtcSec = nowUtcSec - 12 * 3600;
    parseOpts.windowEndUtcSec = nowUtcSec + 48 * 3600;
    parseOpts.maxOccurrencesPerEvent = 64;

    auto processIndex = [&](size_t idx) {
        if (stopToken.stop_requested()) return;
        const auto& s = sources[idx];
        CalendarSyncEngine::SourceFetchPayload p;
        p.sourceId = s.id;
        FetchCacheValidators validators{};
        if (auto it = validatorsBySource.find(s.id); it != validatorsBySource.end()) {
            validators = it->second;
        }
        FetchResult fetched = adapter.fetch(s, kMaxFetchResponseBytes, validators, stopToken);
        if (stopToken.stop_requested()) return;
        p.ok = fetched.ok;
        p.notModified = fetched.notModified;
        p.etag = std::move(fetched.etag);
        p.lastModified = std::move(fetched.lastModified);
        p.error = redactSensitiveText(fetched.error);
        if (p.ok && !p.notModified) {
            auto parsed = parseIcsContent(fetched.body, parseOpts);
            if (stopToken.stop_requested()) return;
            for (auto& ev : parsed.events) {
                ev.sourceId = s.id;
                ev.sourceName = s.name;
                ev.colorHex = s.colorHex;
            }
            for (auto& td : parsed.todos) {
                td.sourceId = s.id;
                td.sourceName = s.name;
            }
            p.parsed = std::move(parsed);
            p.hasParsed = true;
        }
        results[idx] = std::move(p);
    };

    const size_t clampedConcurrency = std::max<size_t>(1, std::min(maxConcurrency, sources.size()));
    if (clampedConcurrency == 1) {
        for (size_t i = 0; i < sources.size(); ++i) {
            if (stopToken.stop_requested()) break;
            processIndex(i);
        }
        return results;
    }

    std::atomic<size_t> nextIndex{0};
    std::vector<std::jthread> workers;
    workers.reserve(clampedConcurrency);
    for (size_t w = 0; w < clampedConcurrency; ++w) {
        workers.emplace_back([&]() {
            try {
                for (;;) {
                    if (stopToken.stop_requested()) break;
                    const size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
                    if (idx >= sources.size()) break;
                    processIndex(idx);
                }
            } catch (...) {}
        });
    }
    workers.clear(); // join all workers before returning
    return results;
}

std::unordered_map<std::string, FetchCacheValidators> CalendarSyncEngine::cacheValidatorsSnapshot() const {
    return validatorsBySource_;
}

size_t CalendarSyncEngine::syncNow(int64_t nowUtcSec, int localUtcOffsetSec) {
    if (!adapter_) return 0;
    std::vector<CalendarSource> enabledSources;
    enabledSources.reserve(config_.sources.size());
    for (const auto& s : config_.sources) {
        if (s.enabled) enabledSources.push_back(s);
    }
    auto payloads = fetchAndParseSourcesConcurrent(enabledSources, validatorsBySource_, *adapter_, nowUtcSec,
                                                   localUtcOffsetSec, kMaxConcurrentFetches);
    return applyFetchedPayloads(std::move(payloads), nowUtcSec, localUtcOffsetSec);
}

size_t CalendarSyncEngine::applyFetchedPayloads(const std::vector<SourceFetchPayload>& payloads, int64_t nowUtcSec,
                                                int localUtcOffsetSec) {
    auto copy = payloads;
    return applyFetchedPayloads(std::move(copy), nowUtcSec, localUtcOffsetSec);
}

size_t CalendarSyncEngine::applyFetchedPayloads(std::vector<SourceFetchPayload>&& payloads, int64_t nowUtcSec,
                                                int localUtcOffsetSec) {
    size_t okCount = 0;
    for (auto& p : payloads) {
        auto it = std::find_if(config_.sources.begin(), config_.sources.end(),
                               [&](const CalendarSource& s) { return s.id == p.sourceId; });
        if (it == config_.sources.end()) continue;
        if (!p.ok) {
            it->lastError = redactSensitiveText(p.error.empty() ? "同步失败" : p.error);
            if (it->lastError.size() > 256) it->lastError.resize(256);
            continue;
        }
        if (!p.etag.empty() || !p.lastModified.empty()) {
            auto& val = validatorsBySource_[it->id];
            if (!p.etag.empty()) val.etag = std::move(p.etag);
            if (!p.lastModified.empty()) val.lastModified = std::move(p.lastModified);
        }
        if (p.notModified) {
            it->lastSyncTime = nowUtcSec;
            it->lastError.clear();
            ++okCount;
            continue;
        }
        if (p.hasParsed) {
            for (auto& ev : p.parsed.events) {
                ev.sourceId = it->id;
                ev.sourceName = it->name;
                ev.colorHex = it->colorHex;
            }
            for (auto& td : p.parsed.todos) {
                td.sourceId = it->id;
                td.sourceName = it->name;
            }
            it->lastSyncTime = nowUtcSec;
            it->lastError.clear();
            it->eventCount = static_cast<uint32_t>(p.parsed.events.size());
            it->todoCount = static_cast<uint32_t>(p.parsed.todos.size());
            cacheBySource_[it->id] = SourceCache{std::move(p.parsed.events), std::move(p.parsed.todos)};
            ++okCount;
            continue;
        }
        if (ingestSourceIcs(it->id, p.icsBody, nowUtcSec, localUtcOffsetSec)) {
            ++okCount;
        }
    }
    lastGlobalSyncTime_ = nowUtcSec;
    syncing_ = false;
    ++revision_;
    return okCount;
}

bool CalendarSyncEngine::ingestSourceIcs(std::string_view sourceId, std::string_view icsText, int64_t nowUtcSec,
                                         int localUtcOffsetSec) {
    auto it = std::find_if(config_.sources.begin(), config_.sources.end(),
                           [&](const CalendarSource& s) { return s.id == sourceId; });
    if (it == config_.sources.end()) return false;

    IcsParseOptions opts;
    opts.localUtcOffsetSec = localUtcOffsetSec;
    opts.windowStartUtcSec = nowUtcSec - 12 * 3600;
    opts.windowEndUtcSec = nowUtcSec + 48 * 3600;
    opts.maxOccurrencesPerEvent = 64;

    auto parsed = parseIcsContent(icsText, opts);
    for (auto& ev : parsed.events) {
        ev.sourceId = it->id;
        ev.sourceName = it->name;
        ev.colorHex = it->colorHex;
    }
    for (auto& td : parsed.todos) {
        td.sourceId = it->id;
        td.sourceName = it->name;
    }

    it->lastSyncTime = nowUtcSec;
    it->lastError.clear();
    it->eventCount = static_cast<uint32_t>(parsed.events.size());
    it->todoCount = static_cast<uint32_t>(parsed.todos.size());

    cacheBySource_[it->id] = SourceCache{std::move(parsed.events), std::move(parsed.todos)};
    lastGlobalSyncTime_ = std::max(lastGlobalSyncTime_, nowUtcSec);
    ++revision_;
    return true;
}

bool CalendarSyncEngine::dismissReminder(std::string_view eventKey, int64_t snoozeSeconds, int64_t nowUtcSec) {
    if (eventKey.empty()) return false;
    const int64_t until = (snoozeSeconds > 0 && nowUtcSec > 0) ? (nowUtcSec + snoozeSeconds) : 0;
    snoozedUntilByKey_[std::string(eventKey)] = until;
    ++revision_;
    return true;
}

bool CalendarSyncEngine::toggleTodoCompleted(std::string_view todoUid, bool completed) {
    if (todoUid.empty()) return false;
    const std::string key(todoUid);
    if (completed) {
        locallyCompletedTodos_.insert(key);
    } else {
        locallyCompletedTodos_.erase(key);
    }
    ++revision_;
    return true;
}

bool CalendarSyncEngine::isReminderSuppressed(const CalendarEvent& ev, int64_t nowUtcSec) const noexcept {
    auto checkKey = [&](const std::string& key) -> bool {
        if (auto it = snoozedUntilByKey_.find(key); it != snoozedUntilByKey_.end()) {
            if (it->second == 0) return true; // dismissed permanently
            if (nowUtcSec < it->second) return true;
        }
        return false;
    };
    return checkKey(ev.occurrenceId) || checkKey(ev.uid);
}

CalendarSyncSnapshot CalendarSyncEngine::buildSnapshot(int64_t nowUtcSec, int localUtcOffsetSec) const {
    CalendarSyncSnapshot snap;
    snap.config = config_;
    snap.lastGlobalSyncTime = lastGlobalSyncTime_;
    snap.syncing = syncing_;

    for (const auto& s : config_.sources) {
        if (s.enabled) ++snap.enabledSourceCount;
    }

    if (!config_.enabled) {
        return snap;
    }

    // Compute local day boundaries for todayOnly mode
    const int64_t localNow = nowUtcSec + localUtcOffsetSec;
    const int64_t localDay = localNow >= 0 ? (localNow / 86400) : ((localNow - 86399) / 86400);
    const int64_t todayStartUtc = localDay * 86400 - localUtcOffsetSec;
    const int64_t todayEndUtc = todayStartUtc + 86400;

    const int64_t horizonEndUtc = config_.todayOnly ? todayEndUtc : (nowUtcSec + 24 * 3600);
    const int64_t leadSec = static_cast<int64_t>(config_.reminderLeadMinutes) * 60;

    for (const auto& s : config_.sources) {
        if (!s.enabled) continue;
        auto it = cacheBySource_.find(s.id);
        if (it == cacheBySource_.end()) continue;

        for (const auto& ev : it->second.events) {
            // Skip events that already ended before now
            if (ev.endUtcSec < nowUtcSec) continue;
            // Include events starting before horizonEndUtc (or ongoing today)
            if (ev.startUtcSec <= horizonEndUtc) {
                snap.upcomingEvents.push_back(ev);
            }
        }

        if (config_.showTodos) {
            for (const auto& td : it->second.todos) {
                if (td.completed || locallyCompletedTodos_.contains(td.uid)) continue;
                snap.pendingTodos.push_back(td);
            }
        }
    }

    std::sort(snap.upcomingEvents.begin(), snap.upcomingEvents.end(),
              [](const CalendarEvent& a, const CalendarEvent& b) {
                  if (a.startUtcSec != b.startUtcSec) return a.startUtcSec < b.startUtcSec;
                  return a.summary < b.summary;
              });

    std::sort(snap.pendingTodos.begin(), snap.pendingTodos.end(), [](const CalendarTodo& a, const CalendarTodo& b) {
        if (a.hasDue != b.hasDue) return a.hasDue;
        if (a.hasDue && a.dueUtcSec != b.dueUtcSec) return a.dueUtcSec < b.dueUtcSec;
        return a.summary < b.summary;
    });

    snap.totalEventCount = static_cast<uint32_t>(snap.upcomingEvents.size());
    snap.pendingTodoCount = static_cast<uint32_t>(snap.pendingTodos.size());

    // Pick the earliest non-all-day (or meeting-bearing) upcoming event inside the reminder lead window
    for (const auto& ev : snap.upcomingEvents) {
        if (ev.allDay) continue;
        const int64_t delta = ev.startUtcSec - nowUtcSec;
        // Trigger from reminderLeadMinutes before start until 60s after start
        if (delta <= leadSec && delta >= -60) {
            if (isReminderSuppressed(ev, nowUtcSec)) continue;
            MeetingReminder rem;
            rem.uid = ev.uid;
            rem.occurrenceId = ev.occurrenceId;
            rem.sourceId = ev.sourceId;
            rem.sourceName = ev.sourceName;
            rem.colorHex = ev.colorHex;
            rem.summary = ev.summary;
            rem.location = ev.location;
            rem.meetingUrl = ev.meetingUrl;
            rem.meetingPlatform = ev.meetingPlatform;
            rem.startUtcSec = ev.startUtcSec;
            rem.endUtcSec = ev.endUtcSec;
            rem.secondsUntilStart = std::max<int64_t>(0, delta);
            rem.countdownText = formatCountdownMmSs(rem.secondsUntilStart);
            rem.timeRangeText = formatLocalHm(ev.startUtcSec, localUtcOffsetSec) + " - " +
                                formatLocalHm(ev.endUtcSec, localUtcOffsetSec);
            snap.activeReminder = std::move(rem);
            break;
        }
    }

    return snap;
}

std::optional<std::string> CalendarSyncEngine::findSafeMeetingUrl(std::string_view eventKey) const {
    if (eventKey.empty()) return std::nullopt;
    for (const auto& [srcId, cache] : cacheBySource_) {
        (void)srcId;
        for (const auto& ev : cache.events) {
            if (ev.occurrenceId == eventKey || ev.uid == eventKey) {
                if (isSafeMeetingUrl(ev.meetingUrl)) {
                    return ev.meetingUrl;
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace island::calendar_sync
