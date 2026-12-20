#include "center_launch.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace {

void expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

} // namespace

int main() {
    expect(dotisle::launch::kControlCenterExe == "LyricIsland.Center.exe",
           "kControlCenterExe must be LyricIsland.Center.exe");
    expect(dotisle::launch::kControlCenterExeW == L"LyricIsland.Center.exe",
           "kControlCenterExeW must be LyricIsland.Center.exe");

    const std::filesystem::path baseDir = std::filesystem::path("C:/Program Files/DotIsle");
    const auto plan = dotisle::launch::resolveControlCenterExecutable(baseDir);
    expect(plan.executable == baseDir / "LyricIsland.Center.exe",
           "resolveControlCenterExecutable must resolve directly to LyricIsland.Center.exe");
    expect(plan.executable.filename() == "LyricIsland.Center.exe",
           "resolved executable filename must be LyricIsland.Center.exe");

    // Wake event key matches Go singleinstance_windows.go sanitizeMutexKey().
    expect(dotisle::launch::sanitizeCenterMutexKey(L"D:\\DotIsle\\Data_01") == L"d--dotisle-data-01",
           "sanitizeCenterMutexKey must match Go singleinstance_windows.go");
    expect(dotisle::launch::centerShowEventName(L"C:\\App\\Data") == L"Local.DotIsle.Center.Show.c--app-data",
           "centerShowEventName must match Go singleinstance_windows.go");

    std::puts("center_launch_test: all assertions passed");
    return 0;
}
