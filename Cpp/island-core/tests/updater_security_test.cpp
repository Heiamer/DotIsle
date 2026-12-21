// DotIsle OTA 更新器 P0+P1 安全加固单元测试（跨平台纯 C++23，Release 安全 CHECK 宏，支持 Linux ASan/UBSan 与 Windows MSVC CTest）。
#include "updater_security.h"
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg); \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

namespace {

// 模拟 Windows CommandLineToArgvW 参数解析规则，用于跨平台往返验证 quoteWinArg。
std::vector<std::wstring> parseWinCommandLine(std::wstring_view cmd) {
    std::vector<std::wstring> args;
    size_t i = 0;
    const size_t n = cmd.size();
    while (i < n) {
        while (i < n && (cmd[i] == L' ' || cmd[i] == L'\t')) ++i;
        if (i >= n) break;
        std::wstring arg;
        bool inQuotes = false;
        while (i < n) {
            if (!inQuotes && (cmd[i] == L' ' || cmd[i] == L'\t')) break;
            if (cmd[i] == L'\\') {
                size_t bs = 0;
                while (i < n && cmd[i] == L'\\') {
                    ++bs;
                    ++i;
                }
                if (i < n && cmd[i] == L'"') {
                    arg.append(bs / 2, L'\\');
                    if (bs % 2 == 1) {
                        arg.push_back(L'"');
                    } else {
                        inQuotes = !inQuotes;
                    }
                    ++i;
                } else {
                    arg.append(bs, L'\\');
                }
            } else if (cmd[i] == L'"') {
                inQuotes = !inQuotes;
                ++i;
            } else {
                arg.push_back(cmd[i]);
                ++i;
            }
        }
        args.push_back(std::move(arg));
    }
    return args;
}

} // namespace

