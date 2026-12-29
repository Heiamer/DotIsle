#include "cli_path_security_core.h"
#include "system_library_loader.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

void testCliPathSecurityCore() {
    using namespace island::cli_path_security;

    // 1. 合法 Windows 盘符绝对目录与可执行文件路径放行
    CHECK(isSafeAbsoluteWindowsDirPath(R"(C:\Users\Alice\AppData\Local\Programs\Codex\bin)"));
    CHECK(isSafeAbsoluteWindowsDirPath(R"(D:/Tools/CLI/bin/)"));
    CHECK(isSafeCliExecutablePath(R"(C:\Users\Alice\AppData\Local\Programs\Codex\bin\codex.exe)", false));
    CHECK(isSafeCliExecutablePath(R"(D:\Tools\agy.EXE)", false));
    // .cmd 仅在 allowCmd == true 时放行，绝不在 allowCmd == false 时放行
    CHECK(!isSafeCliExecutablePath(R"(C:\Users\Alice\AppData\Roaming\npm\codex.cmd)", false));
    CHECK(isSafeCliExecutablePath(R"(C:\Users\Alice\AppData\Roaming\npm\codex.cmd)", true));

    // 2. 拒绝相对路径、空段、UNC、设备路径、NT 命名空间、ADS、目录穿越、尾随点号/空格与非白名单扩展名
    for (const char* badExe : {
             "",
             "codex.exe",
             R"(.\codex.exe)",
             R"(..\bin\codex.exe)",
             R"(C:codex.exe)",
             R"(\\evil\share\codex.exe)",
             "//evil/share/codex.exe",
             R"(\/evil\share\codex.exe)",
             R"(/\evil/share/codex.exe)",
             R"(\\?\C:\Tools\codex.exe)",
             R"(\\.\C:\Tools\codex.exe)",
             R"(\??\C:\Tools\codex.exe)",
             R"(\\?\UNC\evil\share\codex.exe)",
             R"(C:\Tools\codex.exe:ads)",
             R"(C:\Tools\..\evil\codex.exe)",
             R"(C:\Tools\.\codex.exe)",
             R"(C:\Tools\codex.exe.)",
             R"(C:\Tools\codex.exe )",
             R"(C:\Tools \codex.exe)",
             R"(C:\Tools\codex.bat)",
             R"(C:\Tools\codex.ps1)",
             R"(C:\Tools\codex.dll)",
             R"(C:\Tools\.exe)",
             "C:\\Tools\\codex.exe\n",
         }) {
        CHECK(!isSafeCliExecutablePath(badExe, false));
        CHECK(!isSafeCliExecutablePath(badExe, true));
    }

    // 3. PATH 切分清洗：过滤空段、`.`、`..`、相对路径、UNC、设备路径、ADS、与 CWD / appDir 等价的低信任目录，并去重保序
    const std::string pathEnv =
        R"(;.;..;relative\bin;\\evil\share\bin;\\?\C:\Dev;"C:\Users\Alice\Downloads";)"
        R"(C:\Program Files\DotIsle;"C:\Tools\Codex\bin";C:\Tools\Codex\bin\;)"
        R"(C:\Users\Alice\AppData\Local\Microsoft\WindowsApps;C:\BadDir\..\bin;C:\Bad:ads)";
    const std::vector<std::string> untrusted = {
        R"(C:\Users\Alice\Downloads)",
        R"(C:\Program Files\DotIsle)",
    };
    const std::vector<std::string> trustedPrefixes = {
        R"(C:\Users\Alice\AppData\Local)",
    };
    const auto cleaned = splitAndSanitizeWindowsPathEnv(pathEnv, untrusted, trustedPrefixes);
    CHECK(cleaned.size() == 2u);
    CHECK(cleaned[0] == R"(C:\Tools\Codex\bin)");
    CHECK(cleaned[1] == R"(C:\Users\Alice\AppData\Local\Microsoft\WindowsApps)");

    // 4. WindowsApps 与 WinGet\Links 别名目录白名单校验
    const std::string localApp = R"(C:\Users\Alice\AppData\Local)";
    CHECK(isAllowedReparseAliasDirectory(R"(C:\Users\Alice\AppData\Local\Microsoft\WindowsApps)", localApp));
    CHECK(isAllowedReparseAliasDirectory(R"(c:\users\alice\appdata\local\microsoft\winget\links\)", localApp));
    CHECK(!isAllowedReparseAliasDirectory(R"(C:\Users\Alice\Downloads)", localApp));
    CHECK(!isAllowedReparseAliasDirectory(R"(C:\Users\Alice\AppData\Local\Microsoft\WindowsApps\..\Evil)", localApp));
    CHECK(!isAllowedReparseAliasDirectory(R"(\\evil\share\WindowsApps)", localApp));
}

