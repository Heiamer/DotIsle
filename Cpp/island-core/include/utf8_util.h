#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace island {

inline std::string wideToUtf8(std::wstring_view text, DWORD flags = 0) {
    if (text.empty() || text.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return {};
    const int srcLen = static_cast<int>(text.size());
    const int need = WideCharToMultiByte(CP_UTF8, flags, text.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<size_t>(need), '\0');
    const int written = WideCharToMultiByte(CP_UTF8, flags, text.data(), srcLen, out.data(), need, nullptr, nullptr);
    if (written <= 0) return {};
    out.resize(static_cast<size_t>(written));
    return out;
}

inline std::wstring utf8ToWide(std::string_view text, DWORD flags = 0) {
    if (text.empty() || text.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return {};
    const int srcLen = static_cast<int>(text.size());
    const int need = MultiByteToWideChar(CP_UTF8, flags, text.data(), srcLen, nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(static_cast<size_t>(need), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, flags, text.data(), srcLen, out.data(), need);
    if (written <= 0) return {};
    out.resize(static_cast<size_t>(written));
    return out;
}

inline std::wstring utf8ToWide(const uint8_t* data, size_t len, DWORD flags = 0) {
    if (!data || len == 0) return {};
    return utf8ToWide(std::string_view(reinterpret_cast<const char*>(data), len), flags);
}

} // namespace island
#endif
