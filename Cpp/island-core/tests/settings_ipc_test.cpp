#include "model.h"
#include <winrt/base.h>

#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace island;

namespace {

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::filesystem::path makeTempDir() {
    const auto dir = std::filesystem::temp_directory_path() /
                     (L"dotisle_settings_ipc_test_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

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

void runTests(const std::filesystem::path& tempDir) {
    HostWindow host;
    expect(host.handle != nullptr, "settings_ipc host window");

    Settings server{};
    server.name = L"LyricIsland.Settings.test.ipc";
    server.data = tempDir.wstring();
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Model model(server, host.handle);

    bool exitRequested = false;

    // 1. Malformed JSON inputs must return invalid v1 request without requesting exit.
    for (const char* badJson : {"", "{", "[]", "123", "\"hello\"", "{\"version\":1,"}) {
        exitRequested = false;
        const std::string reply = handleSettingsRequest(server, model, badJson, exitRequested);
        expect(!exitRequested, "malformed request must not set exitRequested");
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(!parsed.GetNamedBoolean(L"success", true), "malformed JSON must return success=false");
        expect(parsed.GetNamedString(L"error", L"") == L"invalid v1 request",
               "malformed JSON must return invalid v1 request");
    }

    // Missing command in valid v1 envelope falls through to Model::dispatch("") which throws an error.
    {
        exitRequested = false;
        bool rejected = false;
        try {
            const std::string reply = handleSettingsRequest(server, model, "{\"version\":1}", exitRequested);
            auto parsed = Object::Parse(winrt::to_hstring(reply));
            rejected = !parsed.GetNamedBoolean(L"success", true);
        } catch (const wchar_t*) {
            rejected = true;
        } catch (const std::wstring&) {
            rejected = true;
        } catch (const winrt::hresult_error&) {
            rejected = true;
        }
        expect(!exitRequested, "missing command must not set exitRequested");
        expect(rejected, "missing command must be rejected");
    }

    // 2. Unsupported protocol versions.
    for (const char* badVer : {"{\"version\":0,\"command\":\"ping\"}", "{\"version\":2,\"command\":\"ping\"}",
                               "{\"version\":\"1\",\"command\":\"ping\"}", "{\"command\":\"ping\"}"}) {
        exitRequested = false;
        const std::string reply = handleSettingsRequest(server, model, badVer, exitRequested);
        expect(!exitRequested, "unsupported version must not request exit");
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(!parsed.GetNamedBoolean(L"success", true), "unsupported version must return success=false");
        expect(parsed.GetNamedString(L"error", L"") == L"invalid v1 request",
               "unsupported version must return invalid v1 request");
    }

    // 3. Unknown command and invalid parameter types must be rejected safely without crashing.
    {
        exitRequested = false;
        bool rejected = false;
        try {
            const std::string reply = handleSettingsRequest(
                server, model, "{\"version\":1,\"command\":\"unknownCommandXYZ\",\"value\":{\"a\":1}}", exitRequested);
            auto parsed = Object::Parse(winrt::to_hstring(reply));
            rejected = !parsed.GetNamedBoolean(L"success", true);
        } catch (const wchar_t*) {
            rejected = true;
        } catch (const std::wstring&) {
            rejected = true;
        } catch (const winrt::hresult_error&) {
            rejected = true;
        }
        expect(!exitRequested, "unknown command must not request exit");
        expect(rejected, "unknown command must be rejected");
    }
    {
        exitRequested = false;
        bool rejected = false;
        try {
            const std::string reply = handleSettingsRequest(
                server, model, "{\"version\":1,\"command\":\"todoSave\",\"value\":12345}", exitRequested);
            auto parsed = Object::Parse(winrt::to_hstring(reply));
            rejected = !parsed.GetNamedBoolean(L"success", true);
        } catch (const wchar_t*) {
            rejected = true;
        } catch (const std::wstring&) {
            rejected = true;
        } catch (const winrt::hresult_error&) {
            rejected = true;
        }
        expect(!exitRequested, "invalid param type must not request exit");
        expect(rejected, "invalid param type must be rejected");
    }

    // 4. ping / heartbeat / refresh / wake commands.
    for (const char* cmd : {"{\"version\":1,\"command\":\"ping\"}", "{\"version\":1,\"command\":\"heartbeat\"}"}) {
        exitRequested = false;
        const std::string reply = handleSettingsRequest(server, model, cmd, exitRequested);
        expect(!exitRequested, "ping/heartbeat must not request exit");
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "ping/heartbeat must succeed");
    }
    {
        exitRequested = false;
        const std::string reply =
            handleSettingsRequest(server, model, "{\"version\":1,\"command\":\"wake\"}", exitRequested);
        expect(!exitRequested, "wake must not request exit");
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "wake must succeed");
        expect(parsed.GetNamedBoolean(L"woken", false), "wake must set woken=true");
    }

    // 5. Revision gating: matching sinceRevision (top-level and nested in value) vs invalid/stale sinceRevision.
    const uint64_t rev = model.refreshStateRevision();
    {
        const std::string topReq =
            "{\"version\":1,\"command\":\"state\",\"sinceRevision\":" + std::to_string(rev) + "}";
        const std::string reply = handleSettingsRequest(server, model, topReq, exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "top-level sinceRevision must succeed");
        expect(parsed.GetNamedBoolean(L"unchanged", false), "matching top-level sinceRevision must return unchanged");
    }
    {
        const std::string badRevReq =
            "{\"version\":1,\"command\":\"state\",\"value\":{\"sinceRevision\":\"not-a-number\"}}";
        const std::string reply = handleSettingsRequest(server, model, badRevReq, exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "invalid sinceRevision type must fall back to full state");
        expect(!parsed.HasKey(L"unchanged"), "invalid sinceRevision type must return full state");
    }

    // 6. restart under test pipe name skips restart; non-test pipe sets restartRequested + exitRequested.
    {
        exitRequested = false;
        const std::string reply =
            handleSettingsRequest(server, model, "{\"version\":1,\"command\":\"restart\"}", exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "test restart must succeed");
        expect(parsed.GetNamedBoolean(L"skippedForTest", false), "test pipe must skip restart");
        expect(!exitRequested, "test pipe restart must not request exit");
    }
    {
        Settings prodServer{};
        prodServer.name = L"LyricIsland.Settings.prod.sim";
        prodServer.data = tempDir.wstring();
        exitRequested = false;
        const std::string reply =
            handleSettingsRequest(prodServer, model, "{\"version\":1,\"command\":\"restart\"}", exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(reply));
        expect(parsed.GetNamedBoolean(L"success", false), "prod restart must succeed");
        expect(parsed.GetNamedBoolean(L"restarted", false), "prod restart must set restarted=true");
        expect(prodServer.restartRequested.load(), "prod restart must set restartRequested");
        expect(exitRequested, "prod restart must set exitRequested");
    }

    // 7. exit and prepareUpdateExit flush pending mutations to disk and set exitRequested=true.
    {
        const std::string saveReq =
            "{\"version\":1,\"command\":\"todoSave\",\"value\":{\"title\":\"FlushCheck\",\"date\":\"2026-12-20\","
            "\"time\":\"12:00\"}}";
        (void)handleSettingsRequest(server, model, saveReq, exitRequested);
        exitRequested = false;
        const std::string exitReply =
            handleSettingsRequest(server, model, "{\"version\":1,\"command\":\"prepareUpdateExit\"}", exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(exitReply));
        expect(parsed.GetNamedBoolean(L"success", false), "prepareUpdateExit must succeed");
        expect(exitRequested, "prepareUpdateExit must set exitRequested=true");
    }
    {
        exitRequested = false;
        const std::string exitReply =
            handleSettingsRequest(server, model, "{\"version\":1,\"command\":\"exit\"}", exitRequested);
        auto parsed = Object::Parse(winrt::to_hstring(exitReply));
        expect(parsed.GetNamedBoolean(L"success", false), "exit must succeed");
        expect(exitRequested, "exit must set exitRequested=true");
    }
}

} // namespace

int main() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    const auto tempDir = makeTempDir();
    int rc = 0;
    try {
        runTests(tempDir);
        std::puts("settings_ipc_test: PASS");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "settings_ipc_test FAILED: %s\n", ex.what());
        rc = 1;
    } catch (const winrt::hresult_error& ex) {
        std::fprintf(stderr, "settings_ipc_test FAILED: %s\n", winrt::to_string(ex.message()).c_str());
        rc = 1;
    } catch (const wchar_t* msg) {
        std::fprintf(stderr, "settings_ipc_test FAILED: %ls\n", msg);
        rc = 1;
    } catch (...) {
        std::fprintf(stderr, "settings_ipc_test FAILED: unknown exception\n");
        rc = 1;
    }
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    winrt::uninit_apartment();
    return rc;
}
