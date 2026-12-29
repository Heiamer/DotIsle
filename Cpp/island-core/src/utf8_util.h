#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::utf8 {

namespace detail {

constexpr uint32_t kReplacementChar = 0xFFFDu;

inline bool isContinuationByte(uint8_t b) noexcept {
    return (b & 0xC0u) == 0x80u;
}

inline void appendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        cp = kReplacementChar;
    }
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

template <typename CharT>
inline void appendCodePointUtf16(std::basic_string<CharT>& out, uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        cp = kReplacementChar;
    }
    if (cp <= 0xFFFFu) {
        out.push_back(static_cast<CharT>(cp));
    } else {
        const uint32_t v = cp - 0x10000u;
        out.push_back(static_cast<CharT>(0xD800u + (v >> 10u)));
        out.push_back(static_cast<CharT>(0xDC00u + (v & 0x3FFu)));
    }
}

// 严格按 RFC 3629 解码下一个 UTF-8 码点。
// 合法时返回 true 并推进 index；非法时按 W3C 最大合法子串规则推进 index，将 cp 置为 U+FFFD 并返回 false。
inline bool decodeNextUtf8(std::string_view s, std::size_t& index, uint32_t& cp) noexcept {
    const uint8_t b0 = static_cast<uint8_t>(s[index]);
    if (b0 < 0x80u) {
        cp = b0;
        ++index;
        return true;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (index + 1u < s.size()) {
            const uint8_t b1 = static_cast<uint8_t>(s[index + 1u]);
            if (isContinuationByte(b1)) {
                cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6u) |
                     static_cast<uint32_t>(b1 & 0x3Fu);
                index += 2u;
                return true;
            }
        }
        cp = kReplacementChar;
        ++index;
        return false;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        const uint8_t lo1 = (b0 == 0xE0u) ? 0xA0u : 0x80u;
        const uint8_t hi1 = (b0 == 0xEDu) ? 0x9Fu : 0xBFu;
        if (index + 1u < s.size()) {
            const uint8_t b1 = static_cast<uint8_t>(s[index + 1u]);
            if (b1 >= lo1 && b1 <= hi1) {
                if (index + 2u < s.size()) {
                    const uint8_t b2 = static_cast<uint8_t>(s[index + 2u]);
                    if (isContinuationByte(b2)) {
                        cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12u) |
                             (static_cast<uint32_t>(b1 & 0x3Fu) << 6u) |
                             static_cast<uint32_t>(b2 & 0x3Fu);
                        index += 3u;
                        return true;
                    }
                }
                cp = kReplacementChar;
                index += 2u;
                return false;
            }
        }
        cp = kReplacementChar;
        ++index;
        return false;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        const uint8_t lo1 = (b0 == 0xF0u) ? 0x90u : 0x80u;
        const uint8_t hi1 = (b0 == 0xF4u) ? 0x8Fu : 0xBFu;
        if (index + 1u < s.size()) {
            const uint8_t b1 = static_cast<uint8_t>(s[index + 1u]);
            if (b1 >= lo1 && b1 <= hi1) {
                if (index + 2u < s.size()) {
                    const uint8_t b2 = static_cast<uint8_t>(s[index + 2u]);
                    if (isContinuationByte(b2)) {
                        if (index + 3u < s.size()) {
                            const uint8_t b3 = static_cast<uint8_t>(s[index + 3u]);
                            if (isContinuationByte(b3)) {
                                cp = (static_cast<uint32_t>(b0 & 0x07u) << 18u) |
                                     (static_cast<uint32_t>(b1 & 0x3Fu) << 12u) |
                                     (static_cast<uint32_t>(b2 & 0x3Fu) << 6u) |
                                     static_cast<uint32_t>(b3 & 0x3Fu);
                                index += 4u;
                                return true;
                            }
                        }
                        cp = kReplacementChar;
                        index += 3u;
                        return false;
                    }
                }
                cp = kReplacementChar;
                index += 2u;
                return false;
            }
        }
        cp = kReplacementChar;
        ++index;
        return false;
    }
    cp = kReplacementChar;
    ++index;
    return false;
}

