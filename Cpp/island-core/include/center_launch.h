#pragma once

#include <cctype>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace dotisle::launch {

inline constexpr std::string_view kNativeControlCenterExe = "DotIsle.Center.Native.exe";
inline constexpr std::string_view kLegacyControlCenterExe = "LyricIsland.Center.exe";

inline constexpr std::wstring_view kNativeControlCenterExeW = L"DotIsle.Center.Native.exe";
inline constexpr std::wstring_view kLegacyControlCenterExeW = L"LyricIsland.Center.exe";

inline bool isTruthyFlag(std::string_view raw) noexcept {
    std::string normalized;
    normalized.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (!std::isspace(ch)) {
            normalized.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return normalized == "1" || normalized == "true" || normalized == "yes" || normalized == "on";
}

inline bool isTruthyFlag(std::wstring_view raw) noexcept {
    std::wstring normalized;
    normalized.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (!std::iswspace(ch)) {
            normalized.push_back(static_cast<wchar_t>(std::towlower(ch)));
        }
    }
    return normalized == L"1" || normalized == L"true" || normalized == L"yes" || normalized == L"on";
}

enum class CenterSelectionReason {
    NativeDefault,
    LegacyExplicitFlag,
    LegacyFallbackMissingNative,
};

struct CenterLaunchPlan {
    std::filesystem::path executable;
    bool usingNative = true;
    CenterSelectionReason reason = CenterSelectionReason::NativeDefault;
};

// Resolves which Control Center executable island-core should launch:
// 1. If legacyRequested is true (--legacy-center or DOTISLE_LEGACY_CENTER=1), select LyricIsland.Center.exe
//    (the lightweight compatibility shim that forwards to DotIsle.Center.Native.exe).
// 2. Otherwise, default to DotIsle.Center.Native.exe when present in baseDir.
// 3. If DotIsle.Center.Native.exe is absent, fall back to LyricIsland.Center.exe.
inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir, bool legacyRequested,
                                                       bool nativeExists) {
    const auto nativePath = baseDir / kNativeControlCenterExe;
    const auto legacyPath = baseDir / kLegacyControlCenterExe;
    if (legacyRequested) {
        return {legacyPath, false, CenterSelectionReason::LegacyExplicitFlag};
    }
    if (nativeExists) {
        return {nativePath, true, CenterSelectionReason::NativeDefault};
    }
    return {legacyPath, false, CenterSelectionReason::LegacyFallbackMissingNative};
}

inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir,
                                                       std::wstring_view legacyEnvValue) {
    const bool legacyRequested = isTruthyFlag(legacyEnvValue);
    std::error_code ec;
    const bool nativeExists =
        !legacyRequested && std::filesystem::is_regular_file(baseDir / kNativeControlCenterExe, ec);
    return resolveControlCenterExecutable(baseDir, legacyRequested, nativeExists);
}

} // namespace dotisle::launch