// 源码静态门禁：
// 1. 禁止 Cpp/island-core/src/ 中出现任何裸 LoadLibraryA( / LoadLibraryW( 调用（注释行除外）；
// 2. 禁止 Cpp/island-core/src/ai_quota.cpp 中出现 SearchPathW(nullptr 调用；
// 3. 验证 launcher.cpp 与 updater_app.cpp 均调用了默认 DLL 搜索目录收紧（hardenProcessDllSearchDirectories / SetDefaultDllDirectories）。
void testStaticSourceSecurityGates() {
#ifdef DOTISLE_SOURCE_ROOT
    const std::filesystem::path srcDir = std::filesystem::path(DOTISLE_SOURCE_ROOT) / "src";
    std::error_code ec;
    CHECK(std::filesystem::is_directory(srcDir, ec));

    int scannedFiles = 0;
    for (const auto& entry : std::filesystem::directory_iterator(srcDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto ext = entry.path().extension().string();
        if (ext != ".h" && ext != ".hpp" && ext != ".cpp" && ext != ".c") continue;
        ++scannedFiles;

        std::ifstream ifs(entry.path(), std::ios::binary);
        CHECK(ifs.good());
        std::string line;
        int lineNo = 0;
        bool inBlockComment = false;
        while (std::getline(ifs, line)) {
            ++lineNo;
            std::string code;
            for (size_t i = 0; i < line.size(); ++i) {
                if (inBlockComment) {
                    if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '/') {
                        inBlockComment = false;
                        ++i;
                    }
                    continue;
                }
                if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '/') {
                    break;
                }
                if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '*') {
                    inBlockComment = true;
                    ++i;
                    continue;
                }
                code.push_back(line[i]);
            }
            if (code.find("LoadLibraryW(") != std::string::npos ||
                code.find("LoadLibraryA(") != std::string::npos) {
                std::fprintf(stderr, "FORBIDDEN bare LoadLibraryA/W call in %s:%d: %s\n",
                             entry.path().string().c_str(), lineNo, line.c_str());
                std::exit(1);
            }
        }
    }
    CHECK(scannedFiles > 20);

    auto readAll = [](const std::filesystem::path& p) {
        std::ifstream ifs(p, std::ios::binary);
        CHECK(ifs.good());
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    };

    const std::string aiQuotaSrc = readAll(srcDir / "ai_quota.cpp");
    CHECK(aiQuotaSrc.find("SearchPathW(nullptr") == std::string::npos);

    const std::string launcherSrc = readAll(srcDir / "launcher.cpp");
    CHECK(launcherSrc.find("hardenProcessDllSearchDirectories()") != std::string::npos ||
          launcherSrc.find("SetDefaultDllDirectories(") != std::string::npos);

    const std::string updaterSrc = readAll(srcDir / "updater_app.cpp");
    CHECK(updaterSrc.find("hardenProcessDllSearchDirectories()") != std::string::npos ||
          updaterSrc.find("SetDefaultDllDirectories(") != std::string::npos);
#endif
}

#ifdef _WIN32
void testWin32CliResolutionAndSystemDllLoading() {
    using namespace island::cli_path_security;
    namespace fs = std::filesystem;

    static std::atomic<int> seq{0};
    const auto base = fs::temp_directory_path() /
                      ("dotisle_cli_dll_sec_" + std::to_string(++seq));
    std::error_code ec;
    fs::remove_all(base, ec);
    const auto cwdDir = base / L"untrusted_cwd";
    const auto pathDir = base / L"trusted_path_bin";
    fs::create_directories(cwdDir, ec);
    fs::create_directories(pathDir, ec);

    // 1. CWD 中放置占位 codex.exe / agy.exe 必须被严格忽略（绝不命中 CWD）
    {
        std::ofstream(cwdDir / L"codex.exe", std::ios::binary) << "decoy";
        std::ofstream(cwdDir / L"agy.exe", std::ios::binary) << "decoy";
    }
    const std::vector<std::wstring> untrusted = {cwdDir.wstring()};
    const std::wstring badPathEnv = L".;;" + cwdDir.wstring();
    CHECK(win32::findTrustedCliExecutableInDirsW(L"codex", {}, badPathEnv, L"", untrusted, false).empty());
    CHECK(win32::findTrustedCliExecutableInDirsW(L"agy", {}, badPathEnv, L"", untrusted, false).empty());

    // 2. 显式绝对受信任 PATH 目录放置占位 codex.exe 时必须正确命中，且返回规范化绝对路径
    {
        std::ofstream(pathDir / L"codex.exe", std::ios::binary) << "trusted-placeholder";
        std::ofstream(pathDir / L"onlycmd.cmd", std::ios::binary) << "@echo off\r\n";
    }
    const std::wstring goodPathEnv = badPathEnv + L";" + pathDir.wstring();
    const auto foundCodex = win32::findTrustedCliExecutableInDirsW(L"codex", {}, goodPathEnv, L"", untrusted, false);
    CHECK(!foundCodex.empty());
    CHECK(isSafeCliExecutablePath(foundCodex.wstring(), false));

    // .cmd 在 allowCmd=false 时拒绝，allowCmd=true 时放行
    CHECK(win32::findTrustedCliExecutableInDirsW(L"onlycmd", {}, goodPathEnv, L"", untrusted, false).empty());
    CHECK(!win32::findTrustedCliExecutableInDirsW(L"onlycmd", {}, goodPathEnv, L"", untrusted, true).empty());

    // 3. loadSystemLibraryW 必须仅从 System32 加载系统 DLL，忽略本地占位文件
    CHECK(island::system_loader::hardenProcessDllSearchDirectories() != FALSE);
    HMODULE verMod = island::system_loader::loadSystemLibraryW(L"version.dll");
    CHECK(verMod != nullptr);
    wchar_t modPath[MAX_PATH * 2]{};
    const DWORD modLen = GetModuleFileNameW(verMod, modPath, static_cast<DWORD>(std::size(modPath)));
    CHECK(modLen > 0 && modLen < std::size(modPath));
    std::wstring lowerModPath(modPath, modLen);
    for (wchar_t& ch : lowerModPath) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    CHECK(lowerModPath.find(L"\\system32\\") != std::wstring::npos);
    FreeLibrary(verMod);

    fs::remove_all(base, ec);
}
#endif

} // namespace

int main() {
    testCliPathSecurityCore();
    testStaticSourceSecurityGates();
#ifdef _WIN32
    testWin32CliResolutionAndSystemDllLoading();
#endif
    std::printf("cli_path_and_dll_security_test: ALL PASSED\n");
    return 0;
}
