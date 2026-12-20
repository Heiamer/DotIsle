#include <windows.h>
#include <objbase.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef DOTISLE_LYRICISLAND_EXE
#error "DOTISLE_LYRICISLAND_EXE must be defined by CMakeLists.txt"
#endif

namespace {

namespace fs = std::filesystem;
using winrt::Windows::Data::Json::JsonObject;

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct TempDirGuard {
    fs::path path;
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct ScopedEnvVar {
    std::wstring name;
    bool hadPrev = false;
    std::wstring prev;

    ScopedEnvVar(std::wstring key, const wchar_t* value) : name(std::move(key)) {
        const DWORD len = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
        if (len > 0) {
            hadPrev = true;
            prev.resize(len);
            const DWORD written = GetEnvironmentVariableW(name.c_str(), prev.data(), len);
            prev.resize(written);
        }
        SetEnvironmentVariableW(name.c_str(), value);
    }

    ~ScopedEnvVar() { SetEnvironmentVariableW(name.c_str(), hadPrev ? prev.c_str() : nullptr); }
};

struct ProcessGuard {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;

    ~ProcessGuard() { cleanup(); }

    void cleanup() {
        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                TerminateProcess(process, 1);
                WaitForSingleObject(process, 3000);
            }
            CloseHandle(process);
            process = nullptr;
        }
        if (thread) {
            CloseHandle(thread);
            thread = nullptr;
        }
    }
};

struct HandleGuard {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~HandleGuard() {
        if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
            CloseHandle(handle);
        }
    }
};

std::wstring uniqueSuffix() {
    GUID guid{};
    winrt::check_hresult(CoCreateGuid(&guid));
    wchar_t buf[40]{};
    StringFromGUID2(guid, buf, 40);
    return std::wstring(buf + 1, 36);
}

void writeTextFile(const fs::path& filePath, std::string_view content) {
    fs::create_directories(filePath.parent_path());
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    expect(static_cast<bool>(out), "failed to open test file for writing");
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    expect(static_cast<bool>(out), "failed to write test file content");
}

std::string readTextFile(const fs::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    expect(static_cast<bool>(in), "failed to open test file for reading");
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

HANDLE connectPipeWithTimeout(const std::wstring& pipeName, HANDLE processHandle, DWORD timeoutMs) {
    const std::wstring fullPath = L"\\\\.\\pipe\\" + pipeName;
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(processHandle, 0) != WAIT_TIMEOUT) {
            DWORD exitCode = 0;
            GetExitCodeProcess(processHandle, &exitCode);
            throw std::runtime_error("LyricIsland.exe exited prematurely before IPC became ready (exitCode=" +
                                     std::to_string(exitCode) + ")");
        }
        HANDLE h = CreateFileW(fullPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            return h;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(fullPath.c_str(), 100);
        } else {
            Sleep(50);
        }
    }
    throw std::runtime_error("timed out waiting for LyricIsland.exe IPC named pipe");
}

JsonObject sendIpcCommand(HANDLE pipeHandle, std::string_view jsonLine) {
    DWORD written = 0;
    const BOOL ok = WriteFile(pipeHandle, jsonLine.data(), static_cast<DWORD>(jsonLine.size()), &written, nullptr);
    expect(ok != FALSE && written == jsonLine.size(), "failed to write IPC request to LyricIsland.exe pipe");

    std::string response;
    char buf[4096];
    while (response.find('\n') == std::string::npos) {
        DWORD readBytes = 0;
        const BOOL rOk = ReadFile(pipeHandle, buf, sizeof(buf), &readBytes, nullptr);
        expect(rOk != FALSE && readBytes > 0, "failed to read IPC response from LyricIsland.exe pipe");
        response.append(buf, readBytes);
        expect(response.size() <= 4 * 1024 * 1024, "IPC response exceeded 4 MiB limit");
    }
    const auto nl = response.find('\n');
    const std::string line = response.substr(0, nl);
    return JsonObject::Parse(winrt::to_hstring(line));
}

struct LaunchedProcessResult {
    JsonObject state;
    DWORD exitCode = 0;
};

LaunchedProcessResult launchAndProbeRealExe(const fs::path& exePath, const fs::path& dataDir, const wchar_t* tag) {
    const std::wstring pipeName =
        L"LyricIsland.Settings.test.cpp.e2e." + std::to_wstring(GetCurrentProcessId()) + L"." + tag;

    ScopedEnvVar envPipe(L"LYRICISLAND_TEST_PIPE", pipeName.c_str());
    ScopedEnvVar envSource(L"DOTISLE_POC_SOURCE", L"island_media_fixture");
    ScopedEnvVar envSkipStartup(L"DOTISLE_SKIP_STARTUP", L"1");

    std::wstring cmdLine = L"\"" + exePath.wstring() + L"\" --data-dir \"" + dataDir.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    const fs::path workDir = exePath.parent_path();
    const BOOL created = CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                        nullptr, workDir.c_str(), &si, &pi);
    expect(created != FALSE, "CreateProcessW failed to launch compiled LyricIsland.exe");

    ProcessGuard procGuard{pi.hProcess, pi.hThread};

    // Wait for IPC named pipe to come online (proves dotisle_core.dll loaded, Host::open + Settings::start succeeded).
    HandleGuard pipe{connectPipeWithTimeout(pipeName, procGuard.process, 15000)};

    // Observe stability window: ensure the real process stays alive without crashing.
    Sleep(300);
    expect(WaitForSingleObject(procGuard.process, 0) == WAIT_TIMEOUT,
           "LyricIsland.exe crashed during post-startup stability window");

    JsonObject state = sendIpcCommand(pipe.handle, "{\"version\":1,\"command\":\"state\"}\n");
    expect(state.GetNamedBoolean(L"success", false), "LyricIsland.exe IPC 'state' command did not return success=true");

    // Request graceful shutdown via IPC.
    JsonObject exitResp = sendIpcCommand(pipe.handle, "{\"version\":1,\"command\":\"exit\"}\n");
    expect(exitResp.GetNamedBoolean(L"success", false),
           "LyricIsland.exe IPC 'exit' command did not return success=true");

    // Close pipe handle before waiting on process exit.
    CloseHandle(pipe.handle);
    pipe.handle = INVALID_HANDLE_VALUE;

    const DWORD waitRes = WaitForSingleObject(procGuard.process, 5000);
    expect(waitRes == WAIT_OBJECT_0, "LyricIsland.exe did not exit cleanly within 5s after IPC exit command");

    DWORD exitCode = 0;
    expect(GetExitCodeProcess(procGuard.process, &exitCode) != FALSE, "GetExitCodeProcess failed");
    expect(exitCode == 0, "LyricIsland.exe exited with non-zero status code");

    return LaunchedProcessResult{std::move(state), exitCode};
}

