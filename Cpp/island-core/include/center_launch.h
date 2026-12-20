#pragma once

#include <cctype>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace dotisle::launch {

inline constexpr std::string_view kMyGoControlCenterExe = "LyricIsland.Center.exe";
inline constexpr std::string_view kLegacyControlCenterExe = kMyGoControlCenterExe;
inline constexpr std::string_view kNativeControlCenterExe = "DotIsle.Center.Native.exe";

inline constexpr std::wstring_view kMyGoControlCenterExeW = L"LyricIsland.Center.exe";
inline constexpr std::wstring_view kLegacyControlCenterExeW = kMyGoControlCenterExeW;
inline constexpr std::wstring_view kNativeControlCenterExeW = L"DotIsle.Center.Native.exe";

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

// Matches Go/settings-center/singleinstance_windows.go sanitizeMutexKey().
inline std::wstring sanitizeCenterMutexKey(std::wstring_view dataDir) {
    std::wstring out;
    out.reserve(dataDir.size());
    for (wchar_t ch : dataDir) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            out.push_back(ch);
        } else {
            out.push_back(L'-');
        }
    }
    return out;
}

inline std::wstring centerShowEventName(std::wstring_view dataDir) {
    return L"Local.DotIsle.Center.Show." + sanitizeCenterMutexKey(dataDir);
}

enum class CenterSelectionReason {
    MyGoDefault,
    NativeExplicitFlag,
    NativeFallbackMissingMyGo,
};

struct CenterLaunchPlan {
    std::filesystem::path executable;
    bool usingNative = false;
    CenterSelectionReason reason = CenterSelectionReason::MyGoDefault;
};

// Resolves which Control Center executable island-core should launch:
// 1. If nativeRequested is true (--native-center or DOTISLE_NATIVE_CENTER=1) and
//    DotIsle.Center.Native.exe exists, select the deprecated C++ native center.
// 2. Otherwise, default to LyricIsland.Center.exe (MyGo Control Center) when present in baseDir.
// 3. If LyricIsland.Center.exe is absent but DotIsle.Center.Native.exe exists, fall back to it.
inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir, bool nativeRequested,
                                                       bool myGoExists, bool nativeExists) {
    const auto myGoPath = baseDir / kMyGoControlCenterExe;
    const auto nativePath = baseDir / kNativeControlCenterExe;
    if (nativeRequested && nativeExists) {
        return {nativePath, true, CenterSelectionReason::NativeExplicitFlag};
    }
    if (myGoExists) {
        return {myGoPath, false, CenterSelectionReason::MyGoDefault};
    }
    if (nativeExists) {
        return {nativePath, true, CenterSelectionReason::NativeFallbackMissingMyGo};
    }
    return {myGoPath, false, CenterSelectionReason::MyGoDefault};
}

inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir,
                                                       std::wstring_view nativeEnvValue) {
    const bool nativeRequested = isTruthyFlag(nativeEnvValue);
    std::error_code ec;
    const bool myGoExists = std::filesystem::is_regular_file(baseDir / kMyGoControlCenterExe, ec);
    const bool nativeExists = std::filesystem::is_regular_file(baseDir / kNativeControlCenterExe, ec);
    return resolveControlCenterExecutable(baseDir, nativeRequested, myGoExists, nativeExists);
}

} // namespace dotisle::launch
