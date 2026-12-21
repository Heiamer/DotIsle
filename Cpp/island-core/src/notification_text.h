#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace island {

inline constexpr bool isUtf16HighSurrogate(uint32_t unit) noexcept {
    return unit >= 0xD800u && unit <= 0xDBFFu;
}

inline constexpr bool isUtf16LowSurrogate(uint32_t unit) noexcept {
    return unit >= 0xDC00u && unit <= 0xDFFFu;
}

// 永不抛出业务校验异常的 Toast 文本安全净化函数：
// 1. 将 \r、\n、\t 与空格折叠为单个空格，并修剪首尾空白；
// 2. 剔除其余 ASCII 控制字符（< 0x20 与 0x7F）；
// 3. 在不截断 UTF-16 代理对的前提下安全截断到 maxChars（同时过滤孤立代理码元）。
inline std::wstring sanitizeToastText(std::wstring_view input, size_t maxChars = 160) {
    if (maxChars == 0 || input.empty()) {
        return {};
    }

    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    std::wstring out;
    out.reserve(input.size() < maxChars ? input.size() : maxChars);

    bool pendingSpace = false;
    for (size_t i = 0; i < input.size(); ++i) {
        const uint32_t unit = static_cast<uint32_t>(static_cast<UnsignedWChar>(input[i]));

        if (unit == L'\r' || unit == L'\n' || unit == L'\t' || unit == L' ') {
            pendingSpace = true;
            continue;
        }
        if (unit < 0x20u || unit == 0x7Fu) {
            continue;
        }

        if (isUtf16HighSurrogate(unit)) {
            if (i + 1 < input.size()) {
                const uint32_t nextUnit = static_cast<uint32_t>(static_cast<UnsignedWChar>(input[i + 1]));
                if (isUtf16LowSurrogate(nextUnit)) {
                    const size_t spaceNeeded = (pendingSpace && !out.empty()) ? 1u : 0u;
                    if (out.size() + spaceNeeded + 2u > maxChars) {
                        break;
                    }
                    if (spaceNeeded != 0u) {
                        out.push_back(L' ');
                    }
                    out.push_back(input[i]);
                    out.push_back(input[i + 1]);
                    pendingSpace = false;
                    ++i;
                    continue;
                }
            }
            // 丢弃孤立的高代理码元
            continue;
        }

        if (isUtf16LowSurrogate(unit)) {
            // 丢弃孤立的低代理码元
            continue;
        }

        const size_t spaceNeeded = (pendingSpace && !out.empty()) ? 1u : 0u;
        if (out.size() + spaceNeeded + 1u > maxChars) {
            break;
        }
        if (spaceNeeded != 0u) {
            out.push_back(L' ');
        }
        out.push_back(input[i]);
        pendingSpace = false;
    }

    return out;
}

inline std::wstring decodeXmlEntities(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size();) {
        if (input[i] == L'&') {
            const std::wstring_view rest = input.substr(i);
            if (rest.starts_with(L"&amp;")) {
                out.push_back(L'&');
                i += 5;
                continue;
            }
            if (rest.starts_with(L"&lt;")) {
                out.push_back(L'<');
                i += 4;
                continue;
            }
            if (rest.starts_with(L"&gt;")) {
                out.push_back(L'>');
                i += 4;
                continue;
            }
            if (rest.starts_with(L"&quot;")) {
                out.push_back(L'"');
                i += 6;
                continue;
            }
            if (rest.starts_with(L"&apos;")) {
                out.push_back(L'\'');
                i += 6;
                continue;
            }
        }
        out.push_back(input[i]);
        ++i;
    }
    return out;
}

inline std::vector<std::wstring> extractToastTextNodes(std::wstring_view xml, size_t maxChars = 160) {
    std::vector<std::wstring> out;
    if (xml.find(L"<toast") == std::wstring_view::npos) {
        return out;
    }
    size_t pos = 0;
    while (out.size() < 3 && pos < xml.size()) {
        const size_t open = xml.find(L"<text", pos);
        if (open == std::wstring_view::npos) {
            break;
        }
        const size_t afterTag = open + 5;
        if (afterTag >= xml.size()) {
            break;
        }
        const wchar_t boundary = xml[afterTag];
        if (boundary != L'>' && boundary != L'/' && boundary != L' ' &&
            boundary != L'\t' && boundary != L'\r' && boundary != L'\n') {
            pos = afterTag;
            continue;
        }
        const size_t gt = xml.find(L'>', afterTag);
        if (gt == std::wstring_view::npos) {
            break;
        }
        if (gt > open && xml[gt - 1] == L'/') {
            pos = gt + 1;
            continue;
        }
        const size_t close = xml.find(L"</text>", gt + 1);
        if (close == std::wstring_view::npos) {
            break;
        }
        auto piece = sanitizeToastText(decodeXmlEntities(xml.substr(gt + 1, close - (gt + 1))), maxChars);
        if (!piece.empty()) {
            out.push_back(std::move(piece));
        }
        pos = close + 7;
    }
    return out;
}

} // namespace island
