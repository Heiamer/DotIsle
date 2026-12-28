#include "module_management.h"
#include "utf8_util.h"
#include <windows.h>
#include <shellapi.h>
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

int applyModuleUpdate(const std::filesystem::path& dataDir, DWORD waitPid) {
    if (waitPid != 0) {
        HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, waitPid);
        if (proc) {
            WaitForSingleObject(proc, 30000);
            CloseHandle(proc);
        }
    }
    wchar_t selfBuf[32768]{};
    const DWORD selfLen = GetModuleFileNameW(nullptr, selfBuf, ARRAYSIZE(selfBuf));
    if (!selfLen || selfLen >= ARRAYSIZE(selfBuf)) return 2;
    const std::filesystem::path currentExePath(selfBuf);
    const std::filesystem::path appDir = currentExePath.parent_path();

    std::error_code ec;
    const auto pendingPath = island::module_mgmt::ModuleManager::pendingApplyPath(dataDir);
    const auto pendingSt = std::filesystem::symlink_status(pendingPath, ec);
    if (ec || !std::filesystem::exists(pendingSt) || std::filesystem::is_symlink(pendingSt) ||
        !std::filesystem::is_regular_file(pendingSt)) {
        return 2;
    }

    const auto pending = island::module_mgmt::ModuleManager::readPendingApply(dataDir);
    const auto validation = island::module_mgmt::validatePendingApplyManifest(
        pending, dataDir, appDir, currentExePath);
    if (!validation.valid) {
        return 2;
    }

    const std::filesystem::path stagedPath = utf8ToWide(pending.staged);
    const std::filesystem::path livePath = utf8ToWide(pending.live);
    const std::wstring exe = currentExePath.wstring();
    const std::wstring args = utf8ToWide(pending.args);

    // 校验 staged 必须是合法非符号链接的 PE DLL 且架构匹配
    const auto pe = island::module_mgmt::validatePeDllFile(stagedPath);
    if (!pe.valid || pe.is64Bit != island::module_mgmt::processIs64Bit()) {
        return 2;
    }
    // 若 live 已存在且为符号链接，严格拒绝覆盖
    ec.clear();
    const auto liveSt = std::filesystem::symlink_status(livePath, ec);
    if (!ec && std::filesystem::exists(liveSt) && std::filesystem::is_symlink(liveSt)) {
        return 2;
    }

    bool copied = false;
    for (int attempt = 0; attempt < 40; ++attempt) {
        ec.clear();
        std::filesystem::copy_file(stagedPath, livePath, std::filesystem::copy_options::overwrite_existing, ec);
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
    const std::wstring workDir = appDir.wstring();
    if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT, nullptr, workDir.c_str(), &startup, &info)) {
        return 4;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return 0;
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
    auto fail = [check](const wchar_t* message) {
        if (!check) MessageBoxW(nullptr,message,L"点屿 · Native",MB_OK|MB_ICONERROR);
        return 1;
    };
    if (applyUpdate) {
        const auto dataDir = dataDirectoryFromArgs(count, args.get());
        if (dataDir.empty()) return 2;
        return applyModuleUpdate(dataDir, waitPid);
    }
    wchar_t path[32768]{};
    auto length = GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    if (!length || length>=ARRAYSIZE(path)) return fail(L"无法定位程序目录");
    auto file = std::filesystem::path(path).parent_path()/L"dotisle_core.dll";
    auto module = LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return fail(L"无法加载同目录的 dotisle_core.dll");
    using Version = uint32_t(__cdecl*)();
    using Run = int32_t(__cdecl*)();
    auto abi = std::bit_cast<Version>(GetProcAddress(module,"dotisle_module_abi"));
    auto kind = std::bit_cast<Version>(GetProcAddress(module,"dotisle_module_kind"));
    auto run = std::bit_cast<Run>(GetProcAddress(module,"dotisle_module_run"));
    if (!abi || !kind || !run || abi()!=1 || kind()!=1) return fail(L"灵动岛核心不兼容，请使用同一版本的完整目录。");
    if (check) return 0;
    return run()==0 ? 0 : fail(L"灵动岛未能正常运行，请检查是否已有点屿在运行或缺少资源文件。");
}
