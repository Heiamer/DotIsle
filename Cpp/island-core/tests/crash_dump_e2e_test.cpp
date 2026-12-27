#include "crash_dump_win32.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr DWORD kTestCrashExceptionCode = 0xE0444F54u; // Custom non-continuable exception ("DOT")
constexpr const wchar_t* kEnvCrashDir = L"DOTISLE_CRASH_E2E_DIR";

int g_checksPassed = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
    ++g_checksPassed;
}

uint32_t readLe32(const std::vector<uint8_t>& buf, size_t offset) noexcept {
    return static_cast<uint32_t>(buf[offset]) |
           (static_cast<uint32_t>(buf[offset + 1]) << 8u) |
           (static_cast<uint32_t>(buf[offset + 2]) << 16u) |
           (static_cast<uint32_t>(buf[offset + 3]) << 24u);
}

int runChildCrashMode() {
    // Suppress Windows crash dialogs / WER popups so the process terminates immediately after
    // our SetUnhandledExceptionFilter writes the real Minidump and returns EXCEPTION_CONTINUE_SEARCH.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif

    wchar_t dirBuf[1024]{};
    const DWORD len = GetEnvironmentVariableW(kEnvCrashDir, dirBuf, ARRAYSIZE(dirBuf));
    if (len == 0 || len >= ARRAYSIZE(dirBuf)) {
        std::fprintf(stderr, "child: missing %ls\n", kEnvCrashDir);
        return 2;
    }

    island::crash_dump::install(std::filesystem::path(dirBuf));
    RaiseException(kTestCrashExceptionCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    return 99;
}

struct ScopedTempDirCleanup {
    std::filesystem::path dir;
    ~ScopedTempDirCleanup() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }
};

