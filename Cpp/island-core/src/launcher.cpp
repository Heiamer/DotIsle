#include <windows.h>
#include <shellapi.h>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <memory>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count{};
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    bool check = false;
    for (int index = 1; args && index < count; ++index) {
        const std::wstring_view option(args.get()[index]);
        if (option == L"--module-check") check = true;
        if (option == L"--demo") SetEnvironmentVariableW(L"DOTISLE_POC_MEDIA", L"0");
        if (option == L"--legacy-center") {
            SetEnvironmentVariableW(L"DOTISLE_LEGACY_CENTER", L"1");
            SetEnvironmentVariableW(L"DOTISLE_NATIVE_CENTER", L"0");
        }
        if (option == L"--native-center") {
            SetEnvironmentVariableW(L"DOTISLE_LEGACY_CENTER", L"0");
            SetEnvironmentVariableW(L"DOTISLE_NATIVE_CENTER", L"1");
        }
    }
    auto fail = [check](const wchar_t* message) {
        if (!check) MessageBoxW(nullptr, message, L"点屿 · Native", MB_OK | MB_ICONERROR);
        return 1;
    };
    wchar_t path[32768]{};
    auto length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return fail(L"无法定位程序目录");
    auto file = std::filesystem::path(path).parent_path() / L"dotisle_core.dll";
    auto module =
        LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return fail(L"无法加载同目录的 dotisle_core.dll");
    using Version = uint32_t(__cdecl*)();
    using Run = int32_t(__cdecl*)();
    auto abi = std::bit_cast<Version>(GetProcAddress(module, "dotisle_module_abi"));
    auto kind = std::bit_cast<Version>(GetProcAddress(module, "dotisle_module_kind"));
    auto run = std::bit_cast<Run>(GetProcAddress(module, "dotisle_module_run"));
    if (!abi || !kind || !run || abi() != 1 || kind() != 1)
        return fail(L"灵动岛核心不兼容，请使用同一版本的完整目录。");
    if (check) return 0;
    return run() == 0 ? 0 : fail(L"灵动岛未能正常运行，请检查是否已有点屿在运行或缺少资源文件。");
}
