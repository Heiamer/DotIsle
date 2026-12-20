#pragma once

#include <filesystem>
#include <string_view>

namespace dotisle::launch {

inline constexpr std::string_view kControlCenterExe = "LyricIsland.Center.exe";
inline constexpr std::wstring_view kControlCenterExeW = L"LyricIsland.Center.exe";

struct CenterLaunchPlan {
    std::filesystem::path executable;
};

// Resolves the Control Center executable island-core should launch (LyricIsland.Center.exe).
inline CenterLaunchPlan resolveControlCenterExecutable(const std::filesystem::path& baseDir) {
    return {baseDir / kControlCenterExe};
}

} // namespace dotisle::launch
