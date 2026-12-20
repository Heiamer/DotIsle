#include "calendar_sync.h"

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
            if (hOpt && mOpt && *hOpt <= 14 && *mOpt < 60) {
                hh = *hOpt;
                mm = *mOpt;
                return sign * (hh * 3600 + mm * 60);
            }
        } else if (sv.size() == 4) {
            auto hOpt = parseDigits(sv.substr(0, 2));
            auto mOpt = parseDigits(sv.substr(2, 2));
            if (hOpt && mOpt && *hOpt <= 14 && *mOpt < 60) {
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
    if (val.size() < 8) return std::nullopt;

    bool valueDate = false;
    if (auto it = params.find("VALUE"); it != params.end() && asciiUpper(it->second) == "DATE") {
        valueDate = true;
    }
    if (val.size() == 8) valueDate = true;

    auto yOpt = parseDigits(std::string_view(val).substr(0, 4));
    auto mOpt = parseDigits(std::string_view(val).substr(4, 2));
    auto dOpt = parseDigits(std::string_view(val).substr(6, 2));
    if (!yOpt || !mOpt || !dOpt || *mOpt < 1 || *mOpt > 12 || *dOpt < 1 || *dOpt > 31) {
        return std::nullopt;
    }

    const int64_t dayNum = daysFromCivil(*yOpt, static_cast<unsigned>(*mOpt), static_cast<unsigned>(*dOpt));
    if (valueDate) {
        // All-day date starts at 00:00:00 in local timezone
        return ParsedDateTime{dayNum * 86400 - localUtcOffsetSec, true};
    }

    if (val.size() < 15 || (val[8] != 'T' && val[8] != 't')) return std::nullopt;
    auto hOpt = parseDigits(std::string_view(val).substr(9, 2));
    auto minOpt = parseDigits(std::string_view(val).substr(11, 2));
    auto sOpt = parseDigits(std::string_view(val).substr(13, 2));
    if (!hOpt || !minOpt || !sOpt || *hOpt > 23 || *minOpt > 59 || *sOpt > 60) {
        return std::nullopt;
    }

    const int64_t secOfDay = static_cast<int64_t>(*hOpt) * 3600 + static_cast<int64_t>(*minOpt) * 60 + *sOpt;
    const int64_t rawEpoch = dayNum * 86400 + secOfDay;

    if (val.size() >= 16 && (val[15] == 'Z' || val[15] == 'z')) {
        return ParsedDateTime{rawEpoch, false};
    }

    int offsetSec = localUtcOffsetSec;
    if (auto it = params.find("TZID"); it != params.end()) {
        if (auto tz = resolveTzidOffsetSeconds(it->second)) {
            offsetSec = *tz;
        }
    }
    return ParsedDateTime{rawEpoch - offsetSec, false};
}

// Parses RFC 5545 DURATION like PT30M, PT1H15M, P1D
std::optional<int64_t> parseIcsDurationSeconds(std::string_view raw) {
    std::string s = asciiUpper(trimCopy(raw));
    if (s.empty()) return std::nullopt;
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
        any = true;
        if (!inTime) {
            if (unit == 'W')
                total += static_cast<int64_t>(*nOpt) * 7 * 86400;
            else if (unit == 'D')
                total += static_cast<int64_t>(*nOpt) * 86400;
            else
                return std::nullopt;
        } else {
            if (unit == 'H')
                total += static_cast<int64_t>(*nOpt) * 3600;
            else if (unit == 'M')
                total += static_cast<int64_t>(*nOpt) * 60;
            else if (unit == 'S')
                total += static_cast<int64_t>(*nOpt);
            else
                return std::nullopt;
        }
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

// RFC 5545 section 3.1: CRLF/LF followed by single space or HTAB unfolds lines.
std::vector<std::string> unfoldIcsLines(std::string_view text) {
    std::vector<std::string> lines;
    // Strip UTF-8 BOM if present
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        std::string_view line;
        if (end == std::string_view::npos) {
            line = text.substr(pos);
            pos = text.size();
        } else {
            line = text.substr(pos, end - pos);
            pos = end + 1;
        }
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty() && (line.front() == ' ' || line.front() == '\t') && !lines.empty()) {
            lines.back().append(line.substr(1));
        } else {
            lines.emplace_back(line);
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
    ParsedRRule rule;
    size_t pos = 0;
    while (pos < raw.size()) {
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
            if (auto n = parseDigits(val); n && *n >= 1 && *n <= 366) rule.interval = *n;
        } else if (key == "COUNT") {
            if (auto n = parseDigits(val); n && *n >= 1) rule.count = std::min(*n, 1000);
        } else if (key == "UNTIL") {
            std::unordered_map<std::string, std::string> emptyParams;
            if (auto dt = parseIcsDateTime(val, emptyParams, localUtcOffsetSec)) {
                rule.untilUtcSec = dt->allDay ? (dt->utcSec + 86399) : dt->utcSec;
                rule.hasUntil = true;
            }
        } else if (key == "BYDAY") {
            size_t bpos = 0;
            while (bpos < val.size()) {
                size_t comma = val.find(',', bpos);
                std::string_view dayTok = (comma == std::string_view::npos)
                                              ? std::string_view(val).substr(bpos)
                                              : std::string_view(val).substr(bpos, comma - bpos);
                bpos = (comma == std::string_view::npos) ? val.size() : comma + 1;
                const int idx = weekdayCodeToIndex(trimCopy(dayTok));
                if (idx >= 0 && idx < 7) {
                    rule.byDay[static_cast<size_t>(idx)] = true;
                    rule.hasByDay = true;
                }
            }
        }
    }
    if (rule.freq != "DAILY" && rule.freq != "WEEKLY") return std::nullopt;
    return rule;
}

std::vector<int64_t> expandRecurrenceStarts(int64_t baseStartUtcSec, const ParsedRRule& rule,
                                            const IcsParseOptions& options) {
    std::vector<int64_t> starts;
    const size_t maxOcc = std::clamp<size_t>(options.maxOccurrencesPerEvent, 1, 256);

    const int64_t winStart = options.windowStartUtcSec > 0 ? options.windowStartUtcSec : baseStartUtcSec;
    const int64_t winEnd = options.windowEndUtcSec > 0 ? options.windowEndUtcSec : (winStart + 14 * 86400);
    const int64_t effectiveEnd = rule.hasUntil ? std::min(winEnd, rule.untilUtcSec) : winEnd;
    if (effectiveEnd < baseStartUtcSec) return starts;

    const int64_t localBase = baseStartUtcSec + options.localUtcOffsetSec;
    const int64_t baseDay = localBase >= 0 ? (localBase / 86400) : ((localBase - 86399) / 86400);
    const int64_t timeOfDay = localBase - baseDay * 86400;

    if (rule.freq == "DAILY") {
        const int64_t stepSec = static_cast<int64_t>(rule.interval) * 86400;
        int64_t occIdx = 0;
        if (winStart > baseStartUtcSec && rule.count == 0) {
            // Fast-forward to windowStart when COUNT is not set
            occIdx = (winStart - baseStartUtcSec) / stepSec;
            if (baseStartUtcSec + occIdx * stepSec < winStart) ++occIdx;
        }
        int generatedCount = 0;
        for (int iter = 0; iter < 4096 && starts.size() < maxOcc; ++iter, ++occIdx) {
            if (rule.count > 0 && occIdx >= rule.count) break;
            const int64_t cur = baseStartUtcSec + occIdx * stepSec;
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
        const int64_t winLocal = winStart + options.localUtcOffsetSec;
        const int64_t winDay = winLocal >= 0 ? (winLocal / 86400) : ((winLocal - 86399) / 86400);
        const int64_t deltaWeeks = (winDay - baseWeekSunday) / (7 * rule.interval);
        if (deltaWeeks > 0) weekIndex = deltaWeeks;
    }

    int totalCount = 0;
    for (int iter = 0; iter < 1024 && starts.size() < maxOcc; ++iter, ++weekIndex) {
        const int64_t weekSun = baseWeekSunday + weekIndex * 7 * rule.interval;
        const int64_t weekStartUtc = weekSun * 86400 - options.localUtcOffsetSec;
        if (weekStartUtc > effectiveEnd + 86400) break;

        for (int dow = 0; dow < 7; ++dow) {
            if (!days[static_cast<size_t>(dow)]) continue;
            const int64_t candDay = weekSun + dow;
            const int64_t candUtc = candDay * 86400 + timeOfDay - options.localUtcOffsetSec;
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

// ---------- Lossless JSON helpers (same architecture as unread_inbox.cpp) ----------

void appendJsonString(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                static constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0xF]);
                out.push_back(kHex[c & 0xF]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

struct JsonScan {
    std::string_view src;
    size_t pos = 0;

    void skipWs() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n'))
            ++pos;
    }

    bool consume(char ch) {
        skipWs();
        if (pos < src.size() && src[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool parseString(std::string& out) {
        skipWs();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= src.size()) return false;
                char esc = src[pos++];
                switch (esc) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    if (pos + 4 > src.size()) return false;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = src[pos++];
                        code <<= 4;
                        if (h >= '0' && h <= '9')
                            code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f')
                            code |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F')
                            code |= static_cast<unsigned>(h - 'A' + 10);
                        else
                            return false;
                    }
                    if (code < 0x80) {
                        out.push_back(static_cast<char>(code));
                    } else if (code < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    }
                    break;
                }
                default:
                    return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseBool(bool& out) {
        skipWs();
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            out = true;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool parseInt64(int64_t& out) {
        skipWs();
        size_t start = pos;
        if (pos < src.size() && src[pos] == '-') ++pos;
        if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
            pos = start;
            return false;
        }
        while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos])))
            ++pos;
        if (pos < src.size() && (src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E')) {
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.' ||
                                        src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-')) {
                ++pos;
            }
            try {
                out = static_cast<int64_t>(std::llround(std::stod(std::string(src.substr(start, pos - start)))));
                return true;
            } catch (...) {
                pos = start;
                return false;
            }
        }
        try {
            out = std::stoll(std::string(src.substr(start, pos - start)));
            return true;
        } catch (...) {
            pos = start;
            return false;
        }
    }

    bool skipValue() {
        skipWs();
        if (pos >= src.size()) return false;
        char c = src[pos];
        if (c == '"') {
            std::string dummy;
            return parseString(dummy);
        }
        if (c == '{') {
            ++pos;
            skipWs();
            if (pos < src.size() && src[pos] == '}') {
                ++pos;
                return true;
            }
            while (pos < src.size()) {
                std::string k;
                if (!parseString(k)) return false;
                if (!consume(':')) return false;
                if (!skipValue()) return false;
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos;
            skipWs();
            if (pos < src.size() && src[pos] == ']') {
                ++pos;
                return true;
            }
            while (pos < src.size()) {
                if (!skipValue()) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
            return false;
        }
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            return true;
        }
        if (src.substr(pos).starts_with("null")) {
            pos += 4;
            return true;
        }
        int64_t dummy = 0;
        return parseInt64(dummy);
    }
};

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
    // 127.0.0.0/8 (loopback), 0.0.0.0/8 (unspecified), 169.254.0.0/16 (link-local / cloud metadata),
    // 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 (RFC 1918 private), 100.64.0.0/10 (CGNAT)
    if (ip[0] == 127) return true;
    if (ip[0] == 0) return true;
    if (ip[0] == 169 && ip[1] == 254) return true;
    if (ip[0] == 10) return true;
    if (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) return true;
    if (ip[0] == 192 && ip[1] == 168) return true;
    if (ip[0] == 100 && ip[1] >= 64 && ip[1] <= 127) return true;
    return false;
}

bool isAllNumericHostLabels(std::string_view host) noexcept {
    if (host.empty()) return false;
    size_t pos = 0;
    while (pos < host.size()) {
        const size_t dot = host.find('.', pos);
        const std::string_view seg = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (seg.empty()) return false;
        if (seg.size() > 2 && seg[0] == '0' && (seg[1] == 'x' || seg[1] == 'X')) {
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
    // Strip optional zone identifier (e.g. fe80::1%25eth0)
    if (const size_t pct = raw.find('%'); pct != std::string_view::npos) {
        raw = raw.substr(0, pct);
    }
    if (raw.empty()) return false;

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

    // fe80::/10 (link-local)
    if (b[0] == 0xFE && (b[1] & 0xC0u) == 0x80u) return true;

    // fc00::/7 (unique local: fc00::/8 and fd00::/8)
    if ((b[0] & 0xFEu) == 0xFCu) return true;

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

    return false;
}

bool isBlockedSsrfHost(std::string_view rawHost, bool isIpv6Bracketed) noexcept {
    std::string host = asciiLower(rawHost);
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    if (host.empty()) return true;

    if (isIpv6Bracketed) {
        std::array<uint8_t, 16> v6{};
        if (!parseIpv6Bytes(host, v6)) return true;
        return isBlockedIpv6(v6);
    }

    if (host == "localhost" || host.ends_with(".localhost")) {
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
        // Must start with https:// or http:// (case-insensitive); CalDAV strictly requires https://
        bool isHttps = false;
        size_t prefixLen = 0;
        if (rawUrl.size() > 8 && asciiLower(rawUrl.substr(0, 8)) == "https://") {
            isHttps = true;
            prefixLen = 8;
        } else if (rawUrl.size() > 7 && asciiLower(rawUrl.substr(0, 7)) == "http://") {
            prefixLen = 7;
        } else {
            return false;
        }
        if (type == SourceType::CalDav && !isHttps) return false;

        for (char c : rawUrl) {
            if (c == ' ' || c == '\t') return false;
        }
        const std::string_view rest = rawUrl.substr(prefixLen);
        const size_t authEnd = rest.find_first_of("/?#");
        const std::string_view authority = (authEnd == std::string_view::npos) ? rest : rest.substr(0, authEnd);
        if (authority.empty() || authority.contains('\\')) return false;

        // Extract host part after optional userinfo@ and before optional :port
        std::string_view hostPort = authority;
        if (auto at = hostPort.rfind('@'); at != std::string_view::npos) {
            if (!isHttps) return false; // Embedded credentials require HTTPS
            hostPort = hostPort.substr(at + 1);
        }
        if (hostPort.empty()) return false;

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
    // Redact password= / token= / authorization: fragments
    const std::array<std::string_view, 3> keys{"password=", "passwd=", "token="};
    std::string lower = asciiLower(out);
    for (auto key : keys) {
        size_t p = 0;
        while ((p = lower.find(key, p)) != std::string::npos) {
            size_t valStart = p + key.size();
            size_t valEnd = valStart;
            while (valEnd < out.size() && out[valEnd] != '&' && out[valEnd] != ' ' && out[valEnd] != '\r' &&
                   out[valEnd] != '\n' && out[valEnd] != ';') {
                ++valEnd;
            }
            out.replace(valStart, valEnd - valStart, "***");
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

// ---------- RFC 5545 ICS Parser ----------

IcsParseResult parseIcsContent(std::string_view icsText, const IcsParseOptions& options) {
    IcsParseResult result;
    const auto lines = unfoldIcsLines(icsText);

    enum class Block { None, VEvent, VTodo };
    Block block = Block::None;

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

    RawEvent curEvent;
    RawTodo curTodo;
    uint64_t autoUidSeq = 1;

    for (const auto& line : lines) {
        if (line.empty()) continue;
        auto parsed = parseContentLine(line);
        if (!parsed) continue;

        if (parsed->name == "BEGIN") {
            const std::string kind = asciiUpper(trimCopy(parsed->value));
            if (kind == "VEVENT") {
                block = Block::VEvent;
                curEvent = RawEvent{};
            } else if (kind == "VTODO") {
                block = Block::VTodo;
                curTodo = RawTodo{};
            }
            continue;
        }

        if (parsed->name == "END") {
            const std::string kind = asciiUpper(trimCopy(parsed->value));
            if (kind == "VEVENT" && block == Block::VEvent) {
                block = Block::None;
                if (asciiUpper(curEvent.status) == "CANCELLED" || !curEvent.dtStart.has_value()) {
                    continue;
                }
                if (curEvent.uid.empty()) {
                    curEvent.uid = "event-" + std::to_string(autoUidSeq++);
                }

                int64_t durationSec = 3600;
                if (curEvent.dtEnd.has_value() && curEvent.dtEnd->utcSec >= curEvent.dtStart->utcSec) {
                    durationSec = curEvent.dtEnd->utcSec - curEvent.dtStart->utcSec;
                } else if (curEvent.durationSec.has_value() && *curEvent.durationSec > 0) {
                    durationSec = *curEvent.durationSec;
                } else if (curEvent.dtStart->allDay) {
                    durationSec = 86400;
                }

                // Extract meeting link across URL / CONFERENCE / LOCATION / DESCRIPTION
                std::optional<MeetingLinkInfo> link;
                for (const auto* candidate :
                     {&curEvent.conference, &curEvent.url, &curEvent.location, &curEvent.description}) {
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
                    CalendarEvent ev;
                    ev.uid = curEvent.uid;
                    ev.occurrenceId = curEvent.uid + "@" + std::to_string(st);
                    ev.summary = curEvent.summary.empty() ? "未命名日程" : curEvent.summary;
                    ev.description = curEvent.description;
                    ev.location = curEvent.location;
                    ev.status = asciiUpper(curEvent.status);
                    ev.startUtcSec = st;
                    ev.endUtcSec = st + durationSec;
                    ev.allDay = curEvent.dtStart->allDay;
                    if (link) {
                        ev.meetingUrl = link->url;
                        ev.meetingPlatform = link->platform;
                    }
                    result.events.push_back(std::move(ev));
                }
            } else if (kind == "VTODO" && block == Block::VTodo) {
                block = Block::None;
                const std::string stUpper = asciiUpper(curTodo.status);
                if (stUpper == "CANCELLED") continue;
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
            }
            continue;
        }

        if (block == Block::VEvent) {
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
                curEvent.durationSec = parseIcsDurationSeconds(parsed->value);
            }
        } else if (block == Block::VTodo) {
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
    std::string content;
    {
        std::ifstream ifs(settingsPath, std::ios::binary);
        if (ifs) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            content = oss.str();
        }
    }

    const std::string serialized = serializeCalendarConfigJson(config);
    std::string updated;

    if (content.empty()) {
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
        if (c < 0x20 || c == 0x7F || c == ' ') return std::nullopt;
    }
    if (const size_t hashPos = loc.find('#'); hashPos != std::string::npos) {
        loc.resize(hashPos);
    }
    if (loc.empty()) return std::nullopt;

    const bool currentIsHttps = isHttpsUrl(currentUrl);
    const size_t curSchemeEnd = currentUrl.find("://");
    if (curSchemeEnd == std::string_view::npos) return std::nullopt;
    const std::string curScheme = asciiLower(currentUrl.substr(0, curSchemeEnd));
    if (curScheme != "http" && curScheme != "https") return std::nullopt;

    const std::string_view curRest = currentUrl.substr(curSchemeEnd + 3);
    const size_t curPathPos = curRest.find_first_of("/?#");
    const std::string_view curAuthority =
        (curPathPos == std::string_view::npos) ? curRest : curRest.substr(0, curPathPos);
    if (curAuthority.empty()) return std::nullopt;
    const std::string origin = curScheme + "://" + std::string(curAuthority);

    std::string resolved;
    const std::string locLower = asciiLower(loc);
    if (locLower.starts_with("http://") || locLower.starts_with("https://")) {
        resolved = std::move(loc);
    } else if (loc.starts_with("//")) {
        resolved = curScheme + ":" + loc;
    } else if (loc.front() == '/') {
        resolved = origin + loc;
    } else if (loc.find("://") != std::string::npos || loc.find(':') < loc.find_first_of("/?#")) {
        // Explicit non-HTTP/HTTPS scheme such as file:, javascript:, ftp:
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

    if (currentIsHttps && !isHttpsUrl(resolved)) {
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
                               size_t maxConcurrency) {
    std::vector<CalendarSyncEngine::SourceFetchPayload> results(sources.size());
    if (sources.empty()) return results;

    IcsParseOptions parseOpts;
    parseOpts.localUtcOffsetSec = localUtcOffsetSec;
    parseOpts.windowStartUtcSec = nowUtcSec - 12 * 3600;
    parseOpts.windowEndUtcSec = nowUtcSec + 48 * 3600;
    parseOpts.maxOccurrencesPerEvent = 64;

    auto processIndex = [&](size_t idx) {
        const auto& s = sources[idx];
        CalendarSyncEngine::SourceFetchPayload p;
        p.sourceId = s.id;
        FetchCacheValidators validators{};
        if (auto it = validatorsBySource.find(s.id); it != validatorsBySource.end()) {
            validators = it->second;
        }
        FetchResult fetched = adapter.fetch(s, kMaxFetchResponseBytes, validators);
        p.ok = fetched.ok;
        p.notModified = fetched.notModified;
        p.etag = std::move(fetched.etag);
        p.lastModified = std::move(fetched.lastModified);
        p.error = redactSensitiveText(fetched.error);
        if (p.ok && !p.notModified) {
            auto parsed = parseIcsContent(fetched.body, parseOpts);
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
            processIndex(i);
        }
        return results;
    }

    std::atomic<size_t> nextIndex{0};
    std::vector<std::jthread> workers;
    workers.reserve(clampedConcurrency);
    for (size_t w = 0; w < clampedConcurrency; ++w) {
        workers.emplace_back([&]() {
            for (;;) {
                const size_t idx = nextIndex.fetch_add(1, std::memory_order_relaxed);
                if (idx >= sources.size()) break;
                processIndex(idx);
            }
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
