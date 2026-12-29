#include "launch_target_security.h"
#include "online_lyrics_pipe.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

using namespace island::launch_security;

void testRejectUncDeviceAndNtNamespace() {
    LaunchTargetPolicy policy{};
    for (const char* bad : {
             "\\\\attacker\\share\\payload.txt",
             "//attacker/share/payload.txt",
             "\\/attacker\\share\\payload.txt",
             "/\\attacker/share/payload.txt",
             "\\\\192.168.1.10\\c$\\Windows\\win.ini",
             "\\\\?\\UNC\\attacker\\share\\file.txt",
             "\\\\?\\C:\\Windows\\win.ini",
             "\\\\.\\PhysicalDrive0",
             "\\\\.\\pipe\\DotIsle.Ipc",
             "\\??\\C:\\Windows\\win.ini",
             "/?" "?/C:/Windows/win.ini",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(bad), policy);
        CHECK(!r.ok);
        CHECK(!r.error.empty());
        CHECK(!r.errorWide.empty());
    }

    for (const wchar_t* badW : {
             L"\\\\evil.example\\share\\doc.pdf",
             L"//evil.example/share/doc.pdf",
             L"\\\\?\\C:\\Users\\Alice\\doc.pdf",
             L"\\\\.\\COM1",
             L"\\??\\C:\\Users\\Alice\\doc.pdf",
         }) {
        auto r = ValidateLaunchTarget(std::wstring_view(badW), policy);
        CHECK(!r.ok);
        CHECK(!r.errorWide.empty());
    }
}

void testRejectNtfsAdsTraversalAndMalformedPaths() {
    LaunchTargetPolicy policy{};
    for (const char* bad : {
             "C:\\Users\\Alice\\file.txt:stream",
             "C:\\Users\\Alice\\file.txt:$DATA",
             "C:\\Users\\Alice\\doc.pdf:evil.exe",
             "C:\\Users:ads\\Alice\\doc.pdf",
             "C:\\Users\\Alice\\..\\Windows\\win.ini",
             "C:\\Users\\Alice\\.\\doc.pdf",
             "C:\\Users\\Alice\\evil.exe.",
             "C:\\Users\\Alice\\evil.exe ",
             "C:\\Users\\Alice\\dir.\\doc.pdf",
             "C:\\Users\\Alice\\doc<1>.pdf",
             "C:\\Users\\Alice\\doc|1.pdf",
             "C:\\Users\\Alice\\doc*.pdf",
             "C:\\Users\\Alice\\doc?.pdf",
             "C:relative.txt",
             "relative\\file.txt",
             "\\Windows\\win.ini",
             " C:\\Users\\Alice\\doc.pdf",
             "C:\\Users\\Alice\\doc.pdf ",
             "C:\\Users\\Alice\\doc\r\n.pdf",
             "",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(bad), policy);
        CHECK(!r.ok);
        CHECK(!r.error.empty());
    }

    // 超长路径拒绝
    std::string tooLong = "C:\\Users\\" + std::string(2050, 'a') + ".txt";
    CHECK(!ValidateLaunchTarget(std::string_view(tooLong), policy).ok);

    // 内嵌 NUL 宽字符拒绝
    std::wstring withNul = L"C:\\Users\\Alice\\doc.pdf";
    withNul.push_back(L'\0');
    withNul.append(L".txt");
    CHECK(!ValidateLaunchTarget(std::wstring_view(withNul), policy).ok);
}

void testRejectDangerousExtensions() {
    LaunchTargetPolicy policy{};
    policy.blockDangerousExtensions = true;
    for (const char* ext : {
             ".exe", ".EXE", ".com", ".bat", ".BAT", ".cmd", ".ps1", ".ps2", ".psc1",
             ".ps1xml", ".psm1", ".psd1", ".vbs", ".vbe", ".js", ".jse", ".wsf", ".wsh",
             ".hta", ".scr", ".msi", ".msp", ".msix", ".appx", ".pif", ".lnk", ".LNK",
             ".url", ".website", ".scf", ".reg", ".inf", ".cpl", ".chm", ".msc",
             ".jar", ".dll", ".sys", ".ocx", ".application", ".appref-ms", ".diagcab",
             ".settingcontent-ms", ".gadget", ".iso", ".img", ".vhd", ".vhdx",
             ".py", ".pyw", ".sh",
         }) {
        std::string path = std::string("C:\\Users\\Alice\\payload") + ext;
        auto r = ValidateLaunchTarget(std::string_view(path), policy);
        CHECK(!r.ok);
        CHECK(!r.error.empty());
    }
}

