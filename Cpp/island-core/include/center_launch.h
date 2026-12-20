#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace dotisle::launch {

inline constexpr std::string_view kControlCenterExe = "LyricIsland.Center.exe";
inline constexpr std::wstring_view kControlCenterExeW = L"LyricIsland.Center.exe";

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

struct CenterLaunchPlan {
    std::filesystem::path executable;
};

// Resolves the Control Center executable island-core should launch (LyricIsland.Center.exe).
inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir) {
    return {baseDir / kControlCenterExe};
}

} // namespace dotisle::launch
