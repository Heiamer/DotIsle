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
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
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

int applyModuleUpdate(const std::filesystem::path& dataDir, DWORD waitPid) {
    if (waitPid != 0) {
        HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, waitPid);
        if (proc) {
            WaitForSingleObject(proc, 30000);
            CloseHandle(proc);
        }
    }
    const auto pending = dataDir / "Cache" / "ModuleStage" / "pending-apply.txt";
    const auto staged = utf8ToWide(readPendingField(pending, "staged"));
    const auto live = utf8ToWide(readPendingField(pending, "live"));
    const auto exe = utf8ToWide(readPendingField(pending, "exe"));
    const auto args = utf8ToWide(readPendingField(pending, "args"));
    const auto cwd = utf8ToWide(readPendingField(pending, "cwd"));
    if (staged.empty() || live.empty() || exe.empty()) return 2;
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
