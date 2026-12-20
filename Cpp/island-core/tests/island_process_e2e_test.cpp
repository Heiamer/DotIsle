// Real compiled LyricIsland.exe process-level 3-state E2E CTest:
// 1. Clean Install (empty isolated data directory, no settings.json)
// 2. Upgrade (pre-seeded settings.json with explicit IslandKeepVisibleEnabled=true & legacy keys)
// 3. Corrupted Config (pre-seeded invalid JSON "{broken json", verifying crash-free fallback)
#include "json_util.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using island::json_util::JsonValue;

int gFailures = 0;

bool check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++gFailures;
        return false;
    }
    return true;
}

struct TempDirGuard {
    fs::path dir;

    explicit TempDirGuard(const std::wstring& caseTag) {
        const DWORD pid = GetCurrentProcessId();
        const ULONGLONG tick = GetTickCount64();
        dir = fs::temp_directory_path() /
              (L"dotisle-e2e-" + std::to_wstring(pid) + L"-" + std::to_wstring(tick) + L"-" + caseTag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }

    ~TempDirGuard() {
        if (dir.empty()) return;
        for (int attempt = 0; attempt < 10; ++attempt) {
            std::error_code ec;
            fs::remove_all(dir, ec);
            if (!fs::exists(dir, ec)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
};

struct ProcessGuard {
    PROCESS_INFORMATION pi{};

    ProcessGuard() = default;
    ProcessGuard(const ProcessGuard&) = delete;
    ProcessGuard& operator=(const ProcessGuard&) = delete;

    void stop() {
        if (pi.hProcess) {
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
                TerminateProcess(pi.hProcess, 0);
                WaitForSingleObject(pi.hProcess, 3000);
            }
            CloseHandle(pi.hProcess);
            pi.hProcess = nullptr;
        }
        if (pi.hThread) {
            CloseHandle(pi.hThread);
            pi.hThread = nullptr;
        }
    }

    ~ProcessGuard() { stop(); }
};

std::vector<wchar_t> buildChildEnvironment(const std::vector<std::pair<std::wstring, std::wstring>>& overrides) {
    std::vector<std::pair<std::wstring, std::wstring>> entries;
    if (LPWCH raw = GetEnvironmentStringsW()) {
        for (const wchar_t* p = raw; *p != L'\0'; p += wcslen(p) + 1) {
            std::wstring_view entry(p);
            const size_t eq = entry.find(L'=');
            if (eq == std::wstring_view::npos || eq == 0) continue;
            entries.emplace_back(std::wstring(entry.substr(0, eq)), std::wstring(entry.substr(eq + 1)));
        }
        FreeEnvironmentStringsW(raw);
    }

    for (const auto& [k, v] : overrides) {
        bool replaced = false;
        for (auto& existing : entries) {
            if (_wcsicmp(existing.first.c_str(), k.c_str()) == 0) {
                existing.second = v;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            entries.emplace_back(k, v);
        }
    }

    std::sort(entries.begin(), entries.end(),
              [](const auto& a, const auto& b) { return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0; });

    std::vector<wchar_t> block;
    for (const auto& [k, v] : entries) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

bool launchIslandProcess(const fs::path& exePath, const fs::path& dataDir, const std::wstring& pipeName,
                         ProcessGuard& guard) {
    std::wstring cmdLine = L"\"" + exePath.wstring() + L"\" --demo --data-dir \"" + dataDir.wstring() + L"\"";
    auto envBlock = buildChildEnvironment({
        {L"LYRICISLAND_TEST_PIPE", pipeName},
        {L"DOTISLE_TEST_STORE", L"1"},
        {L"DOTISLE_POC_MEDIA", L"0"},
        {L"DOTISLE_SKIP_STARTUP", L"1"},
        {L"LYRICISLAND_NATIVE_DATA", dataDir.wstring()},
    });

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    const std::wstring workDir = exePath.parent_path().wstring();
    const BOOL ok = CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT,
                                   envBlock.data(), workDir.c_str(), &si, &guard.pi);
    if (!ok) {
        std::fprintf(stderr, "[FAIL] CreateProcessW failed (err=%lu) for %ls\n", GetLastError(), exePath.c_str());
        return false;
    }
    return true;
}

std::optional<std::string> sendPipeCommand(const std::wstring& pipeName, std::string_view payload, HANDLE hProcess,
                                           int timeoutMs) {
    const std::wstring fullPath = L"\\\\.\\pipe\\" + pipeName;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    HANDLE pipe = INVALID_HANDLE_VALUE;
    while (std::chrono::steady_clock::now() < deadline) {
        if (WaitForSingleObject(hProcess, 0) != WAIT_TIMEOUT) {
            DWORD exitCode = 0;
            GetExitCodeProcess(hProcess, &exitCode);
            std::fprintf(stderr, "[FAIL] LyricIsland.exe exited prematurely (code=0x%08lX)\n", exitCode);
            return std::nullopt;
        }
        pipe = CreateFileW(fullPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        const DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(fullPath.c_str(), 150);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    if (pipe == INVALID_HANDLE_VALUE) {
        std::fprintf(stderr, "[FAIL] Timed out connecting to named pipe %ls\n", fullPath.c_str());
        return std::nullopt;
    }

    std::string wire(payload);
    if (wire.empty() || wire.back() != '\n') wire.push_back('\n');

    size_t writtenTotal = 0;
    while (writtenTotal < wire.size()) {
        DWORD written = 0;
        if (!WriteFile(pipe, wire.data() + writtenTotal, static_cast<DWORD>(wire.size() - writtenTotal), &written,
                       nullptr) ||
            written == 0) {
            CloseHandle(pipe);
            return std::nullopt;
        }
        writtenTotal += written;
    }

    std::string response;
    char buf[4096];
    while (true) {
        DWORD readBytes = 0;
        if (!ReadFile(pipe, buf, sizeof(buf), &readBytes, nullptr) || readBytes == 0) break;
        response.append(buf, readBytes);
        if (response.find('\n') != std::string::npos) break;
    }
    CloseHandle(pipe);
    const auto nl = response.find('\n');
    if (nl != std::string::npos) response.resize(nl);
    return response;
}

void shutdownGracefullyOrTerminate(const std::wstring& pipeName, ProcessGuard& guard) {
    if (!guard.pi.hProcess) return;
    if (WaitForSingleObject(guard.pi.hProcess, 0) == WAIT_TIMEOUT) {
        (void)sendPipeCommand(pipeName, R"({"version":1,"command":"exit"})", guard.pi.hProcess, 1000);
        WaitForSingleObject(guard.pi.hProcess, 1500);
    }
    guard.stop();
}

void writeUtf8File(const fs::path& filePath, std::string_view content) {
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
}

std::string readUtf8File(const fs::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void runCleanInstallCase(const fs::path& exePath) {
    TempDirGuard tmp(L"clean");
    const std::wstring pipeName = L"LyricIsland.Settings.test.cpp.e2e.clean." + std::to_wstring(GetCurrentProcessId());
    ProcessGuard proc;

    if (!check(launchIslandProcess(exePath, tmp.dir, pipeName, proc), "clean: CreateProcessW launches LyricIsland.exe"))
        return;

    auto stateRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"state"})", proc.pi.hProcess, 15000);
    if (!check(stateRaw.has_value(), "clean: named pipe responded to state command")) {
        shutdownGracefullyOrTerminate(pipeName, proc);
        return;
    }

    // Observe stability window: process must remain alive without crash.
    check(WaitForSingleObject(proc.pi.hProcess, 600) == WAIT_TIMEOUT,
          "clean: LyricIsland.exe stays alive during observation window");

    auto pingRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"ping"})", proc.pi.hProcess, 3000);
    check(pingRaw.has_value() && pingRaw->find("\"success\":true") != std::string::npos,
          "clean: LyricIsland.exe remains responsive to ping after observation window");

    // Verify concurrent clients: hold one persistent pipe handle open (like LyricIsland.Center.exe)
    // and ensure a second client can still connect and receive a valid ping response without starvation.
    {
        const std::wstring fullPath = L"\\\\.\\pipe\\" + pipeName;
        HANDLE persistentPipe =
            CreateFileW(fullPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        const bool openedPersistent = persistentPipe != INVALID_HANDLE_VALUE;
        check(openedPersistent, "clean: opened persistent named pipe connection");
        if (openedPersistent) {
            const std::string pingMsg = "{\"version\":1,\"command\":\"ping\"}\n";
            DWORD written = 0;
            char replyBuf[512]{};
            DWORD readBytes = 0;
            const bool persistentOk =
                WriteFile(persistentPipe, pingMsg.data(), static_cast<DWORD>(pingMsg.size()), &written, nullptr) &&
                ReadFile(persistentPipe, replyBuf, sizeof(replyBuf) - 1, &readBytes, nullptr) && readBytes > 0 &&
                std::string_view(replyBuf, readBytes).find("\"success\":true") != std::string_view::npos;
            check(persistentOk, "clean: persistent client received ping reply and kept pipe open");

            auto concurrentPing =
                sendPipeCommand(pipeName, R"({"version":1,"command":"ping"})", proc.pi.hProcess, 3000);
            check(concurrentPing.has_value() && concurrentPing->find("\"success\":true") != std::string::npos,
                  "clean: second concurrent client succeeds while persistent client holds pipe open");
            CloseHandle(persistentPipe);
        }
    }

    auto parsed = island::json_util::parseJson(*stateRaw);
    if (check(parsed.has_value() && parsed->isObject(), "clean: state response is valid JSON object")) {
        const JsonValue* ok = parsed->find("success");
        check(ok && ok->isBool() && ok->asBool(), "clean: state.success == true");

        const JsonValue* settings = parsed->find("settings");
        if (check(settings && settings->isObject(), "clean: state.settings object present")) {
            const JsonValue* keepVisible = settings->find("IslandKeepVisibleEnabled");
            check(keepVisible && keepVisible->isBool() && !keepVisible->asBool(),
                  "clean: default IslandKeepVisibleEnabled == false (auto-hide when idle)");
        }

        const JsonValue* geom = parsed->find("islandGeometry");
        if (check(geom && geom->isObject(), "clean: state.islandGeometry object present")) {
            const JsonValue* sat = geom->find("satellite");
            check(sat && sat->isBool() && !sat->asBool(), "clean: no empty satellite pill on clean install");
        }

        const JsonValue* lastErr = parsed->find("lastError");
        check(!lastErr || lastErr->isNull(), "clean: lastError is null");
    }

    shutdownGracefullyOrTerminate(pipeName, proc);
}

void runUpgradeCase(const fs::path& exePath) {
    TempDirGuard tmp(L"upgrade");
    const fs::path settingsPath = tmp.dir / L"settings.json";
    writeUtf8File(settingsPath, R"({
        "IslandKeepVisibleEnabled": true,
        "BrowserMediaEnabled": false,
        "IgnoredSources": ["Browser"],
        "LegacyRemovedKey": "v5.5-sentinel",
        "DesktopWidgetMaterial": "m3eLight",
        "WidgetMaterial": "m3eDark",
        "DesktopWidgets": [{"id":"dw-1","material":"m3eDark"}],
        "OverviewWidgets": [{"id":"ov-1","material":"m3eLight"}],
        "TaskbarDockAlign": "InvalidAlign",
        "HiddenDisplay": "InvalidHidden",
        "Motion": {"Radius": 24, "Spring": null},
        "MusicCustomLayout": {"barStyle": "Segmented"},
        "FileShelf": {"transferMode": "move", "autoExpireMinutes": 45, "showPreviewBadge": false}
    })");

    const std::wstring pipeName =
        L"LyricIsland.Settings.test.cpp.e2e.upgrade." + std::to_wstring(GetCurrentProcessId());
    ProcessGuard proc;

    if (!check(launchIslandProcess(exePath, tmp.dir, pipeName, proc),
               "upgrade: CreateProcessW launches LyricIsland.exe"))
        return;

    auto stateRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"state"})", proc.pi.hProcess, 15000);
    if (!check(stateRaw.has_value(), "upgrade: named pipe responded to state command")) {
        shutdownGracefullyOrTerminate(pipeName, proc);
        return;
    }

    check(WaitForSingleObject(proc.pi.hProcess, 600) == WAIT_TIMEOUT,
          "upgrade: LyricIsland.exe stays alive during observation window");

    auto pingRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"ping"})", proc.pi.hProcess, 3000);
    check(pingRaw.has_value() && pingRaw->find("\"success\":true") != std::string::npos,
          "upgrade: LyricIsland.exe remains responsive to ping after observation window");

    auto parsed = island::json_util::parseJson(*stateRaw);
    if (check(parsed.has_value() && parsed->isObject(), "upgrade: state response is valid JSON object")) {
        const JsonValue* ok = parsed->find("success");
        check(ok && ok->isBool() && ok->asBool(), "upgrade: state.success == true");

        const JsonValue* settings = parsed->find("settings");
        if (check(settings && settings->isObject(), "upgrade: state.settings object present")) {
            const JsonValue* keepVisible = settings->find("IslandKeepVisibleEnabled");
            check(keepVisible && keepVisible->isBool() && keepVisible->asBool(),
                  "upgrade: explicit IslandKeepVisibleEnabled == true preserved");

            const JsonValue* browserMedia = settings->find("BrowserMediaEnabled");
            check(browserMedia && browserMedia->isBool() && !browserMedia->asBool(),
                  "upgrade: explicit BrowserMediaEnabled == false preserved");

            const JsonValue* dwMat = settings->find("DesktopWidgetMaterial");
            check(dwMat && dwMat->isString() && dwMat->asString() == "couiLight",
                  "upgrade: DesktopWidgetMaterial migrated m3eLight -> couiLight");

            const JsonValue* wMat = settings->find("WidgetMaterial");
            check(wMat && wMat->isString() && wMat->asString() == "couiDark",
                  "upgrade: WidgetMaterial migrated m3eDark -> couiDark");

            const JsonValue* dockAlign = settings->find("TaskbarDockAlign");
            check(dockAlign && dockAlign->isString() && dockAlign->asString() == "Auto",
                  "upgrade: invalid TaskbarDockAlign falls back to Auto");

            const JsonValue* hiddenDisp = settings->find("HiddenDisplay");
            check(hiddenDisp && hiddenDisp->isString() && hiddenDisp->asString() == "Strip",
                  "upgrade: invalid HiddenDisplay falls back to Strip");

            const JsonValue* motion = settings->find("Motion");
            if (check(motion && motion->isObject(), "upgrade: Motion object deep-merged")) {
                const JsonValue* radius = motion->find("Radius");
                const JsonValue* duration = motion->find("Duration");
                check(radius && radius->isNumber() && radius->asNumber() == 24.0,
                      "upgrade: Motion.Radius override preserved");
                check(duration && duration->isNumber() && duration->asNumber() == 480.0,
                      "upgrade: Motion.Duration default preserved by deep merge");
            }

            const JsonValue* layout = settings->find("MusicCustomLayout");
            if (check(layout && layout->isObject(), "upgrade: partial MusicCustomLayout deep-merged")) {
                const JsonValue* barStyle = layout->find("barStyle");
                check(barStyle && barStyle->isString() && barStyle->asString() == "Segmented",
                      "upgrade: partial MusicCustomLayout.barStyle preserved");
            }
        }

        const JsonValue* lastErr = parsed->find("lastError");
        check(!lastErr || lastErr->isNull(), "upgrade: lastError is null with legacy keys and Motion.Spring=null");
    }

    // Verify shelfSetMode preserves all FileShelf fields (including showPreviewBadge=false and ttlMinutes=45).
    auto modeResp = sendPipeCommand(pipeName, R"({"version":1,"command":"shelfSetMode","payload":{"mode":"copy"}})",
                                    proc.pi.hProcess, 3000);
    if (check(modeResp.has_value(), "upgrade: shelfSetMode responded")) {
        auto mp = island::json_util::parseJson(*modeResp);
        const JsonValue* shelf = mp ? mp->find("shelf") : nullptr;
        if (check(shelf && shelf->isObject(), "upgrade: shelfSetMode returned shelf snapshot")) {
            const JsonValue* mode = shelf->find("mode");
            const JsonValue* ttl = shelf->find("ttlMinutes");
            const JsonValue* badge = shelf->find("showPreviewBadge");
            check(mode && mode->isString() && mode->asString() == "copy", "upgrade: shelfSetMode updated mode to copy");
            check(ttl && ttl->isNumber() && ttl->asNumber() == 45.0,
                  "upgrade: shelfSetMode preserved legacy-migrated ttlMinutes=45");
            check(badge && badge->isBool() && !badge->asBool(),
                  "upgrade: shelfSetMode preserved showPreviewBadge=false");
        }
    }

    // Verify setUnreadInboxConfig persists autoMarkReadOnClick and filter flags.
    auto inboxResp = sendPipeCommand(
        pipeName,
        R"({"version":1,"command":"setUnreadInboxConfig","payload":{"maxItems":150,"autoMarkReadOnClick":false,"includeIm":false}})",
        proc.pi.hProcess, 3000);
    if (check(inboxResp.has_value(), "upgrade: setUnreadInboxConfig responded")) {
        auto ip = island::json_util::parseJson(*inboxResp);
        const JsonValue* inbox = ip ? ip->find("unreadInbox") : nullptr;
        if (check(inbox && inbox->isObject(), "upgrade: setUnreadInboxConfig returned unreadInbox snapshot")) {
            const JsonValue* autoMark = inbox->find("autoMarkReadOnClick");
            const JsonValue* includeIm = inbox->find("includeIm");
            check(autoMark && autoMark->isBool() && !autoMark->asBool(),
                  "upgrade: setUnreadInboxConfig persisted autoMarkReadOnClick=false");
            check(includeIm && includeIm->isBool() && !includeIm->asBool(),
                  "upgrade: setUnreadInboxConfig persisted includeIm=false");
        }
    }

    // Verify disk settings.json kept migrated couiLight/couiDark after C++ writes.
    const std::string diskSettings = readUtf8File(settingsPath);
    check(diskSettings.find("\"couiLight\"") != std::string::npos &&
              diskSettings.find("\"couiDark\"") != std::string::npos &&
              diskSettings.find("\"m3eLight\"") == std::string::npos &&
              diskSettings.find("\"m3eDark\"") == std::string::npos,
          "upgrade: disk settings.json persists couiLight/couiDark with zero m3e leftovers");

    shutdownGracefullyOrTerminate(pipeName, proc);
}

