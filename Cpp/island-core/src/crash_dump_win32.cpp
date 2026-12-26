#include "crash_dump_win32.h"

#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace island::crash_dump {

namespace {

// Minimal ABI-compatible definitions for dynamically loaded dbghelp.dll!MiniDumpWriteDump.
struct MiniDumpExceptionInfo {
    DWORD ThreadId;
    PEXCEPTION_POINTERS ExceptionPointers;
    BOOL ClientPointers;
};

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
    HANDLE hProcess,
    DWORD ProcessId,
    HANDLE hFile,
    ULONG DumpType,
    const MiniDumpExceptionInfo* ExceptionParam,
    const void* UserStreamParam,
    const void* CallbackParam);

constexpr ULONG kMiniDumpNormal = 0x00000000u;
constexpr ULONG kMiniDumpWithIndirectlyReferencedMemory = 0x00000040u;
constexpr ULONG kMiniDumpWithUnloadedModules = 0x00000020u;
constexpr ULONG kMiniDumpWithThreadInfo = 0x00001000u;

constexpr std::size_t kDirBufChars = 1024u;
wchar_t g_crashDir[kDirBufChars]{};
std::atomic<bool> g_dirReady{false};
std::atomic<bool> g_installed{false};
std::atomic_flag g_inCrashHandler = ATOMIC_FLAG_INIT;
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;

std::int64_t systemTimeToUnixEpoch(const SYSTEMTIME& st) noexcept {
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    constexpr std::uint64_t kEpochDiff100Ns = 116444736000000000ULL;
    if (ui.QuadPart < kEpochDiff100Ns) return 0;
    return static_cast<std::int64_t>((ui.QuadPart - kEpochDiff100Ns) / 10000000ULL);
}