template <typename CharT>
inline std::string utf16UnitsToUtf8(std::basic_string_view<CharT> input) {
    if (input.empty()) return {};
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        const uint32_t u = static_cast<uint16_t>(input[i]);
        if (u >= 0xD800u && u <= 0xDBFFu) {
            if (i + 1u < input.size()) {
                const uint32_t lo = static_cast<uint16_t>(input[i + 1u]);
                if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                    const uint32_t cp = 0x10000u + ((u - 0xD800u) << 10u) + (lo - 0xDC00u);
                    appendUtf8CodePoint(out, cp);
                    ++i;
                    continue;
                }
            }
            appendUtf8CodePoint(out, kReplacementChar);
        } else if (u >= 0xDC00u && u <= 0xDFFFu) {
            appendUtf8CodePoint(out, kReplacementChar);
        } else {
            appendUtf8CodePoint(out, u);
        }
    }
    return out;
}

template <typename CharT>
inline std::basic_string<CharT> utf8ToUtf16Units(std::string_view s) {
    if (s.empty()) return {};
    std::basic_string<CharT> out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        (void)decodeNextUtf8(s, i, cp);
        appendCodePointUtf16(out, cp);
    }
    return out;
}

template <typename CharT>
inline std::optional<std::basic_string<CharT>> utf8ToUtf16UnitsStrict(std::string_view s) {
    if (s.empty()) return std::basic_string<CharT>{};
    std::basic_string<CharT> out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        if (!decodeNextUtf8(s, i, cp)) return std::nullopt;
        appendCodePointUtf16(out, cp);
    }
    return out;
}

} // namespace detail

inline bool isValidUtf8(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        if (!detail::decodeNextUtf8(s, i, cp)) return false;
    }
    return true;
}

inline std::u16string utf8ToUtf16(std::string_view s) {
    return detail::utf8ToUtf16Units<char16_t>(s);
}

inline std::optional<std::u16string> utf8ToUtf16Strict(std::string_view s) {
    return detail::utf8ToUtf16UnitsStrict<char16_t>(s);
}

inline std::string utf16ToUtf8(std::u16string_view w) {
    return detail::utf16UnitsToUtf8<char16_t>(w);
}

inline std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    if constexpr (sizeof(wchar_t) == 2) {
        return detail::utf16UnitsToUtf8<wchar_t>(w);
    } else {
        std::string out;
        out.reserve(w.size());
        for (wchar_t ch : w) {
            detail::appendUtf8CodePoint(out, static_cast<uint32_t>(ch));
        }
        return out;
    }
}

inline std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    if constexpr (sizeof(wchar_t) == 2) {
        return detail::utf8ToUtf16Units<wchar_t>(s);
    } else {
        std::wstring out;
        out.reserve(s.size());
        std::size_t i = 0;
        while (i < s.size()) {
            uint32_t cp = 0;
            (void)detail::decodeNextUtf8(s, i, cp);
            out.push_back(static_cast<wchar_t>(cp));
        }
        return out;
    }
}

inline std::wstring utf8ToWide(const uint8_t* data, std::size_t len) {
    if (!data || len == 0u) return {};
    return utf8ToWide(std::string_view(reinterpret_cast<const char*>(data), len));
}

inline std::wstring utf8ToWide(const char* data, int len) {
    if (!data || len <= 0) return {};
    return utf8ToWide(std::string_view(data, static_cast<std::size_t>(len)));
}

inline std::optional<std::wstring> utf8ToWideStrict(std::string_view s) {
    if (s.empty()) return std::wstring{};
    if constexpr (sizeof(wchar_t) == 2) {
        return detail::utf8ToUtf16UnitsStrict<wchar_t>(s);
    } else {
        std::wstring out;
        out.reserve(s.size());
        std::size_t i = 0;
        while (i < s.size()) {
            uint32_t cp = 0;
            if (!detail::decodeNextUtf8(s, i, cp)) return std::nullopt;
            out.push_back(static_cast<wchar_t>(cp));
        }
        return out;
    }
}

} // namespace island::utf8
