#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::skia_text {

inline constexpr char32_t kReplacementChar = 0xFFFDu;
inline constexpr std::string_view kReplacementUtf8 = "\xEF\xBF\xBD";
inline constexpr std::string_view kEllipsisUtf8 = "\xE2\x80\xA6";

/// 单个 UTF-8 码点解码结果。
struct DecodedCodepoint {
    char32_t codepoint = kReplacementChar;
    std::size_t byteLength = 1;
    bool valid = false;
};

/// 严格解码指定偏移处的单个 UTF-8 码点。
/// 对截断序列、过长编码、UTF-16 孤立代理码点（U+D800..U+DFFF）与越界码点（> U+10FFFF）
/// 均安全返回 U+FFFD 与 byteLength = 1，绝不越界读取或死循环。
constexpr DecodedCodepoint decodeUtf8At(std::string_view text, std::size_t offset) noexcept {
    if (offset >= text.size()) {
        return {0u, 0u, false};
    }
    const auto b0 = static_cast<unsigned char>(text[offset]);
    if (b0 < 0x80u) {
        return {static_cast<char32_t>(b0), 1u, true};
    }
    const std::size_t rem = text.size() - offset;
    // 2-byte: C2..DF 80..BF
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (rem < 2u) return {kReplacementChar, 1u, false};
        const auto b1 = static_cast<unsigned char>(text[offset + 1u]);
        if ((b1 & 0xC0u) != 0x80u) return {kReplacementChar, 1u, false};
        const char32_t cp = (static_cast<char32_t>(b0 & 0x1Fu) << 6) | static_cast<char32_t>(b1 & 0x3Fu);
        return {cp, 2u, true};
    }
    // 3-byte: E0..EF 80..BF 80..BF（排除过长编码与代理码点 D800..DFFF）
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        if (rem < 3u) return {kReplacementChar, 1u, false};
        const auto b1 = static_cast<unsigned char>(text[offset + 1u]);
        const auto b2 = static_cast<unsigned char>(text[offset + 2u]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return {kReplacementChar, 1u, false};
        if (b0 == 0xE0u && b1 < 0xA0u) return {kReplacementChar, 1u, false}; // 过长编码
        if (b0 == 0xEDu && b1 >= 0xA0u) return {kReplacementChar, 1u, false}; // U+D800..U+DFFF 代理区
        const char32_t cp =
            (static_cast<char32_t>(b0 & 0x0Fu) << 12) |
            (static_cast<char32_t>(b1 & 0x3Fu) << 6) |
            static_cast<char32_t>(b2 & 0x3Fu);
        return {cp, 3u, true};
    }
    // 4-byte: F0..F4 80..BF 80..BF 80..BF（排除过长编码与 > U+10FFFF）
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        if (rem < 4u) return {kReplacementChar, 1u, false};
        const auto b1 = static_cast<unsigned char>(text[offset + 1u]);
        const auto b2 = static_cast<unsigned char>(text[offset + 2u]);
        const auto b3 = static_cast<unsigned char>(text[offset + 3u]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
            return {kReplacementChar, 1u, false};
        }
        if (b0 == 0xF0u && b1 < 0x90u) return {kReplacementChar, 1u, false}; // 过长编码
        if (b0 == 0xF4u && b1 > 0x8Fu) return {kReplacementChar, 1u, false}; // > U+10FFFF
        const char32_t cp =
            (static_cast<char32_t>(b0 & 0x07u) << 18) |
            (static_cast<char32_t>(b1 & 0x3Fu) << 12) |
            (static_cast<char32_t>(b2 & 0x3Fu) << 6) |
            static_cast<char32_t>(b3 & 0x3Fu);
        return {cp, 4u, true};
    }
    return {kReplacementChar, 1u, false};
}

/// 将任意字节序列清洗为合法 UTF-8（非法字节替换为 U+FFFD）；若本身已完全合法则原样返回。
inline std::string sanitizeUtf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto dec = decodeUtf8At(text, pos);
        if (dec.byteLength == 0u) break;
        if (dec.valid) {
            out.append(text.substr(pos, dec.byteLength));
        } else {
            out.append(kReplacementUtf8);
        }
        pos += dec.byteLength;
    }
    return out;
}

