#include "crash_dump_win32.h"

#include <windows.h>
#include <dbghelp.h>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>

namespace island::crash_dump {

namespace {

// Verify exact Windows ABI layout for MINIDUMP_EXCEPTION_INFORMATION (4-byte packed via pshpack4.h).
static_assert(offsetof(MINIDUMP_EXCEPTION_INFORMATION, ThreadId) == 0);
static_assert(offsetof(MINIDUMP_EXCEPTION_INFORMATION, ExceptionPointers) == 4);
static_assert(offsetof(MINIDUMP_EXCEPTION_INFORMATION, ClientPointers) == 4 + sizeof(PEXCEPTION_POINTERS));

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
    HANDLE hProcess,
    DWORD ProcessId,
    HANDLE hFile,
    MINIDUMP_TYPE DumpType,
    PMINIDUMP_EXCEPTION_INFORMATION ExceptionParam,
    PMINIDUMP_USER_STREAM_INFORMATION UserStreamParam,
    PMINIDUMP_CALLBACK_INFORMATION CallbackParam);

constexpr std::size_t kDirBufChars = 1024u;
constexpr std::size_t kDirSlots = 16u;

// Immutable published directory slots: once a slot pointer is published via
// g_activeCrashDir, its contents are never mutated again, eliminating any
// concurrent read/write race with unhandledExceptionFilter() or currentCrashDirectory().
wchar_t g_crashDirSlots[kDirSlots][kDirBufChars]{};
std::size_t g_dirSlotNext = 0;
std::mutex g_dirWriteMutex;
std::atomic<const wchar_t*> g_activeCrashDir{nullptr};

// Preloaded dbghelp.dll handle and cached MiniDumpWriteDump function pointer.
// Loaded during install() on the normal startup path — never loaded/freed inside
// the unhandled exception filter (avoiding Loader Lock deadlocks and heap corruption).
std::atomic<HMODULE> g_dbghelpModule{nullptr};
std::atomic<MiniDumpWriteDumpFn> g_miniDumpWriteDump{nullptr};

std::atomic<bool> g_installed{false};
std::atomic_flag g_inCrashHandler = ATOMIC_FLAG_INIT;

// Static pre-allocated crash handler buffers (exclusive access guaranteed by g_inCrashHandler).
// Avoids allocating >5 KiB on the crashing thread's stack (critical on STATUS_STACK_OVERFLOW).
wchar_t g_baseNameW[96]{};
char g_baseNameA[96]{};
wchar_t g_dmpPath[kDirBufChars + 128]{};
wchar_t g_summaryPath[kDirBufChars + 128]{};
char g_summaryJson[768]{};

void preloadDbgHelp() noexcept {
    if (g_miniDumpWriteDump.load(std::memory_order_acquire) != nullptr) {
        return;
    }
    HMODULE mod = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) return;
    auto* rawProc = reinterpret_cast<void*>(GetProcAddress(mod, "MiniDumpWriteDump"));
    auto fn = reinterpret_cast<MiniDumpWriteDumpFn>(rawProc);
    if (!fn) {
        FreeLibrary(mod);
        return;
    }
    HMODULE expectedMod = nullptr;
    if (g_dbghelpModule.compare_exchange_strong(expectedMod, mod, std::memory_order_acq_rel)) {
        g_miniDumpWriteDump.store(fn, std::memory_order_release);
    } else {
        FreeLibrary(mod);
    }
}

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

    const wchar_t* crashDir = g_activeCrashDir.load(std::memory_order_acquire);
    if (crashDir && crashDir[0] != L'\0') {
        CreateDirectoryW(crashDir, nullptr);

        SYSTEMTIME st{};
        GetSystemTime(&st);
        const DWORD pid = GetCurrentProcessId();
        const DWORD tid = GetCurrentThreadId();
        const std::int64_t epoch = systemTimeToUnixEpoch(st);

        g_baseNameW[0] = L'\0';
        std::swprintf(
            g_baseNameW, ARRAYSIZE(g_baseNameW),
            L"dotisle-crash-%04u%02u%02u-%02u%02u%02u-pid%lu",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(pid));

        g_baseNameA[0] = '\0';
        std::snprintf(
            g_baseNameA, sizeof(g_baseNameA),
            "dotisle-crash-%04u%02u%02u-%02u%02u%02u-pid%lu",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(pid));

        g_dmpPath[0] = L'\0';
        g_summaryPath[0] = L'\0';
        std::swprintf(g_dmpPath, ARRAYSIZE(g_dmpPath), L"%ls\\%ls.dmp", crashDir, g_baseNameW);
        std::swprintf(g_summaryPath, ARRAYSIZE(g_summaryPath), L"%ls\\%ls.json", crashDir, g_baseNameW);

        bool dumpWritten = false;
        std::uint64_t dumpBytes = 0;

        const MiniDumpWriteDumpFn writeDump = g_miniDumpWriteDump.load(std::memory_order_acquire);
        if (writeDump) {
            HANDLE hDump = CreateFileW(
                g_dmpPath,
                GENERIC_WRITE,
                FILE_SHARE_READ,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (hDump != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = tid;
                mei.ExceptionPointers = ep;
                mei.ClientPointers = FALSE;
                const auto dumpType = static_cast<MINIDUMP_TYPE>(
                    MiniDumpNormal |
                    MiniDumpWithIndirectlyReferencedMemory |
                    MiniDumpWithUnloadedModules |
                    MiniDumpWithThreadInfo);
                BOOL ok = writeDump(
                    GetCurrentProcess(),
                    pid,
                    hDump,
                    dumpType,
                    ep ? &mei : nullptr,
                    nullptr,
                    nullptr);
                if (!ok) {
                    LARGE_INTEGER zeroPos{};
                    if (SetFilePointerEx(hDump, zeroPos, nullptr, FILE_BEGIN) && SetEndOfFile(hDump)) {
                        ok = writeDump(
                            GetCurrentProcess(),
                            pid,
                            hDump,
                            MiniDumpNormal,
                            ep ? &mei : nullptr,
                            nullptr,
                            nullptr);
                    }
                }
                LARGE_INTEGER fileSize{};
                if (ok && GetFileSizeEx(hDump, &fileSize) && fileSize.QuadPart > 0) {
                    dumpWritten = true;
                    dumpBytes = static_cast<std::uint64_t>(fileSize.QuadPart);
                }
                FlushFileBuffers(hDump);
                CloseHandle(hDump);
                if (!dumpWritten) {
                    DeleteFileW(g_dmpPath);
                }
            }
        }

        const std::uint32_t exCode =
            (ep && ep->ExceptionRecord) ? static_cast<std::uint32_t>(ep->ExceptionRecord->ExceptionCode) : 0u;
        const std::uint64_t exAddr =
            (ep && ep->ExceptionRecord) ? reinterpret_cast<std::uint64_t>(ep->ExceptionRecord->ExceptionAddress) : 0u;
        const std::string_view exName = crash_dump_core::exceptionCodeName(exCode);

        g_summaryJson[0] = '\0';
        const int jsonLen = std::snprintf(
            g_summaryJson, sizeof(g_summaryJson),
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
            static_cast<int>(exName.size()),
            exName.data(),
            static_cast<unsigned long long>(exAddr),
            dumpWritten ? "\"" : "",
            dumpWritten ? g_baseNameA : "null",
            dumpWritten ? ".dmp\"" : "",
            static_cast<unsigned long long>(dumpBytes),
            dumpWritten ? "true" : "false");
        if (jsonLen > 0) {
            const DWORD capped = static_cast<DWORD>(
                jsonLen < static_cast<int>(sizeof(g_summaryJson)) ? jsonLen : static_cast<int>(sizeof(g_summaryJson) - 1));
            writeSummaryFileRaw(g_summaryPath, g_summaryJson, capped);
        }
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
        {
            std::lock_guard<std::mutex> lock(g_dirWriteMutex);
            const wchar_t* current = g_activeCrashDir.load(std::memory_order_acquire);
            if (!current || std::wcscmp(current, wide.c_str()) != 0) {
                if (g_dirSlotNext < kDirSlots) {
                    wchar_t* slot = g_crashDirSlots[g_dirSlotNext++];
                    std::wmemcpy(slot, wide.c_str(), wide.size());
                    slot[wide.size()] = L'\0';
                    g_activeCrashDir.store(slot, std::memory_order_release);
                }
            }
        }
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
    preloadDbgHelp();
    bool expected = false;
    if (g_installed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        SetUnhandledExceptionFilter(&unhandledExceptionFilter);
    }
}

std::filesystem::path currentCrashDirectory() {
    const wchar_t* dir = g_activeCrashDir.load(std::memory_order_acquire);
    if (!dir || dir[0] == L'\0') {
        return {};
    }
    return std::filesystem::path(dir);
}

} // namespace island::crash_dump
