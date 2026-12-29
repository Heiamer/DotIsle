#include "crash_dump_and_log_core.h"
#include "modern_ui_core.h"
#include "utf8_util.h"
#include "pending_apply_security.h"
#include <windows.h>
#include <commctrl.h>
#include <dbghelp.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <atomic>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

static std::wstring utf8ToWide(std::string_view utf8) {
    return island::utf8::utf8ToWide(utf8);
}

static std::string wideToUtf8(std::wstring_view wide) {
    return island::utf8::wideToUtf8(wide);
}

namespace {

std::wstring readEnv(const wchar_t* key) {
    std::wstring value(GetEnvironmentVariableW(key, nullptr, 0), L'\0');
    if (!value.empty()) value.resize(GetEnvironmentVariableW(key, value.data(), static_cast<DWORD>(value.size())));
    return value;
}

std::filesystem::path dataDirectoryFromArgs(int count, LPWSTR* args) {
    for (int index = 1; args && index + 1 < count; ++index) {
        if (std::wstring_view(args[index]) == L"--data-dir") return args[index + 1];
    }
    const auto env = readEnv(L"LYRICISLAND_NATIVE_DATA");
    if (!env.empty()) return env;
    return {};
}

std::filesystem::path resolveLauncherDataDir(int count, LPWSTR* args, const std::filesystem::path& exeDir) {
    auto dir = dataDirectoryFromArgs(count, args);
    if (!dir.empty()) return dir;
    std::error_code ec;
    if (!exeDir.empty() && std::filesystem::is_regular_file(exeDir / L"Portable.json", ec)) {
        return exeDir / L"Data";
    }
    const auto appData = readEnv(L"APPDATA");
    if (!appData.empty()) {
        return std::filesystem::path(appData) / L"DotIsle" / L"V3";
    }
    return exeDir.empty() ? std::filesystem::temp_directory_path(ec) : (exeDir / L"Data");
}

struct CrashContext {
    std::filesystem::path dataDir;
    island::crash_diag::RollingFileLogger logger;
    std::atomic<bool> dumpInProgress{false};
};

CrashContext& crashContext() {
    static CrashContext ctx{};
    return ctx;
}

LONG WINAPI dotisleUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    auto& ctx = crashContext();
    bool expected = false;
    if (!ctx.dumpInProgress.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const DWORD pid = GetCurrentProcessId();
    const DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0xE0000001u;
    const uintptr_t addr = (ep && ep->ExceptionRecord)
        ? reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress)
        : 0u;

    std::filesystem::path dumpPath;
    bool dumpWritten = false;
    DWORD dumpErr = 0;

    if (!ctx.dataDir.empty()) {
        std::error_code ec;
        const std::filesystem::path crashDir = ctx.dataDir / L"CrashDumps";
        if (!std::filesystem::is_symlink(crashDir, ec)) {
            std::filesystem::create_directories(crashDir, ec);
            if (!ec) {
                const std::string dumpName = island::crash_diag::buildCrashDumpFileName(pid, code);
                dumpPath = crashDir / utf8ToWide(dumpName);
                HANDLE hFile = CreateFileW(dumpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile != INVALID_HANDLE_VALUE) {
                    HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
                    if (dbghelp) {
                        using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
                            HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                            PMINIDUMP_EXCEPTION_INFORMATION,
                            PMINIDUMP_USER_STREAM_INFORMATION,
                            PMINIDUMP_CALLBACK_INFORMATION);
                        auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(
                            reinterpret_cast<void*>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
                        if (writeDump) {
                            MINIDUMP_EXCEPTION_INFORMATION mei{};
                            mei.ThreadId = GetCurrentThreadId();
                            mei.ExceptionPointers = ep;
                            mei.ClientPointers = FALSE;
                            const auto flags = static_cast<MINIDUMP_TYPE>(
                                MiniDumpNormal | MiniDumpWithHandleData | MiniDumpWithThreadInfo);
                            if (writeDump(GetCurrentProcess(), pid, hFile, flags, ep ? &mei : nullptr, nullptr, nullptr)) {
                                dumpWritten = true;
                            } else {
                                dumpErr = GetLastError();
                            }
                        } else {
                            dumpErr = GetLastError();
                        }
                        FreeLibrary(dbghelp);
                    } else {
                        dumpErr = GetLastError();
                    }
                    CloseHandle(hFile);
                    if (!dumpWritten) {
                        std::filesystem::remove(dumpPath, ec);
                    } else {
                        island::crash_diag::pruneOldCrashDumps(crashDir, 5);
                    }
                } else {
                    dumpErr = GetLastError();
                }
            }
        }
    }

