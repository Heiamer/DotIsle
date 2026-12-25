#pragma once

// 纯 C++23 剪贴板图片路径规范化与安全校验核心头文件（零 Win32/WinRT 依赖，
// 支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
// 仅允许安全相对路径 `clipboard_images/<file>`，拒绝路径穿越、绝对路径、
// 盘符、UNC、控制字符、保留设备名、嵌套子目录与非法前缀。

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::clipboard_core {

inline constexpr std::size_t kMaxClipboardImagePathLength = 260u;
inline constexpr std::string_view kClipboardImagesPrefix = "clipboard_images/";
inline constexpr std::wstring_view kClipboardImagesPrefixWide = L"clipboard_images/";

namespace detail {

inline bool isAsciiSpaceChar(unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

inline char toLowerAsciiChar(char ch) noexcept {
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<char>(ch - 'A' + 'a');
    }
    return ch;
}

inline wchar_t toLowerAsciiWide(wchar_t ch) noexcept {
    if (ch >= L'A' && ch <= L'Z') {
        return static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return ch;
}

inline bool isForbiddenPathCharCode(uint32_t cp) noexcept {
    if (cp == 0u || cp < 0x20u || cp == 0x7Fu) {
        return true;
    }
    switch (cp) {
        case ':':
        case '*':
        case '?':
        case '"':
        case '<':
        case '>':
        case '|':
            return true;
        default:
            return false;
    }
}

inline bool isWindowsReservedDeviceStemAscii(std::string_view fileName) noexcept {
    const std::size_t dot = fileName.find('.');
    const std::string_view stem = (dot == std::string_view::npos) ? fileName : fileName.substr(0, dot);
    if (stem.size() < 3u || stem.size() > 4u) {
        return false;
    }
    char lower[4]{};
    for (std::size_t i = 0; i < stem.size(); ++i) {
        lower[i] = toLowerAsciiChar(stem[i]);
    }
    const std::string_view norm(lower, stem.size());
    if (norm == "con" || norm == "prn" || norm == "aux" || norm == "nul") {
        return true;
    }
    if (norm.size() == 4u &&
        (norm.starts_with("com") || norm.starts_with("lpt")) &&
        norm[3] >= '1' && norm[3] <= '9') {
        return true;
    }
    return false;
}

inline bool isWindowsReservedDeviceStemWide(std::wstring_view fileName) noexcept {
    const std::size_t dot = fileName.find(L'.');
    const std::wstring_view stem = (dot == std::wstring_view::npos) ? fileName : fileName.substr(0, dot);
    if (stem.size() < 3u || stem.size() > 4u) {
        return false;
    }
    wchar_t lower[4]{};
    for (std::size_t i = 0; i < stem.size(); ++i) {
        lower[i] = toLowerAsciiWide(stem[i]);
    }
    const std::wstring_view norm(lower, stem.size());
    if (norm == L"con" || norm == L"prn" || norm == L"aux" || norm == L"nul") {
        return true;
    }
    if (norm.size() == 4u &&
        (norm.starts_with(L"com") || norm.starts_with(L"lpt")) &&
        norm[3] >= L'1' && norm[3] <= L'9') {
        return true;
    }
    return false;
}

} // namespace detail

// 严格校验并规范化剪贴板图片相对路径（UTF-8）：
// - 合法输入返回规范化后的 "clipboard_images/<file>"（将 '\\' 统一为 '/'）；
// - 非法输入返回空串。
inline std::string sanitizeClipboardImagePath(std::string_view raw) {
    if (raw.empty() || raw.size() > kMaxClipboardImagePathLength) {
        return {};
    }
    if (detail::isAsciiSpaceChar(static_cast<unsigned char>(raw.front())) ||
        detail::isAsciiSpaceChar(static_cast<unsigned char>(raw.back()))) {
        return {};
    }
    if (raw.front() == '/' || raw.front() == '\\') {
        return {};
    }
    if (raw.size() >= 2u && raw[1] == ':') {
        return {};
    }

    std::string norm;
    norm.reserve(raw.size());
    for (char ch : raw) {
        const auto uch = static_cast<unsigned char>(ch);
        if (detail::isForbiddenPathCharCode(static_cast<uint32_t>(uch))) {
            return {};
        }
        norm.push_back(ch == '\\' ? '/' : ch);
    }

    if (!norm.starts_with(kClipboardImagesPrefix)) {
        return {};
    }

    const std::string_view fileName = std::string_view(norm).substr(kClipboardImagesPrefix.size());
    if (fileName.empty() || fileName == "." || fileName == "..") {
        return {};
    }
    // 禁止任何子目录、连续斜杠或路径穿越段
    if (fileName.find('/') != std::string_view::npos ||
        fileName.find("..") != std::string_view::npos) {
        return {};
    }
    // 禁止 Windows 末尾点或空格文件名，以及保留设备名
    if (fileName.back() == '.' || fileName.back() == ' ' || fileName.front() == ' ') {
        return {};
    }
    if (detail::isWindowsReservedDeviceStemAscii(fileName)) {
        return {};
    }
    return norm;
}

inline bool isValidClipboardImagePath(std::string_view raw) {
    return !sanitizeClipboardImagePath(raw).empty();
}

// 严格校验并规范化剪贴板图片相对路径（宽字符版本，供 Win32 ClipboardHistory 使用）：
// - 合法输入返回规范化后的 L"clipboard_images/<file>"；
// - 非法输入返回空串。
inline std::wstring sanitizeClipboardImagePathWide(std::wstring_view raw) {
    if (raw.empty() || raw.size() > kMaxClipboardImagePathLength) {
        return {};
    }
    const auto frontCp = static_cast<uint32_t>(raw.front());
    const auto backCp = static_cast<uint32_t>(raw.back());
    if ((frontCp < 128u && detail::isAsciiSpaceChar(static_cast<unsigned char>(frontCp))) ||
        (backCp < 128u && detail::isAsciiSpaceChar(static_cast<unsigned char>(backCp)))) {
        return {};
    }
    if (raw.front() == L'/' || raw.front() == L'\\') {
        return {};
    }
    if (raw.size() >= 2u && raw[1] == L':') {
        return {};
    }

    std::wstring norm;
    norm.reserve(raw.size());
    for (wchar_t ch : raw) {
        const auto cp = static_cast<uint32_t>(ch);
        if (detail::isForbiddenPathCharCode(cp)) {
            return {};
        }
        norm.push_back(ch == L'\\' ? L'/' : ch);
    }

    if (!norm.starts_with(kClipboardImagesPrefixWide)) {
        return {};
    }

    const std::wstring_view fileName = std::wstring_view(norm).substr(kClipboardImagesPrefixWide.size());
    if (fileName.empty() || fileName == L"." || fileName == L"..") {
        return {};
    }
    if (fileName.find(L'/') != std::wstring_view::npos ||
        fileName.find(L"..") != std::wstring_view::npos) {
        return {};
    }
    if (fileName.back() == L'.' || fileName.back() == L' ' || fileName.front() == L' ') {
        return {};
    }
    if (detail::isWindowsReservedDeviceStemWide(fileName)) {
        return {};
    }
    return norm;
}

inline bool isValidClipboardImagePathWide(std::wstring_view raw) {
    return !sanitizeClipboardImagePathWide(raw).empty();
}

} // namespace island::clipboard_core
