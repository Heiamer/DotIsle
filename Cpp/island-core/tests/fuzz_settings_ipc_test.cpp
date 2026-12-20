#include "fuzz_harness.h"
#include "model.h"
#include <winrt/base.h>

#include <cstdio>
#include <filesystem>
#include <string>

int main() {
    using namespace island;
    winrt::init_apartment();

    const auto tempDir = std::filesystem::temp_directory_path() /
                         (L"dotisle_fuzz_settings_ipc_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code cleanupEc;
            std::filesystem::remove_all(dir, cleanupEc);
        }
    } cleanup{tempDir};

    Settings server{};
    server.name = L"LyricIsland.Settings.test.fuzz";
    server.data = tempDir.wstring();
    Model model(tempDir);

    const int rc = island::fuzz::runFuzzSuite(
        "settings_ipc", 0x5E77146500000004ULL, 64u,
        [&](const std::string& payload) {
            bool exitRequested = false;
            const std::string reply = handleSettingsRequest(server, model, payload, exitRequested);
            (void)reply;
            (void)exitRequested;
        },
        8192u);
    return rc;
}
