#pragma once

#include <climits>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::utf8 {

/// 纯 C++23 UTF-8 解码为 UTF-16（严格模式）：
/// 拒绝非法字节、过长编码、截断序列、UTF-16 代理码点（U+D800..U+DFFF）与越界码点（>U+10FFFF）。
[[nodiscard]] inline std::optional<std::u16string> utf8ToUtf16Strict(std::string_view input) {
    std::u16string out;
    out.reserve(input.size());
    size_t i = 0;
    const size_t n = input.size();
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(input[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<char16_t>(b0));
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t len = 0;
        uint32_t minCp = 0;
        if ((b0 & 0xE0u) == 0xC0u) {
            cp = b0 & 0x1Fu;
            len = 2;
            minCp = 0x80u;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            cp = b0 & 0x0Fu;
            len = 3;
            minCp = 0x800u;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            cp = b0 & 0x07u;
            len = 4;
            minCp = 0x10000u;
        } else {
            return std::nullopt;
        }
        if (i + len > n) {
            return std::nullopt;
        }
        for (size_t k = 1; k < len; ++k) {
            const uint8_t bk = static_cast<uint8_t>(input[i + k]);
            if ((bk & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            cp = (cp << 6) | (bk & 0x3Fu);
        }
        if (cp < minCp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return std::nullopt;
        }
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            const uint32_t v = cp - 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
        }
        i += len;
    }
    return out;
}

/// 纯 C++23 UTF-8 解码为 UTF-16（容错模式）：非法序列按 WHATWG/W3C 规范替换为 U+FFFD。
[[nodiscard]] inline std::u16string utf8ToUtf16Lossy(std::string_view input) {
    std::u16string out;
    out.reserve(input.size());
    size_t i = 0;
    const size_t n = input.size();
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(input[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<char16_t>(b0));
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 < n) {
                const uint8_t b1 = static_cast<uint8_t>(input[i + 1]);
                if (b1 >= 0x80u && b1 <= 0xBFu) {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                    out.push_back(static_cast<char16_t>(cp));
                    i += 2;
                    continue;
                }
            }
            out.push_back(u'\uFFFD');
            ++i;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            const uint8_t lo = (b0 == 0xE0u) ? 0xA0u : 0x80u;
            const uint8_t hi = (b0 == 0xEDu) ? 0x9Fu : 0xBFu;
            if (i + 1 < n) {
                const uint8_t b1 = static_cast<uint8_t>(input[i + 1]);
                if (b1 >= lo && b1 <= hi) {
                    if (i + 2 < n) {
                        const uint8_t b2 = static_cast<uint8_t>(input[i + 2]);
                        if (b2 >= 0x80u && b2 <= 0xBFu) {
                            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
                                                (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
                                                (b2 & 0x3Fu);
                            out.push_back(static_cast<char16_t>(cp));
                            i += 3;
                            continue;
                        }
                    }
                    out.push_back(u'\uFFFD');
                    i += 2;
                    continue;
                }
            }
            out.push_back(u'\uFFFD');
            ++i;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            const uint8_t lo = (b0 == 0xF0u) ? 0x90u : 0x80u;
            const uint8_t hi = (b0 == 0xF4u) ? 0x8Fu : 0xBFu;
            if (i + 1 < n) {
                const uint8_t b1 = static_cast<uint8_t>(input[i + 1]);
                if (b1 >= lo && b1 <= hi) {
                    if (i + 2 < n) {
                        const uint8_t b2 = static_cast<uint8_t>(input[i + 2]);
                        if (b2 >= 0x80u && b2 <= 0xBFu) {
                            if (i + 3 < n) {
                                const uint8_t b3 = static_cast<uint8_t>(input[i + 3]);
                                if (b3 >= 0x80u && b3 <= 0xBFu) {
                                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18) |
                                                        (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                                                        (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
                                                        (b3 & 0x3Fu);
                                    const uint32_t v = cp - 0x10000u;
                                    out.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
                                    out.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
                                    i += 4;
                                    continue;
                                }
                            }
                            out.push_back(u'\uFFFD');
                            i += 3;
                            continue;
                        }
                    }
                    out.push_back(u'\uFFFD');
                    i += 2;
                    continue;
                }
            }
            out.push_back(u'\uFFFD');
            ++i;
            continue;
        }
        out.push_back(u'\uFFFD');
        ++i;
    }
    return out;
}

/// 纯 C++23 UTF-16 编码为 UTF-8（完整支持代理对；孤立代理项安全替换为 U+FFFD）。
[[nodiscard]] inline std::string utf16ToUtf8(std::u16string_view input) {
    std::string out;
    out.reserve(input.size());
    const size_t n = input.size();
    for (size_t i = 0; i < n; ++i) {
        uint32_t cp = static_cast<uint16_t>(input[i]);
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (i + 1 < n) {
                const uint32_t low = static_cast<uint16_t>(input[i + 1]);
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    ++i;
                } else {
                    cp = 0xFFFDu;
                }
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }

        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

/// 将 UTF-8 转为宽字符串（容错模式，Windows 上复用 Win32 MultiByteToWideChar，非 Windows 上走纯 C++23 核心）。
[[nodiscard]] inline std::wstring utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
#ifdef _WIN32
    if (input.size() <= static_cast<size_t>(INT_MAX)) {
        const int need = MultiByteToWideChar(
            CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
        if (need <= 0) return {};
        std::wstring out(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(
            CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), need);
        return out;
    }
#endif
    const std::u16string u16 = utf8ToUtf16Lossy(input);
    std::wstring out;
    out.reserve(u16.size());
    for (size_t i = 0; i < u16.size(); ++i) {
        if constexpr (sizeof(wchar_t) == 2) {
            out.push_back(static_cast<wchar_t>(u16[i]));
        } else {
            uint32_t cp = static_cast<uint16_t>(u16[i]);
            if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < u16.size()) {
                const uint32_t low = static_cast<uint16_t>(u16[i + 1]);
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    ++i;
                }
            }
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

/// 将 UTF-8 严格转为宽字符串（遇到非法 UTF-8 序列返回空串，等价于 MB_ERR_INVALID_CHARS）。
[[nodiscard]] inline std::wstring utf8ToWideStrict(std::string_view input) {
    if (input.empty()) return {};
#ifdef _WIN32
    if (input.size() <= static_cast<size_t>(INT_MAX)) {
        const int need = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
        if (need <= 0) return {};
        std::wstring out(static_cast<size_t>(need), L'\0');
        const int written = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), out.data(), need);
        if (written <= 0) return {};
        out.resize(static_cast<size_t>(written));
        return out;
    }
#endif
    const auto u16 = utf8ToUtf16Strict(input);
    if (!u16) return {};
    std::wstring out;
    out.reserve(u16->size());
    for (size_t i = 0; i < u16->size(); ++i) {
        if constexpr (sizeof(wchar_t) == 2) {
            out.push_back(static_cast<wchar_t>((*u16)[i]));
        } else {
            uint32_t cp = static_cast<uint16_t>((*u16)[i]);
            if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < u16->size()) {
                const uint32_t low = static_cast<uint16_t>((*u16)[i + 1]);
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    ++i;
                }
            }
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

/// 将宽字符串转为 UTF-8（Windows 上复用 Win32 WideCharToMultiByte，非 Windows 上走纯 C++23 核心）。
[[nodiscard]] inline std::string wideToUtf8(std::wstring_view input) {
    if (input.empty()) return {};
#ifdef _WIN32
    if (input.size() <= static_cast<size_t>(INT_MAX)) {
        const int need = WideCharToMultiByte(
            CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
        if (need <= 0) return {};
        std::string out(static_cast<size_t>(need), '\0');
        WideCharToMultiByte(
            CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), need, nullptr, nullptr);
        return out;
    }
#endif
    std::u16string u16;
    u16.reserve(input.size());
    for (wchar_t wc : input) {
        if constexpr (sizeof(wchar_t) == 2) {
            u16.push_back(static_cast<char16_t>(wc));
        } else {
            const uint32_t cp = static_cast<uint32_t>(wc);
            if (cp <= 0xFFFFu) {
                u16.push_back(static_cast<char16_t>(cp));
            } else if (cp <= 0x10FFFFu) {
                const uint32_t v = cp - 0x10000u;
                u16.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
                u16.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
            } else {
                u16.push_back(u'\uFFFD');
            }
        }
    }
    return utf16ToUtf8(u16);
}

} // namespace island::utf8