void testRejectUnsafeProtocolsAndMalformedUrls() {
    LaunchTargetPolicy policy{};
    policy.allowHttps = true;
    policy.allowMailto = false;
    policy.allowControlledMsSettings = false;

    for (const char* badUrl : {
             "http://example.com",
             "HTTP://example.com/login",
             "file:///C:/Windows/System32/calc.exe",
             "file://attacker/share/a.txt",
             "ms-msdt:/id PCWDiagnostic",
             "search-ms:query=passwords",
             "javascript:alert(1)",
             "vbscript:msgbox(1)",
             "data:text/html,<script>alert(1)</script>",
             "smb://attacker/share",
             "ftp://example.com/file.zip",
             "mailto:user@example.com",
             "ms-settings:display",
             "https://",
             "https://user@example.com/path",
             "https://example.com/with space",
             "https://example.com/back\\slash",
             "https://example.com:0/path",
             "https://example.com:70000/path",
             "https://..example.com/path",
             "https://example.com./path",
             "https://[invalid",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(badUrl), policy);
        CHECK(!r.ok);
        CHECK(!r.error.empty());
    }
}

void testAllowValidTargetsAndControlledAllowlist() {
    // 1. 合法 HTTPS URL 与安全本地路径
    LaunchTargetPolicy defaultPolicy{};
    for (const char* goodHttps : {
             "https://example.com",
             "https://example.com/docs?q=1&b=2#top",
             "HTTPS://Sub.Example.COM:8443/a/b",
             "https://[::1]:8443/status",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(goodHttps), defaultPolicy);
        CHECK(r.ok);
        CHECK(r.kind == LaunchTargetKind::HttpsUrl);
    }

    for (const char* goodPath : {
             "C:\\Users\\Alice\\Documents\\report.pdf",
             "D:/Workspace/DotIsle/README.md",
             "C:\\Users\\Alice\\Projects",
             "E:\\Music\\cover.png",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(goodPath), defaultPolicy);
        CHECK(r.ok);
        CHECK(r.kind == LaunchTargetKind::LocalPath);
    }

    // 宽字符中文路径
    {
        auto r = ValidateLaunchTarget(std::wstring_view(L"C:\\Users\\Alice\\文档\\年度报告.docx"), defaultPolicy);
        CHECK(r.ok);
        CHECK(r.kind == LaunchTargetKind::LocalPath);
    }

    // 2. mailto 仅在显式允许时放行
    LaunchTargetPolicy mailtoPolicy{};
    mailtoPolicy.allowMailto = true;
    {
        auto r = ValidateLaunchTarget(std::string_view("mailto:support@example.com?subject=hi"), mailtoPolicy);
        CHECK(r.ok);
        CHECK(r.kind == LaunchTargetKind::MailtoUrl);
        CHECK(!ValidateLaunchTarget(std::string_view("mailto:invalid-address"), mailtoPolicy).ok);
        CHECK(!ValidateLaunchTarget(std::string_view("mailto:@example.com"), mailtoPolicy).ok);
        CHECK(!ValidateLaunchTarget(std::string_view("mailto:a@b@c.com"), mailtoPolicy).ok);
    }

    // 3. 受控 ms-settings 白名单
    LaunchTargetPolicy settingsPolicy{};
    settingsPolicy.allowHttps = false;
    settingsPolicy.allowLocalPath = false;
    settingsPolicy.allowControlledMsSettings = true;
    for (const char* allowedUri : {
             "ms-settings:",
             "ms-settings:display",
             "ms-settings:network",
             "ms-settings:bluetooth",
             "ms-settings:clipboard",
             "ms-settings:powersleep",
             "ms-settings:notifications",
         }) {
        auto r = ValidateLaunchTarget(std::string_view(allowedUri), settingsPolicy);
        CHECK(r.ok);
        CHECK(r.kind == LaunchTargetKind::ControlledProtocol);
    }
    CHECK(!ValidateLaunchTarget(std::string_view("ms-settings:notifications-evil"), settingsPolicy).ok);
    CHECK(!ValidateLaunchTarget(std::string_view("ms-settings:developers"), settingsPolicy).ok);
    CHECK(!ValidateLaunchTarget(std::string_view("ms-msdt:/id"), settingsPolicy).ok);
    CHECK(!ValidateLaunchTarget(std::string_view("https://example.com"), settingsPolicy).ok);
}

