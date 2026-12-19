#pragma once
// Cross-platform Named Pipe name validation and resolution shared by island-core server and unit tests.
#include <cstddef>
#include <string>
#include <string_view>

namespace island {

inline constexpr std::wstring_view kDefaultSettingsPipeName = L"LyricIsland.Native.Settings.v1";
inline constexpr std::size_t kMaxPipeNameLength = 128;

// Validates a Windows Named Pipe leaf name (the component after \\.\pipe\).
// Rejects empty or overlong values, path separators ('\' / '/'), parent traversal (".."),
// standalone ".", spaces, control characters, and non-ASCII characters.
[[nodiscard]] inline bool isValidPipeName(std::wstring_view pipeName) noexcept {
    if (pipeName.empty() || pipeName.size() > kMaxPipeNameLength) return false;
    if (pipeName == L".") return false;
    if (pipeName.find(L"..") != std::wstring_view::npos) return false;
    for (wchar_t ch : pipeName) {
        if (ch <= 0x20 || ch >= 0x7f) return false;
        if (ch == L'\\' || ch == L'/') return false;
    }
    return true;
}

// Resolves the Named Pipe leaf name from an environment override, falling back to defaultPipeName
// when the override is empty or fails validation.
[[nodiscard]] inline std::wstring resolvePipeName(std::wstring_view envOverride,
                                                  std::wstring_view defaultPipeName = kDefaultSettingsPipeName) {
    if (!envOverride.empty() && isValidPipeName(envOverride)) {
        return std::wstring(envOverride);
    }
    if (isValidPipeName(defaultPipeName)) {
        return std::wstring(defaultPipeName);
    }
    return std::wstring(kDefaultSettingsPipeName);
}

} // namespace island