std::string readTextFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> readBinaryFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--child-crash") == 0) {
        return runChildCrashMode();
    }

    const std::filesystem::path dataDir =
        std::filesystem::temp_directory_path() /
        (L"dotisle-crash-e2e-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(dataDir, ec);
    std::filesystem::create_directories(dataDir, ec);
    expect(!ec && std::filesystem::exists(dataDir, ec), "created isolated temp dataDir");
    ScopedTempDirCleanup cleanup{dataDir};

    expect(SetEnvironmentVariableW(kEnvCrashDir, dataDir.wstring().c_str()) != FALSE,
           "set DOTISLE_CRASH_E2E_DIR for child process");
#if defined(__SANITIZE_ADDRESS__)
    // Under MSVC ASan (/fsanitize=address), allow the process's own SetUnhandledExceptionFilter
    // to run cleanly and preserve the real unhandled exception exit code in the child process.
    SetEnvironmentVariableW(L"ASAN_OPTIONS", L"handle_segv=0:allow_user_segv_handler=1:detect_leaks=0");
#endif

    wchar_t exePath[MAX_PATH * 2]{};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    expect(exeLen > 0 && exeLen < ARRAYSIZE(exePath), "resolved current test executable path");

    std::wstring cmdLine = std::wstring(L"\"") + exePath + L"\" --child-crash";
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        exePath,
        mutableCmd.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        nullptr,
        &si,
        &pi);
    expect(created != FALSE, "spawned real Windows child process for crash dump E2E");

    const DWORD childPid = pi.dwProcessId;
    const DWORD waitRes = WaitForSingleObject(pi.hProcess, 30000);
    expect(waitRes == WAIT_OBJECT_0, "child process exited within 30s timeout");

    DWORD exitCode = 0;
    expect(GetExitCodeProcess(pi.hProcess, &exitCode) != FALSE, "queried child process exit code");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    expect(exitCode == kTestCrashExceptionCode,
           "child process terminated with exact unhandled exception code 0xE0444F54");

    const std::filesystem::path crashDir = dataDir / L"crashes";
    expect(std::filesystem::exists(crashDir, ec) && std::filesystem::is_directory(crashDir, ec),
           "crash handler created crashes/ directory");

    const std::string pidTag = "-pid" + std::to_string(static_cast<unsigned long>(childPid));
    std::filesystem::path realDmpPath;
    std::filesystem::path realSummaryPath;
    for (const auto& entry : std::filesystem::directory_iterator(crashDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (name.find(pidTag) == std::string::npos) continue;
        if (name.ends_with(".dmp")) {
            realDmpPath = entry.path();
        } else if (name.ends_with(".json")) {
            realSummaryPath = entry.path();
        }
    }

    expect(!realDmpPath.empty(), "real .dmp file generated by MiniDumpWriteDump for child PID");
    expect(!realSummaryPath.empty(), "real .json summary generated by unhandledExceptionFilter for child PID");

    // Verify genuine Windows MINIDUMP_HEADER (32 bytes) and stream directory bounds.
    const std::vector<uint8_t> dmpBytes = readBinaryFile(realDmpPath);
    expect(dmpBytes.size() >= 1024u, "real minidump file has non-trivial size (>= 1024 bytes)");
    expect(dmpBytes[0] == 'M' && dmpBytes[1] == 'D' && dmpBytes[2] == 'M' && dmpBytes[3] == 'P',
           "minidump header starts with authentic MDMP signature");
    const uint32_t version = readLe32(dmpBytes, 4u);
    const uint32_t numberOfStreams = readLe32(dmpBytes, 8u);
    const uint32_t streamDirectoryRva = readLe32(dmpBytes, 12u);
    const uint32_t timeDateStamp = readLe32(dmpBytes, 20u);
    expect((version & 0xFFFFu) == 0xA793u, "minidump header version matches Windows MINIDUMP_VERSION (0xA793)");
    expect(numberOfStreams > 0u, "minidump contains at least one stream");
    expect(streamDirectoryRva >= 32u, "minidump stream directory RVA starts after 32-byte header");
    expect(static_cast<uint64_t>(streamDirectoryRva) + static_cast<uint64_t>(numberOfStreams) * 12ULL <= dmpBytes.size(),
           "minidump stream directory fits cleanly within actual file size");
    expect(timeDateStamp > 0u, "minidump header records non-zero TimeDateStamp");

    // Verify real crash summary JSON fields.
    const std::string summaryJson = readTextFile(realSummaryPath);
    expect(!summaryJson.empty(), "summary JSON file is non-empty");
    expect(summaryJson.find("\"schemaVersion\":1") != std::string::npos, "summary JSON contains schemaVersion:1");
    expect(summaryJson.find("\"dumpWritten\":true") != std::string::npos, "summary JSON records dumpWritten:true");
    expect(summaryJson.find("\"exceptionCode\":\"0xE0444F54\"") != std::string::npos,
           "summary JSON records exact exceptionCode 0xE0444F54");
    expect(summaryJson.find("\"processId\":" + std::to_string(static_cast<unsigned long>(childPid))) != std::string::npos,
           "summary JSON records exact child processId");
    expect(summaryJson.find("\"dumpFile\":\"" + realDmpPath.filename().string() + "\"") != std::string::npos,
           "summary JSON records matching .dmp filename");
    expect(summaryJson.find("\"dumpBytes\":" + std::to_string(dmpBytes.size())) != std::string::npos,
           "summary JSON records exact .dmp byte size");

    const size_t epochPos = summaryJson.find("\"timestampEpoch\":");
    expect(epochPos != std::string::npos, "summary JSON contains timestampEpoch");
    const long long parsedEpoch = std::strtoll(summaryJson.c_str() + epochPos + std::strlen("\"timestampEpoch\":"), nullptr, 10);
    expect(parsedEpoch > 1700000000LL, "summary JSON timestampEpoch is a valid real UTC epoch");
    expect(summaryJson.find("\"timestampUtc\":\"20") != std::string::npos &&
           summaryJson.find("Z\"") != std::string::npos,
           "summary JSON contains valid ISO-8601 UTC timestampUtc");

    // Verify rotation cleanup on crash_dump::setCrashDirectory preserves the newest real crash
    // while pruning older crash files down to kDefaultMaxCrashFiles (5).
    const auto nowFt = std::filesystem::file_time_type::clock::now();
    for (int i = 1; i <= 6; ++i) {
        const std::string stem = "dotisle-crash-20250101-00000" + std::to_string(i) + "-pid" + std::to_string(100 + i);
        const auto oldDmp = crashDir / (stem + ".dmp");
        const auto oldJson = crashDir / (stem + ".json");
        {
            std::ofstream out(oldDmp, std::ios::binary);
            out.write(reinterpret_cast<const char*>(dmpBytes.data()), 64);
        }
        {
            std::ofstream out(oldJson, std::ios::binary);
            out << "{\"schemaVersion\":1,\"exceptionCode\":\"0xC0000005\"}\n";
        }
        const auto oldTs = nowFt - std::chrono::seconds(1000 - i * 10);
        std::filesystem::last_write_time(oldDmp, oldTs, ec);
        std::filesystem::last_write_time(oldJson, oldTs, ec);
    }

    island::crash_dump::setCrashDirectory(crashDir);

    const auto scanAfter = island::crash_dump_core::scanCrashDirectory(crashDir);
    expect(scanAfter.count == island::crash_dump_core::kDefaultMaxCrashFiles,
           "setCrashDirectory rotated crashes/ down to kDefaultMaxCrashFiles (5)");
    expect(std::filesystem::exists(realDmpPath, ec) && std::filesystem::exists(realSummaryPath, ec),
           "rotation preserved the newest real child crash .dmp and .json");
    expect(scanAfter.latestDumpFile == realDmpPath.filename().string(),
           "scanCrashDirectory reports real child crash .dmp as latestDumpFile");
    expect(scanAfter.latestSummaryFile == realSummaryPath.filename().string(),
           "scanCrashDirectory reports real child crash .json as latestSummaryFile");
    expect(!std::filesystem::exists(crashDir / "dotisle-crash-20250101-000001-pid101.dmp", ec) &&
           !std::filesystem::exists(crashDir / "dotisle-crash-20250101-000002-pid102.dmp", ec),
           "oldest excess .dmp files were removed by rotation");

    std::printf("crash_dump_e2e_test: ALL PASS (%d checks, real minidump=%zu bytes, streams=%u)\n",
                g_checksPassed, dmpBytes.size(), static_cast<unsigned>(numberOfStreams));
    return 0;
}