int main() {
    // 1. 合法 SemVer 版本号校验
    {
        CHECK(island::isValidSemverVersion(L"5.6.3"), "valid stable semver 5.6.3");
        CHECK(island::isValidSemverVersion(L"5.7.0-rc.1"), "valid prerelease 5.7.0-rc.1");
        CHECK(island::isValidSemverVersion(L"5.7.0-beta1"), "valid prerelease 5.7.0-beta1");
        CHECK(island::isValidSemverVersion(L"10.20.30-alpha.1.2"), "valid multi-dot prerelease");
        CHECK(island::sanitizeSemverVersion(L"v5.6.3") == L"5.6.3", "sanitize strips leading v");
        CHECK(island::sanitizeSemverVersion(L"  V5.7.0-rc.1") == L"5.7.0-rc.1", "sanitize strips leading spaces and V");
        const std::wstring maxLen32 = L"12345.67890.12345-rc.12345678901";
        CHECK(maxLen32.size() == 32, "boundary test string is 32 chars");
        CHECK(island::isValidSemverVersion(maxLen32), "32-char semver allowed");
    }

    // 2. 恶意与非法 SemVer 版本号拒绝（路径遍历、引号逃逸、参数注入、超长字符串、控制字符）
    {
        CHECK(island::sanitizeSemverVersion(L"").empty(), "reject empty version");
        CHECK(island::sanitizeSemverVersion(L"v").empty(), "reject bare v");
        CHECK(island::sanitizeSemverVersion(L"5.6").empty(), "reject 2-part version");
        CHECK(island::sanitizeSemverVersion(L"5.6.3.4").empty(), "reject 4-part version");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-").empty(), "reject trailing dash");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-rc.").empty(), "reject trailing dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-.rc").empty(), "reject leading dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-rc..1").empty(), "reject double dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9/../../../victim").empty(), "reject forward-slash traversal");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\\..\\..\\victim").empty(), "reject backslash traversal");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\\").empty(), "reject trailing backslash quote breaker");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\" --target \"C:\\Canary").empty(), "reject double-quote arg injection");
        CHECK(island::sanitizeSemverVersion(L"5.6.3 ").empty(), "reject trailing space");
        CHECK(island::sanitizeSemverVersion(L"5.6.3\n").empty(), "reject newline control char");
        CHECK(island::sanitizeSemverVersion(std::wstring(L"5.6.3") + L'\0' + L"extra").empty(), "reject embedded NUL");
        const std::wstring len33 = L"12345.67890.12345-rc.123456789012";
        CHECK(len33.size() == 33, "boundary test string is 33 chars");
        CHECK(island::sanitizeSemverVersion(len33).empty(), "reject >32 char semver");
        const std::wstring len140 = L"9.9.9-" + std::wstring(134, L'a');
        CHECK(island::sanitizeSemverVersion(len140).empty(), "reject >128 char swprintf overflow payload");
    }

    // 3. CLI 路径参数控制字符校验
    {
        CHECK(island::isSafeCliPathArg(L"C:\\Program Files\\DotIsle"), "accept normal Windows path");
        CHECK(!island::isSafeCliPathArg(L""), "reject empty CLI path");
        CHECK(!island::isSafeCliPathArg(std::wstring(L"C:\\DotIsle") + L'\0' + L"bad"), "reject NUL in CLI path");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\r\n--evil"), "reject CRLF control chars in CLI path");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\x1f"), "reject ASCII control char 0x1F");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\x7f"), "reject DEL control char 0x7F");
    }

    // 4. 下载 URL 协议与域名白名单校验
    {
        // 合法官方 HTTPS 地址
        CHECK(island::isAllowedUpdaterUrl(L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip"),
              "allow github.com release download");
        CHECK(island::isAllowedUpdaterUrl(L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10"),
              "allow api.github.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://objects.githubusercontent.com/github-production-release-asset-123/file.zip"),
              "allow objects.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://release-assets.githubusercontent.com/asset.zip"),
              "allow release-assets.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://github-releases.githubusercontent.com/asset.zip"),
              "allow github-releases.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://gitee.com/api/v5/repos/heiamer/abc/releases?per_page=10"),
              "allow gitee.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/pkg.zip"),
              "allow gitcode.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases?per_page=30"),
              "allow api.gitcode.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://cdn-static.gitcode.com/releases/pkg.zip"),
              "allow gitcode.com subdomain");
        CHECK(island::isAllowedUpdaterUrl(L"HTTPS://GitHub.com:443/Heiamer/DotIsle/releases/latest"),
              "allow case-insensitive scheme/host with valid port");

        // 非法协议 / HTTP 降级 / 第三方域名 / IP / userinfo 欺骗
        CHECK(!island::isAllowedUpdaterUrl(L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/pkg.zip"),
              "reject plaintext http github.com");
        CHECK(!island::isAllowedUpdaterUrl(L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/pkg.zip", true),
              "reject plaintext http github.com even in test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"http://127.0.0.1:18080/releases"),
              "reject loopback http in production mode");
        CHECK(!island::isAllowedUpdaterUrl(L"https://127.0.0.1:18080/releases"),
              "reject loopback https in production mode");
        CHECK(island::isAllowedUpdaterUrl(L"http://127.0.0.1:18080/releases", true),
              "allow loopback http only in explicit test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"http://127.0.0.1/releases", true),
              "reject loopback http without explicit port in test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evil.example.com/LyricIsland-5.6.4-Portable.zip"),
              "reject arbitrary third-party host");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evilgithub.com/pkg.zip"),
              "reject suffix-spoofed evilgithub.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com.evil.com/pkg.zip"),
              "reject subdomain-spoofed github.com.evil.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evilgitcode.com/pkg.zip"),
              "reject suffix-spoofed evilgitcode.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com@evil.com/pkg.zip"),
              "reject userinfo authority spoofing");
        CHECK(!island::isAllowedUpdaterUrl(L"https://192.168.1.10/pkg.zip"),
              "reject IPv4 literal");
        CHECK(!island::isAllowedUpdaterUrl(L"https://[::1]/pkg.zip"),
              "reject IPv6 literal");
        CHECK(!island::isAllowedUpdaterUrl(L"file:///C:/Windows/System32/calc.exe"),
              "reject file scheme");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com:0/pkg.zip"),
              "reject port 0");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com:70000/pkg.zip"),
              "reject port > 65535");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com\\evil.com/pkg.zip"),
              "reject backslash in URL");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com/pkg.zip\r\nX-Injected: 1"),
              "reject CRLF in URL");
    }

    // 5. 规范路径包含校验 isPathStrictlyUnder
    {
        std::error_code ec;
        const fs::path tempRoot = fs::temp_directory_path(ec) / L"dotisle_updater_sec_test";
        fs::remove_all(tempRoot, ec);
        const fs::path cacheDir = tempRoot / L"UpdateCache";
        const fs::path siblingDir = tempRoot / L"UpdateCache2";
        fs::create_directories(cacheDir, ec);
        fs::create_directories(siblingDir, ec);

        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"DotIsle-5.6.4-update.zip"),
              "accept direct child file under cacheDir");
        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"stage-5.6.4"),
              "accept direct child stage dir under cacheDir");
        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"sub" / L"nested.log"),
              "accept nested child under cacheDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir),
              "reject candidate equal to baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L"."),
              "reject candidate dot equal to baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L".." / L"victim"),
              "reject parent traversal escape");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L"stage-9.9.9/../../../victim"),
              "reject multi-level traversal escape");
        CHECK(!island::isPathStrictlyUnder(cacheDir, siblingDir / L"file.zip"),
              "reject sibling directory prefix collision (UpdateCache vs UpdateCache2)");
        CHECK(!island::isPathStrictlyUnder(fs::path{}, cacheDir / L"a"),
              "reject empty baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, fs::path{}),
              "reject empty candidatePath");

        fs::remove_all(tempRoot, ec);
    }

    // 6. quoteWinArg 边界用例与 CommandLineToArgvW 往返校验
    {
        CHECK(island::quoteWinArg(L"") == L"\"\"", "quote empty arg");
        CHECK(island::quoteWinArg(L"5.6.3") == L"\"5.6.3\"", "quote simple semver");
        CHECK(island::quoteWinArg(L"C:\\DotIsle\\") == L"\"C:\\DotIsle\\\\\"", "double trailing backslash before closing quote");
        CHECK(island::quoteWinArg(L"C:\\DotIsle\\\\") == L"\"C:\\DotIsle\\\\\\\\\"", "double multiple trailing backslashes");
        CHECK(island::quoteWinArg(L"a\"b") == L"\"a\\\"b\"", "escape embedded double quote");
        CHECK(island::quoteWinArg(L"a\\\"b") == L"\"a\\\\\\\"b\"", "double backslash before embedded quote");
        CHECK(island::quoteWinArg(L"9.9.9\\") == L"\"9.9.9\\\\\"", "neutralize trailing backslash quote breaker");

        const std::vector<std::wstring> trickyArgs = {
            L"C:\\Program Files\\DotIsle\\DotIsle.Updater.exe",
            L"--apply",
            L"--target",
            L"C:\\Users\\Alice\\AppData\\Local\\DotIsle\\",
            L"--package",
            L"C:\\Temp\\dir with spaces\\DotIsle-5.6.4-update.zip",
            L"--version",
            L"9.9.9\\",
            L"9.9.9\" --target \"C:\\Canary",
            L"path\\with\\\"mixed\\\\slashes\\",
            L"",
        };
        std::wstring cmdLine;
        for (size_t i = 0; i < trickyArgs.size(); ++i) {
            if (i > 0) cmdLine.push_back(L' ');
            cmdLine += island::quoteWinArg(trickyArgs[i]);
        }
        const auto parsed = parseWinCommandLine(cmdLine);
        CHECK(parsed.size() == trickyArgs.size(), "round-trip arg count matches");
        if (parsed.size() == trickyArgs.size()) {
            for (size_t i = 0; i < trickyArgs.size(); ++i) {
                CHECK(parsed[i] == trickyArgs[i], "round-trip arg value matches exactly");
            }
        }
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "updater_security_test FAILED with %d failure(s).\n", g_failures);
        return 1;
    }
    std::printf("updater_security_test PASSED (all checks succeeded).\n");
    return 0;
}