    ctx.logger.append("FATAL", "crash",
                      island::crash_diag::formatCrashSummaryLine(
                          pid, code, addr, wideToUtf8(dumpPath.wstring()), dumpWritten, dumpErr));
    return EXCEPTION_CONTINUE_SEARCH;
}

std::string readPendingField(const std::filesystem::path& pending, std::string_view key) {
    std::ifstream in(pending, std::ios::binary);
    std::string line;
    const std::string prefix = std::string(key) + "=";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(prefix, 0) == 0) return line.substr(prefix.size());
    }
    return {};
}

bool isReparsePoint(const std::filesystem::path& p) noexcept {
    const DWORD attrs = GetFileAttributesW(p.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

int applyModuleUpdate(const std::filesystem::path& dataDir, const std::filesystem::path& appDir, DWORD waitPid) {
    if (waitPid != 0) {
        HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, waitPid);
        if (proc) {
            WaitForSingleObject(proc, 30000);
            CloseHandle(proc);
        }
    }
    const auto pending = dataDir / "Cache" / "ModuleStage" / "pending-apply.txt";
    if (isReparsePoint(pending)) return 2;
    const auto stagedUtf8 = readPendingField(pending, "staged");
    const auto liveUtf8 = readPendingField(pending, "live");
    const auto exeUtf8 = readPendingField(pending, "exe");
    const auto argsUtf8 = readPendingField(pending, "args");
    const auto cwdUtf8 = readPendingField(pending, "cwd");
    if (stagedUtf8.empty() || liveUtf8.empty() || exeUtf8.empty()) return 2;

    const auto validation = island::pending_apply_security::validatePendingApplyPaths(
        island::utf8::wideToUtf8(dataDir.wstring()),
        island::utf8::wideToUtf8(appDir.wstring()),
        stagedUtf8,
        liveUtf8,
        exeUtf8,
        cwdUtf8);
    if (!validation.ok) return 2;

    const auto staged = utf8ToWide(stagedUtf8);
    const auto live = utf8ToWide(liveUtf8);
    const auto exe = utf8ToWide(exeUtf8);
    const auto args = utf8ToWide(argsUtf8);
    const auto cwd = utf8ToWide(cwdUtf8);
    if (isReparsePoint(staged) || isReparsePoint(live) || isReparsePoint(exe) ||
        (!cwd.empty() && isReparsePoint(cwd))) {
        return 2;
    }

    std::error_code ec;
    bool copied = false;
    for (int attempt = 0; attempt < 40; ++attempt) {
        ec.clear();
        std::filesystem::copy_file(staged, live, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            copied = true;
            break;
        }
        Sleep(50);
    }
    if (!copied) return 3;
    std::wstring command = L"\"" + exe + L"\"";
    if (!args.empty()) {
        command.push_back(L' ');
        command += args;
    }
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    std::wstring mutableCmd = command;
    const auto workDir = cwd.empty() ? std::filesystem::path(exe).parent_path().wstring() : cwd;
    if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT, nullptr, workDir.c_str(), &startup, &info)) {
        return 4;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return 0;
}

bool isLauncherDarkTheme() noexcept {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD,
                 nullptr,
                 &val,
                 &sz);
    return val == 0;
}

std::wstring detectLauncherLocale() noexcept {
    const LANGID langId = GetUserDefaultUILanguage();
    return ((langId & 0x3ffu) == 0x09u) ? L"en-US" : L"zh-CN";
}

HRESULT CALLBACK launcherTaskDialogCallback(HWND hwnd, UINT msg, WPARAM, LPARAM, LONG_PTR refData) {
    if (msg == TDN_CREATED && hwnd && refData != 0) {
        const BOOL dark = TRUE;
        constexpr DWORD kDarkAttr = 20;      // DWMWA_USE_IMMERSIVE_DARK_MODE
        constexpr DWORD kDarkAttrLegacy = 19;
        if (FAILED(DwmSetWindowAttribute(hwnd, kDarkAttr, &dark, sizeof(dark)))) {
            DwmSetWindowAttribute(hwnd, kDarkAttrLegacy, &dark, sizeof(dark));
        }
    }
    return S_OK;
}