void verifyCleanInstallState(const fs::path& exePath, const fs::path& root) {
    const fs::path dir = root / L"state1_clean_install";
    fs::create_directories(dir);

    auto res = launchAndProbeRealExe(exePath, dir, L"clean");
    auto cfg = res.state.GetNamedObject(L"settings");
    auto geom = res.state.GetNamedObject(L"islandGeometry");
    auto comps = res.state.GetNamedArray(L"components");

    expect(!cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", true),
           "[Clean Install] IslandKeepVisibleEnabled must default to false (no idle persistent bar)");
    expect(!geom.GetNamedBoolean(L"satellite", true),
           "[Clean Install] idle state must not emit an empty detached satellite pill");
    for (unsigned i = 0; i < comps.Size(); ++i) {
        const auto cid = comps.GetStringAt(i);
        expect(cid != L"resident", "[Clean Install] idle components must not contain resident");
        expect(cid != L"clipboard", "[Clean Install] idle components must not contain passive clipboard");
    }
    std::puts("[PASS] State 1 (Clean Install) real LyricIsland.exe E2E passed.");
}

void verifyUpgradeState(const fs::path& exePath, const fs::path& root) {
    const fs::path dir = root / L"state2_upgrade";
    fs::create_directories(dir);
    writeTextFile(dir / L"settings.json", R"({
  "IslandKeepVisibleEnabled": true,
  "IslandDualSatellite": true,
  "ClipboardEnabled": true,
  "BrowserMediaEnabled": false,
  "LegacyUpgradeSentinel": "v5-legacy-key"
}
)");

    auto res = launchAndProbeRealExe(exePath, dir, L"upgrade");
    auto cfg = res.state.GetNamedObject(L"settings");
    auto geom = res.state.GetNamedObject(L"islandGeometry");

    expect(cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", false),
           "[Upgrade] explicit IslandKeepVisibleEnabled=true must be preserved across upgrade");
    expect(!cfg.GetNamedBoolean(L"BrowserMediaEnabled", true),
           "[Upgrade] explicit BrowserMediaEnabled=false must be preserved across upgrade");
    expect(!geom.GetNamedBoolean(L"satellite", true),
           "[Upgrade] resident-only idle state must still suppress empty detached satellite pill");
    std::puts("[PASS] State 2 (Upgrade) real LyricIsland.exe E2E passed.");
}

void verifyCorruptedConfigState(const fs::path& exePath, const fs::path& root) {
    const fs::path dir = root / L"state3_corrupted_config";
    fs::create_directories(dir);
    const fs::path settingsFile = dir / L"settings.json";
    constexpr std::string_view kBrokenJson = "{broken json";
    writeTextFile(settingsFile, kBrokenJson);

    auto res = launchAndProbeRealExe(exePath, dir, L"corrupted");
    auto cfg = res.state.GetNamedObject(L"settings");
    auto geom = res.state.GetNamedObject(L"islandGeometry");

    expect(!cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", true),
           "[Corrupted Config] must safely degrade to IslandKeepVisibleEnabled=false");
    expect(!geom.GetNamedBoolean(L"satellite", true),
           "[Corrupted Config] must safely degrade without emitting empty satellite pill");
    expect(fs::exists(settingsFile) && readTextFile(settingsFile) == kBrokenJson,
           "[Corrupted Config] must preserve the original corrupted settings.json file without clobbering");
    std::puts("[PASS] State 3 (Corrupted Config) real LyricIsland.exe E2E passed.");
}

} // namespace

int main() {
    winrt::init_apartment();
    try {
        fs::path exePath(DOTISLE_LYRICISLAND_EXE);
        exePath.make_preferred();
        expect(fs::exists(exePath), "compiled LyricIsland.exe artifact not found at DOTISLE_LYRICISLAND_EXE");

        TempDirGuard temp{fs::temp_directory_path() / (L"dotisle-proc-e2e-" + uniqueSuffix())};
        fs::create_directories(temp.path);

        verifyCleanInstallState(exePath, temp.path);
        verifyUpgradeState(exePath, temp.path);
        verifyCorruptedConfigState(exePath, temp.path);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[FAIL] %s\n", error.what());
        winrt::uninit_apartment();
        return 1;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "[FAIL] %s\n", winrt::to_string(error.message()).c_str());
        winrt::uninit_apartment();
        return 1;
    } catch (const wchar_t* error) {
        std::fwprintf(stderr, L"[FAIL] %ls\n", error);
        winrt::uninit_apartment();
        return 1;
    }
    winrt::uninit_apartment();
    std::puts("[PASS] All 3 real LyricIsland.exe process-level E2E startup states passed.");
    return 0;
}