void writeSummaryFileRaw(const wchar_t* path, const char* data, DWORD len) noexcept {
    if (!path || !data || len == 0) return;
    HANDLE hFile = CreateFileW(
        path,
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(hFile, data, len, &written, nullptr);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
}

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* ep) noexcept {
    if (g_inCrashHandler.test_and_set(std::memory_order_acq_rel)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (g_dirReady.load(std::memory_order_acquire) && g_crashDir[0] != L'\0') {
        CreateDirectoryW(g_crashDir, nullptr);

        SYSTEMTIME st{};
        GetSystemTime(&st);
        const DWORD pid = GetCurrentProcessId();
        const DWORD tid = GetCurrentThreadId();
        const std::int64_t epoch = systemTimeToUnixEpoch(st);

        wchar_t baseNameW[96]{};
        std::swprintf(
            baseNameW, ARRAYSIZE(baseNameW),
            L"dotisle-crash-%04u%02u%02u-%02u%02u%02u-pid%lu",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(pid));

        char baseNameA[96]{};
        std::snprintf(
            baseNameA, sizeof(baseNameA),
            "dotisle-crash-%04u%02u%02u-%02u%02u%02u-pid%lu",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(pid));

        wchar_t dmpPath[kDirBufChars + 128]{};
        wchar_t summaryPath[kDirBufChars + 128]{};
        std::swprintf(dmpPath, ARRAYSIZE(dmpPath), L"%ls\\%ls.dmp", g_crashDir, baseNameW);
        std::swprintf(summaryPath, ARRAYSIZE(summaryPath), L"%ls\\%ls.json", g_crashDir, baseNameW);

        bool dumpWritten = false;
        std::uint64_t dumpBytes = 0;

        HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dbghelp) {
            auto* rawProc = reinterpret_cast<void*>(
                GetProcAddress(dbghelp, "MiniDumpWriteDump"));
            auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(rawProc);
            if (writeDump) {
                HANDLE hDump = CreateFileW(
                    dmpPath,
                    GENERIC_WRITE,
                    FILE_SHARE_READ,
                    nullptr,
                    CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL,
                    nullptr);
                if (hDump != INVALID_HANDLE_VALUE) {
                    MiniDumpExceptionInfo mei{};
                    mei.ThreadId = tid;
                    mei.ExceptionPointers = ep;
                    mei.ClientPointers = FALSE;
                    const ULONG dumpType =
                        kMiniDumpNormal |
                        kMiniDumpWithIndirectlyReferencedMemory |
                        kMiniDumpWithUnloadedModules |
                        kMiniDumpWithThreadInfo;
                    const BOOL ok = writeDump(
                        GetCurrentProcess(),
                        pid,
                        hDump,
                        dumpType,
                        ep ? &mei : nullptr,
                        nullptr,
                        nullptr);
                    LARGE_INTEGER fileSize{};
                    if (ok && GetFileSizeEx(hDump, &fileSize) && fileSize.QuadPart > 0) {
                        dumpWritten = true;
                        dumpBytes = static_cast<std::uint64_t>(fileSize.QuadPart);
                    }
                    FlushFileBuffers(hDump);
                    CloseHandle(hDump);
                    if (!dumpWritten) {
                        DeleteFileW(dmpPath);
                    }
                }
            }
            FreeLibrary(dbghelp);
        }

        const std::uint32_t exCode =
            (ep && ep->ExceptionRecord) ? static_cast<std::uint32_t>(ep->ExceptionRecord->ExceptionCode) : 0u;
        const std::uint64_t exAddr =
            (ep && ep->ExceptionRecord) ? reinterpret_cast<std::uint64_t>(ep->ExceptionRecord->ExceptionAddress) : 0u;

        char summaryJson[768]{};
        const int jsonLen = std::snprintf(
            summaryJson, sizeof(summaryJson),
            "{\"schemaVersion\":1,\"appVersion\":\"5.6.4\",\"timestampEpoch\":%lld,"
            "\"timestampUtc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\","
            "\"processId\":%lu,\"threadId\":%lu,"
            "\"exceptionCode\":\"0x%08X\",\"exceptionName\":\"%.*s\","
            "\"exceptionAddress\":\"0x%016llX\","
            "\"dumpFile\":%s%s%s,\"dumpBytes\":%llu,\"dumpWritten\":%s}\n",
            static_cast<long long>(epoch),
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(pid),
            static_cast<unsigned long>(tid),
            static_cast<unsigned>(exCode),
            static_cast<int>(crash_dump_core::exceptionCodeName(exCode).size()),
            crash_dump_core::exceptionCodeName(exCode).data(),
            static_cast<unsigned long long>(exAddr),
            dumpWritten ? "\"" : "",
            dumpWritten ? baseNameA : "null",
            dumpWritten ? ".dmp\"" : "",
            static_cast<unsigned long long>(dumpBytes),
            dumpWritten ? "true" : "false");
        if (jsonLen > 0) {
            const DWORD capped = static_cast<DWORD>(
                jsonLen < static_cast<int>(sizeof(summaryJson)) ? jsonLen : static_cast<int>(sizeof(summaryJson) - 1));
            writeSummaryFileRaw(summaryPath, summaryJson, capped);
        }
    }

    if (g_previousFilter && g_previousFilter != &unhandledExceptionFilter) {
        return g_previousFilter(ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

void setCrashDirectory(const std::filesystem::path& crashesDirectory) noexcept {
    try {
        if (crashesDirectory.empty()) return;
        std::wstring wide = crashesDirectory.wstring();
        while (wide.size() > 3 && (wide.back() == L'\\' || wide.back() == L'/')) {
            wide.pop_back();
        }
        if (wide.empty() || wide.size() >= kDirBufChars) return;
        g_dirReady.store(false, std::memory_order_release);
        std::wmemcpy(g_crashDir, wide.c_str(), wide.size());
        g_crashDir[wide.size()] = L'\0';
        g_dirReady.store(true, std::memory_order_release);
        std::error_code ec;
        if (std::filesystem::exists(crashesDirectory, ec) && !ec) {
            crash_dump_core::rotateCrashDirectory(crashesDirectory);
        }
    } catch (...) {}
}

void install(const std::filesystem::path& dataDirectory) noexcept {
    if (!dataDirectory.empty()) {
        setCrashDirectory(dataDirectory / L"crashes");
    }
    bool expected = false;
    if (g_installed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        g_previousFilter = SetUnhandledExceptionFilter(&unhandledExceptionFilter);
    }
}

std::filesystem::path currentCrashDirectory() {
    if (!g_dirReady.load(std::memory_order_acquire) || g_crashDir[0] == L'\0') {
        return {};
    }
    return std::filesystem::path(g_crashDir);
}

} // namespace island::crash_dump