void testOnlineLyricsRandomPipeName() {
    using namespace island::lyrics_pipe;
    const std::array<uint8_t, 16> rnd1{
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
    };
    const std::array<uint8_t, 16> rnd2{
        0xaa, 0xbb, 0xcc, 0xdd, 0x11, 0x22, 0x33, 0x44,
        0x55, 0x66, 0x77, 0x88, 0x99, 0x00, 0xab, 0xcd,
    };

    const std::wstring name1 = formatRandomPipeName(4242, rnd1);
    const std::wstring name2 = formatRandomPipeName(4242, rnd2);
    CHECK(name1 == L"\\\\.\\pipe\\DotIsle.LyricStdout.4242.0123456789abcdeffedcba9876543210");
    CHECK(name1 != name2);
    CHECK(isRandomLyricPipeName(name1));
    CHECK(isRandomLyricPipeName(name2));

    // 拒绝旧版可预测递增序号命名与畸形管道名
    CHECK(!isRandomLyricPipeName(L"\\\\.\\pipe\\DotIsle.LyricStdout.4242.1"));
    CHECK(!isRandomLyricPipeName(L"\\\\.\\pipe\\DotIsle.LyricStdout.4242.0123456789abcdef"));
    CHECK(!isRandomLyricPipeName(L"\\\\.\\pipe\\DotIsle.LyricStdout.4242.0123456789abcdeffedcba987654321g"));
    CHECK(!isRandomLyricPipeName(L"\\\\.\\pipe\\OtherPipe.4242.0123456789abcdeffedcba9876543210"));
}

void testAumidValidation() {
    for (const char* good : {
             "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App",
             "Microsoft.ScreenSketch_8wekyb3d8bbwe!App",
             "QQNT",
             "com.squirrel.Discord.Discord",
             "DotIsle.App-6.0+stable!Main",
         }) {
        CHECK(isValidAumid(std::string_view(good)));
    }
    for (const wchar_t* goodW : {
             L"Microsoft.WindowsStore_8wekyb3d8bbwe!App",
             L"Tencent.WeChat!App",
         }) {
        CHECK(isValidAumid(std::wstring_view(goodW)));
    }

    for (const char* bad : {
             "",
             " ",
             "Microsoft.App!Main --arg",
             "Microsoft.App\r\n!Main",
             "Microsoft.App\t!Main",
             "..\\..\\Windows\\System32\\cmd.exe",
             "sub/app",
             "sub\\app",
             "App..Evil",
             ".LeadingDot",
             "TrailingDot.",
             "https://evil.example",
             "file:evil",
             "App&calc.exe",
             "App|whoami",
             "App\"quote",
             "App;cmd",
         }) {
        CHECK(!isValidAumid(std::string_view(bad)));
    }
    std::string tooLong(257, 'A');
    CHECK(!isValidAumid(std::string_view(tooLong)));

    std::wstring badWideWithNul = L"Microsoft.App";
    badWideWithNul.push_back(L'\0');
    badWideWithNul.append(L"!App");
    CHECK(!isValidAumid(std::wstring_view(badWideWithNul)));
    CHECK(!isValidAumid(std::wstring_view(L"应用名含中文")));
}

} // namespace

int main() {
    testRejectUncDeviceAndNtNamespace();
    testRejectNtfsAdsTraversalAndMalformedPaths();
    testRejectDangerousExtensions();
    testRejectUnsafeProtocolsAndMalformedUrls();
    testAllowValidTargetsAndControlledAllowlist();
    testOnlineLyricsRandomPipeName();
    testAumidValidation();
    std::printf("launch_target_security_test PASSED\n");
    return 0;
}
