#include "center_launch.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::cerr << "FAIL: " << #expr << " (line " << __LINE__ << ")\n";                                          \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main() {
    using namespace dotisle::launch;

    CHECK(isTruthyFlag("1"));
    CHECK(isTruthyFlag("true"));
    CHECK(isTruthyFlag("YES"));
    CHECK(isTruthyFlag(" on "));
    CHECK(!isTruthyFlag("0"));
    CHECK(!isTruthyFlag("false"));
    CHECK(!isTruthyFlag(""));
    CHECK(isTruthyFlag(L"1"));
    CHECK(!isTruthyFlag(L"0"));

    const auto tempDir = std::filesystem::temp_directory_path() / "dotisle_island_core_center_launch_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    // 1. Neither executable present -> default path points to LyricIsland.Center.exe.
    {
        const auto plan = resolveControlCenterExecutable(tempDir, L"");
        CHECK(!plan.usingNative);
        CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
        CHECK(plan.executable == tempDir / kMyGoControlCenterExe);
    }

    // 2. Only DotIsle.Center.Native.exe present -> fallback to deprecated native center.
    {
        std::ofstream ofs(tempDir / kNativeControlCenterExe);
        ofs << "native";
    }
    {
        const auto plan = resolveControlCenterExecutable(tempDir, L"");
        CHECK(plan.usingNative);
        CHECK(plan.reason == CenterSelectionReason::NativeFallbackMissingMyGo);
        CHECK(plan.executable == tempDir / kNativeControlCenterExe);
    }

    // 3. Both present -> default to LyricIsland.Center.exe (MyGo Control Center).
    {
        std::ofstream ofs(tempDir / kMyGoControlCenterExe);
        ofs << "mygo";
    }
    {
        const auto plan = resolveControlCenterExecutable(tempDir, L"");
        CHECK(!plan.usingNative);
        CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
        CHECK(plan.executable == tempDir / kMyGoControlCenterExe);
    }

    // 4. Both present + DOTISLE_NATIVE_CENTER=1 -> opt-in to deprecated native center.
    {
        const auto plan = resolveControlCenterExecutable(tempDir, L"1");
        CHECK(plan.usingNative);
        CHECK(plan.reason == CenterSelectionReason::NativeExplicitFlag);
        CHECK(plan.executable == tempDir / kNativeControlCenterExe);
    }

    // 5. Native requested when native exe is missing -> fall back to MyGo.
    {
        const auto plan = resolveControlCenterExecutable(tempDir, /*nativeRequested=*/true, /*myGoExists=*/true,
                                                         /*nativeExists=*/false);
        CHECK(!plan.usingNative);
        CHECK(plan.reason == CenterSelectionReason::MyGoDefault);
        CHECK(plan.executable == tempDir / kMyGoControlCenterExe);
    }

    // 6. Wake event key matches Go singleinstance_windows.go sanitizeMutexKey().
    CHECK(sanitizeCenterMutexKey(L"D:\\DotIsle\\Data_01") == L"d--dotisle-data-01");
    CHECK(centerShowEventName(L"C:\\App\\Data") == L"Local.DotIsle.Center.Show.c--app-data");

    std::filesystem::remove_all(tempDir, ec);
    std::cout << "center_launch_test: OK\n";
    return 0;
}
