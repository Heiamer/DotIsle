#include "fuzz_harness.h"
#include "model.h"
#include <winrt/base.h>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

namespace {

struct HostWindow {
    HWND handle = nullptr;
    HostWindow()
        : handle(CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                                 nullptr)) {}
    ~HostWindow() {
        if (handle) DestroyWindow(handle);
    }
    HostWindow(const HostWindow&) = delete;
    HostWindow& operator=(const HostWindow&) = delete;
};

} // namespace

int main() {
    using namespace island;
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    const auto tempDir = std::filesystem::temp_directory_path() /
                         (L"dotisle_fuzz_settings_ipc_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    int rc = 0;
    {
        HostWindow host;
        if (!host.handle) {
            std::fputs("fuzz_settings_ipc_test FAILED: CreateWindowExW returned null\n", stderr);
            rc = 1;
        } else {
            Settings server{};
            server.name = L"LyricIsland.Settings.test.fuzz";
            server.data = tempDir.wstring();
            server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            Model model(server, host.handle);

            rc = island::fuzz::runFuzzSuite(
                "settings_ipc", 0x5E77146500000004ULL, 64u,
                [&](const std::string& payload) {
                    bool exitRequested = false;
                    try {
                        const std::string reply = handleSettingsRequest(server, model, payload, exitRequested);
                        (void)reply;
                        (void)exitRequested;
                    } catch (const wchar_t*) {
                    } catch (const winrt::hresult_error&) {
                    } catch (const std::exception&) {
                    } catch (...) {}
                },
                8192u);
        }
    }

    std::filesystem::remove_all(tempDir, ec);
    winrt::uninit_apartment();
    return rc;
}