// 现代系统 comctl32 v6 TaskDialogIndirect 启动报错弹窗（零图形管线依赖、严禁静默回退至老式提示框）。
bool showLauncherTaskDialog(island::modern_ui::LauncherErrorKind kind, std::wstring_view detail = {}) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    const auto spec = island::modern_ui::buildLauncherErrorSpec(kind, detail, detectLauncherLocale());
    const bool dark = isLauncherDarkTheme();

    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = nullptr;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    cfg.dwCommonButtons = TDCBF_OK_BUTTON;
    cfg.pszWindowTitle = spec.windowTitle.c_str();
    cfg.pszMainIcon = spec.errorIcon ? TD_ERROR_ICON : TD_INFORMATION_ICON;
    cfg.pszMainInstruction = spec.mainInstruction.c_str();
    cfg.pszContent = spec.content.c_str();
    cfg.pfCallback = &launcherTaskDialogCallback;
    cfg.lpCallbackData = dark ? 1 : 0;

    const HRESULT hr = TaskDialogIndirect(&cfg, nullptr, nullptr, nullptr);
    if (FAILED(hr)) {
        char buf[160]{};
        std::snprintf(buf, sizeof(buf),
                      "TaskDialogIndirect failed (hr=0x%08lX); verify comctl32 v6 manifest is embedded",
                      static_cast<unsigned long>(hr));
        crashContext().logger.append("ERROR", "launcher", buf);
        OutputDebugStringA("[DotIsle][Launcher] ");
        OutputDebugStringA(buf);
        OutputDebugStringA("\n");
        return false;
    }
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    int count{};
    std::unique_ptr<LPWSTR,decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(),&count),LocalFree);
    bool check = false;
    bool applyUpdate = false;
    DWORD waitPid = 0;
    for (int index=1; args && index<count; ++index) {
        const std::wstring_view option(args.get()[index]);
        if (option==L"--module-check") check = true;
        if (option==L"--demo") SetEnvironmentVariableW(L"DOTISLE_POC_MEDIA",L"0");
        if (option==L"--apply-module-update") applyUpdate = true;
        if (option==L"--wait-pid" && index + 1 < count) waitPid = static_cast<DWORD>(_wtoi(args.get()[index + 1]));
    }
    auto fail = [check](island::modern_ui::LauncherErrorKind kind, std::wstring_view detail = {}) {
        if (!check) {
            showLauncherTaskDialog(kind, detail);
        }
        return 1;
    };
    if (applyUpdate) {
        const auto dataDir = dataDirectoryFromArgs(count, args.get());
        if (dataDir.empty()) return 2;
        wchar_t selfPath[32768]{};
        const auto selfLen = GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
        if (!selfLen || selfLen >= ARRAYSIZE(selfPath)) return 2;
        const auto appDir = std::filesystem::path(selfPath).parent_path();
        return applyModuleUpdate(dataDir, appDir, waitPid);
    }
    wchar_t path[32768]{};
    auto length = GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    if (!length || length>=ARRAYSIZE(path)) return fail(island::modern_ui::LauncherErrorKind::LocateDirectoryFailed);
    const auto exeDir = std::filesystem::path(path).parent_path();
    if (!check) {
        auto& ctx = crashContext();
        ctx.dataDir = resolveLauncherDataDir(count, args.get(), exeDir);
        if (!ctx.dataDir.empty()) {
            ctx.logger.configure(ctx.dataDir / L"Logs" / L"runtime.log");
            ctx.logger.append("INFO", "launcher", "LyricIsland launcher starting");
        }
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        SetUnhandledExceptionFilter(dotisleUnhandledExceptionFilter);
    }
    auto file = exeDir/L"dotisle_core.dll";
    auto module = LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        if (!check) crashContext().logger.append("ERROR", "launcher", "failed to load dotisle_core.dll");
        return fail(island::modern_ui::LauncherErrorKind::LoadCoreDllFailed);
    }
    using Version = uint32_t(__cdecl*)();
    using Run = int32_t(__cdecl*)();
    auto abi = std::bit_cast<Version>(GetProcAddress(module,"dotisle_module_abi"));
    auto kind = std::bit_cast<Version>(GetProcAddress(module,"dotisle_module_kind"));
    auto run = std::bit_cast<Run>(GetProcAddress(module,"dotisle_module_run"));
    if (!abi || !kind || !run || abi()!=1 || kind()!=1) {
        if (!check) crashContext().logger.append("ERROR", "launcher", "dotisle_core.dll ABI mismatch");
        return fail(island::modern_ui::LauncherErrorKind::CoreAbiMismatch);
    }
    if (check) return 0;
    const int32_t rc = run();
    if (rc != 0) {
        crashContext().logger.append("ERROR", "launcher", "dotisle_module_run returned non-zero exit code");
        return fail(island::modern_ui::LauncherErrorKind::CoreRunFailed);
    }
    crashContext().logger.append("INFO", "launcher", "LyricIsland launcher exited cleanly");
    return 0;
}