/// 判断文本是否包含非 ASCII 字符。
constexpr bool hasNonAscii(std::string_view text) noexcept {
    for (unsigned char ch : text) {
        if (ch >= 0x80u) return true;
    }
    return false;
}

/// 判断码点是否为 ASCII 数字 '0'..'9'。
constexpr bool isAsciiDigit(char32_t cp) noexcept {
    return cp >= U'0' && cp <= U'9';
}

/// 标准化字体字重到随包与系统支持的 5 档（300/400/500/600/700）。
constexpr int normalizeFontWeight(int weight) noexcept {
    if (weight <= 350) return 300;
    if (weight <= 450) return 400;
    if (weight <= 550) return 500;
    if (weight <= 650) return 600;
    return 700;
}

/// 字体缓存键：严格包含 weight、preferCjk 与 serif 三个维度，彻底杜绝中英文衬线缓存互相覆盖。
struct FontFaceCacheKey {
    int weight = 400;
    bool preferCjk = false;
    bool serif = false;

    constexpr bool operator==(const FontFaceCacheKey&) const noexcept = default;
};

struct FontFaceCacheKeyHash {
    constexpr std::size_t operator()(const FontFaceCacheKey& k) const noexcept {
        return (static_cast<std::size_t>(normalizeFontWeight(k.weight)) << 2) |
               (k.preferCjk ? 2u : 0u) |
               (k.serif ? 1u : 0u);
    }
};

/// 连续同字体字形分段（run）。
struct TextRun {
    std::size_t byteOffset = 0;
    std::size_t byteLength = 0;
    std::uint32_t fontSlot = 0;
};

/// 基于抽象字形字体解析回调，将 UTF-8 文本切分为连续同字体的最小 run 列表。
/// resolveFontSlot(char32_t cp) -> std::uint32_t 返回该码点命中的字体槽位 ID。
template <typename ResolveFontSlotFn>
std::vector<TextRun> segmentTextRuns(std::string_view utf8Text, ResolveFontSlotFn&& resolveFontSlot) {
    std::vector<TextRun> runs;
    std::size_t pos = 0;
    while (pos < utf8Text.size()) {
        const auto dec = decodeUtf8At(utf8Text, pos);
        if (dec.byteLength == 0u) break;
        const std::uint32_t slot = static_cast<std::uint32_t>(resolveFontSlot(dec.codepoint));
        if (!runs.empty() &&
            runs.back().fontSlot == slot &&
            runs.back().byteOffset + runs.back().byteLength == pos) {
            runs.back().byteLength += dec.byteLength;
        } else {
            runs.push_back(TextRun{pos, dec.byteLength, slot});
        }
        pos += dec.byteLength;
    }
    return runs;
}

/// 等宽数字（tabularNums）槽位度量：以 '0'..'9' 中的最大宽度作为统一数字槽位宽。
struct TabularMetrics {
    float digitSlotWidth = 0.f;
    std::array<float, 10> digitWidths{};
};

constexpr TabularMetrics computeTabularMetrics(const std::array<float, 10>& digitWidths) noexcept {
    TabularMetrics m{};
    m.digitWidths = digitWidths;
    float maxW = 0.f;
    for (float w : digitWidths) {
        if (w > maxW) maxW = w;
    }
    m.digitSlotWidth = maxW;
    return m;
}

/// 计算单个 ASCII 数字在等宽槽位内水平居中的绘制偏移量。
constexpr float tabularDigitOffsetX(const TabularMetrics& metrics, int digit) noexcept {
    if (digit < 0 || digit > 9) return 0.f;
    const float diff = metrics.digitSlotWidth - metrics.digitWidths[static_cast<std::size_t>(digit)];
    return diff > 0.f ? diff * 0.5f : 0.f;
}