void runCorruptedConfigCase(const fs::path& exePath) {
    TempDirGuard tmp(L"corrupted");
    constexpr std::string_view kBrokenJson = "{broken json";
    const fs::path settingsPath = tmp.dir / L"settings.json";
    writeUtf8File(settingsPath, kBrokenJson);

    const std::wstring pipeName =
        L"LyricIsland.Settings.test.cpp.e2e.corrupted." + std::to_wstring(GetCurrentProcessId());
    ProcessGuard proc;

    if (!check(launchIslandProcess(exePath, tmp.dir, pipeName, proc),
               "corrupted: CreateProcessW launches LyricIsland.exe"))
        return;

    auto stateRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"state"})", proc.pi.hProcess, 15000);
    if (!check(stateRaw.has_value(), "corrupted: named pipe responded to state command")) {
        shutdownGracefullyOrTerminate(pipeName, proc);
        return;
    }

    check(WaitForSingleObject(proc.pi.hProcess, 600) == WAIT_TIMEOUT,
          "corrupted: LyricIsland.exe stays alive during observation window");

    auto pingRaw = sendPipeCommand(pipeName, R"({"version":1,"command":"ping"})", proc.pi.hProcess, 3000);
    check(pingRaw.has_value() && pingRaw->find("\"success\":true") != std::string::npos,
          "corrupted: LyricIsland.exe remains responsive to ping after observation window");

    auto parsed = island::json_util::parseJson(*stateRaw);
    if (check(parsed.has_value() && parsed->isObject(), "corrupted: state response is valid JSON object")) {
        const JsonValue* ok = parsed->find("success");
        check(ok && ok->isBool() && ok->asBool(), "corrupted: state.success == true");

        const JsonValue* settings = parsed->find("settings");
        if (check(settings && settings->isObject(), "corrupted: state.settings object present")) {
            const JsonValue* keepVisible = settings->find("IslandKeepVisibleEnabled");
            check(keepVisible && keepVisible->isBool() && !keepVisible->asBool(),
                  "corrupted: safely falls back to IslandKeepVisibleEnabled == false");
        }

        const JsonValue* geom = parsed->find("islandGeometry");
        if (check(geom && geom->isObject(), "corrupted: state.islandGeometry object present")) {
            const JsonValue* sat = geom->find("satellite");
            check(sat && sat->isBool() && !sat->asBool(), "corrupted: no empty satellite pill on fallback");
        }

        const JsonValue* lastErr = parsed->find("lastError");
        check(lastErr && lastErr->isString() && !lastErr->asString().empty(),
              "corrupted: lastError surfaces settings.json read failure");
    }

    check(readUtf8File(settingsPath) == kBrokenJson,
          "corrupted: original broken settings.json preserved intact on disk");

    shutdownGracefullyOrTerminate(pipeName, proc);
}

} // namespace

int main() {
#ifndef DOTISLE_LYRICISLAND_EXE
    std::fprintf(stderr, "[FAIL] DOTISLE_LYRICISLAND_EXE macro was not injected by CMake\n");
    return 1;
#else
    fs::path exePath(DOTISLE_LYRICISLAND_EXE);
    exePath.make_preferred();
    if (!check(fs::is_regular_file(exePath), "injected LyricIsland.exe binary exists")) {
        std::fprintf(stderr, "Missing executable: %ls\n", exePath.c_str());
        return 1;
    }

    runCleanInstallCase(exePath);
    runUpgradeCase(exePath);
    runCorruptedConfigCase(exePath);

    if (gFailures != 0) {
        std::fprintf(stderr, "[SUMMARY] island_process_e2e_test: %d check(s) failed.\n", gFailures);
        return 1;
    }
    std::puts("[PASS] island_process_e2e_test: Clean Install, Upgrade, and Corrupted Config 3-state E2E passed.");
    return 0;
#endif
}