/// 使用抽象码点宽度探测函数计算整段文本的总宽度（支持 tabularNums 等宽数字步进）。
template <typename MeasureCodepointFn>
float measureUtf8Width(
    std::string_view utf8Text,
    bool tabularNums,
    const TabularMetrics& tabMetrics,
    MeasureCodepointFn&& measureCodepoint) {
    float total = 0.f;
    std::size_t pos = 0;
    while (pos < utf8Text.size()) {
        const auto dec = decodeUtf8At(utf8Text, pos);
        if (dec.byteLength == 0u) break;
        if (tabularNums && isAsciiDigit(dec.codepoint) && tabMetrics.digitSlotWidth > 0.f) {
            total += tabMetrics.digitSlotWidth;
        } else {
            total += measureCodepoint(dec.codepoint, utf8Text.substr(pos, dec.byteLength));
        }
        pos += dec.byteLength;
    }
    return total;
}

/// 精确码点边界单行省略号截断（绝不在多字节 UTF-8 码点中间切断）。
template <typename MeasureTextFn>
std::string ellipsizeUtf8(std::string_view text, float maxW, MeasureTextFn&& measureText) {
    if (text.empty() || maxW <= 2.f) return {};
    const std::string clean = sanitizeUtf8(text);
    const float fullW = measureText(std::string_view(clean));
    if (fullW <= maxW + 0.5f) {
        return clean;
    }
    const float ellW = measureText(kEllipsisUtf8);
    const float budget = std::max(0.f, maxW - ellW);

    std::size_t pos = 0;
    std::size_t lastOk = 0;
    while (pos < clean.size()) {
        const auto dec = decodeUtf8At(clean, pos);
        if (dec.byteLength == 0u) break;
        const std::size_t nextPos = pos + dec.byteLength;
        const float w = measureText(std::string_view(clean).substr(0, nextPos));
        if (w > budget) break;
        pos = nextPos;
        lastOk = pos;
    }
    std::string out(clean.substr(0, lastOk));
    out.append(kEllipsisUtf8);
    return out;
}

/// 多行换行切分（兼容中英文、Emoji、显式 '\n' 与末行省略号截断）。
template <typename MeasureTextFn>
std::vector<std::string> wrapUtf8Lines(
    std::string_view text,
    float maxW,
    int maxLines,
    MeasureTextFn&& measureText) {
    std::vector<std::string> out;
    if (text.empty() || maxLines <= 0) return out;
    const std::string clean = sanitizeUtf8(text);
    if (maxLines == 1) {
        out.push_back(ellipsizeUtf8(clean, maxW, measureText));
        return out;
    }
    std::size_t pos = 0;
    while (pos < clean.size() && static_cast<int>(out.size()) < maxLines) {
        const bool isLast = static_cast<int>(out.size()) == maxLines - 1;
        const std::size_t nl = clean.find('\n', pos);
        const std::string_view seg = (nl == std::string::npos)
            ? std::string_view(clean).substr(pos)
            : std::string_view(clean).substr(pos, nl - pos);
        if (isLast) {
            std::string rest(clean.substr(pos));
            for (char& ch : rest) {
                if (ch == '\n' || ch == '\r') ch = ' ';
            }
            out.push_back(ellipsizeUtf8(rest, maxW, measureText));
            break;
        }
        if (seg.empty()) {
            out.emplace_back();
            pos = nl + 1u;
            continue;
        }
        if (measureText(seg) <= maxW + 0.5f) {
            out.emplace_back(seg);
            pos = (nl == std::string::npos) ? clean.size() : nl + 1u;
            continue;
        }
        std::size_t cur = 0;
        std::size_t bestBreak = 0;
        while (cur < seg.size()) {
            const auto dec = decodeUtf8At(seg, cur);
            if (dec.byteLength == 0u) break;
            const std::size_t nextCur = cur + dec.byteLength;
            const float w = measureText(seg.substr(0, nextCur));
            if (w > maxW && cur > 0u) break;
            cur = nextCur;
            if (dec.byteLength > 1u || seg[cur - 1u] == ' ' || seg[cur - 1u] == '-' || seg[cur - 1u] == '/') {
                bestBreak = cur;
            }
        }
        const std::size_t take = (bestBreak > 0u && cur < seg.size() && bestBreak >= cur / 2u)
            ? bestBreak
            : std::max<std::size_t>(1u, cur);
        std::string line(seg.substr(0, take));
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out.push_back(std::move(line));
        pos += take;
        while (pos < clean.size() && clean[pos] == ' ') ++pos;
    }
    return out;
}

} // namespace island::skia_text
