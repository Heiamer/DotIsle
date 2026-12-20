#include "display_link.h"
#include "widget_target_security.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "CHECK FAILED at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define WTS_CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

} // namespace

int main() {
    using namespace island::widget_security;
    namespace fs = std::filesystem;

    // 1. Syntax validation: valid Windows local drive paths
    WTS_CHECK(isSafeLocalDrivePathSyntax(L"C:\\Users\\DotIsle\\Data"));
    WTS_CHECK(isSafeLocalDrivePathSyntax(L"D:/Apps/MyApp.exe"));
    WTS_CHECK(isSafeLocalDrivePathSyntax(L"E:\\"));
    WTS_CHECK(isSafeLocalDrivePathSyntax(L"c:\\Program Files\\Tool\\app.exe"));

    // 2. Syntax validation: reject UNC paths, device paths, extended UNC, relative paths, traversal, ADS, control chars
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L""));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"\\\\attacker\\share\\evil.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"//attacker/share/evil.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"\\\\?\\UNC\\attacker\\share\\evil.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"\\\\?\\C:\\Windows\\System32\\cmd.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"\\\\.\\PhysicalDrive0"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"\\\\.\\pipe\\DotIsle"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"//./C:/Windows"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"relative\\path\\app.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:relative.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"/etc/passwd"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:\\Users\\..\\Windows\\System32\\cmd.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:/Users/../Windows/notepad.exe"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:\\Users\\DotIsle\\.."));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:\\Users\\DotIsle\\file.exe:ads"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:\\Users\\DotIsle\\bad\npath"));
    WTS_CHECK(!isSafeLocalDrivePathSyntax(L"C:\\Users\\DotIsle\\bad\x01path"));

    // 3. HTTPS URL validation
    WTS_CHECK(isSafeHttpsUrl(L"https://example.com"));
    WTS_CHECK(isSafeHttpsUrl(L"HTTPS://docs.example.com/path?q=1"));
    WTS_CHECK(!isSafeHttpsUrl(L"http://example.com"));
    WTS_CHECK(!isSafeHttpsUrl(L"file:///C:/Windows/System32/cmd.exe"));
    WTS_CHECK(!isSafeHttpsUrl(L"javascript:alert(1)"));
    WTS_CHECK(!isSafeHttpsUrl(L"https://"));
    WTS_CHECK(!isSafeHttpsUrl(L"https:///leading-slash"));
    WTS_CHECK(!isSafeHttpsUrl(L"https://example.com/bad\r\nheader"));
    WTS_CHECK(!isSafeHttpsUrl(L"https://example.com/with space"));

    // 4. Launcher file extension allowlist: only .exe allowed, dangerous scripts/bypasses rejected
    WTS_CHECK(isAllowedLauncherFileExtension(L".exe"));
    WTS_CHECK(isAllowedLauncherFileExtension(L".EXE"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L""));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".bat"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".cmd"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".ps1"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".vbs"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".hta"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".js"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".wsf"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".lnk"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".scr"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".msi"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".com"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".reg"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".cpl"));
    WTS_CHECK(!isAllowedLauncherFileExtension(L".txt"));

    // 5. High-level reject checks for UNC/device/traversal in validateFolderTarget & validateLauncherTarget
    WTS_CHECK(validateFolderTarget(L"\\\\attacker\\share\\folder").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateFolderTarget(L"//attacker/share/folder").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateFolderTarget(L"\\\\?\\UNC\\attacker\\share").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateFolderTarget(L"\\\\.\\C:\\Windows").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateFolderTarget(L"C:\\Temp\\..\\Windows").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateFolderTarget(L"https://example.com").kind == TargetActionKind::Invalid);

    WTS_CHECK(validateLauncherTarget(L"\\\\attacker\\share\\app.exe").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(L"//attacker/share/app.exe").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(L"\\\\?\\UNC\\attacker\\share\\app.exe").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(L"\\\\.\\C:\\app.exe").kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(L"C:\\Temp\\..\\app.exe").kind == TargetActionKind::Invalid);
    const auto webRes = validateLauncherTarget(L"https://dotisle.dev/docs");
    WTS_CHECK(webRes.kind == TargetActionKind::WebUrl && webRes.target == L"https://dotisle.dev/docs");

    // 6. Filesystem-backed validation (directories, non-directories, .exe vs dangerous scripts)
    std::error_code ec;
    const fs::path tempRoot = fs::temp_directory_path(ec) / L"dotisle_widget_target_security_test";
    WTS_CHECK(!ec);
    fs::remove_all(tempRoot, ec);
    const fs::path subDir = tempRoot / L"local_folder";
    fs::create_directories(subDir, ec);
    WTS_CHECK(!ec);

    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ignore;
            fs::remove_all(dir, ignore);
        }
    } cleanup{tempRoot};

    const fs::path exeFile = tempRoot / L"safe_app.exe";
    const fs::path batFile = tempRoot / L"evil.bat";
    const fs::path ps1File = tempRoot / L"evil.ps1";
    const fs::path lnkFile = tempRoot / L"shortcut.lnk";
    for (const auto& f : {exeFile, batFile, ps1File, lnkFile}) {
        std::ofstream ofs(f, std::ios::binary | std::ios::trunc);
        ofs << "test";
        WTS_CHECK(ofs.good());
    }

    // Folder validation: accepts real directory, rejects files and non-existent paths
    const auto dirRes = validateResolvedFolderPath(subDir);
    WTS_CHECK(dirRes.kind == TargetActionKind::LocalDirectory && !dirRes.target.empty());
    WTS_CHECK(validateResolvedFolderPath(exeFile).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateResolvedFolderPath(batFile).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateResolvedFolderPath(tempRoot / L"missing_dir").kind == TargetActionKind::Invalid);

    // Launcher validation: accepts .exe and local directory, rejects scripts and missing files
    const auto appRes = validateResolvedLauncherPath(exeFile, exeFile.extension().wstring());
    WTS_CHECK(appRes.kind == TargetActionKind::LocalApp && !appRes.target.empty());
    const auto launchDirRes = validateResolvedLauncherPath(subDir, subDir.extension().wstring());
    WTS_CHECK(launchDirRes.kind == TargetActionKind::LocalDirectory && !launchDirRes.target.empty());
    WTS_CHECK(validateResolvedLauncherPath(batFile, batFile.extension().wstring()).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateResolvedLauncherPath(ps1File, ps1File.extension().wstring()).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateResolvedLauncherPath(lnkFile, lnkFile.extension().wstring()).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateResolvedLauncherPath(tempRoot / L"missing.exe", L".exe").kind == TargetActionKind::Invalid);

#ifdef _WIN32
    // Full end-to-end string API on Windows where tempRoot is a real local drive path (e.g. C:\...)
    WTS_CHECK(validateFolderTarget(subDir.wstring()).kind == TargetActionKind::LocalDirectory);
    WTS_CHECK(validateFolderTarget(exeFile.wstring()).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(exeFile.wstring()).kind == TargetActionKind::LocalApp);
    WTS_CHECK(validateLauncherTarget(subDir.wstring()).kind == TargetActionKind::LocalDirectory);
    WTS_CHECK(validateLauncherTarget(batFile.wstring()).kind == TargetActionKind::Invalid);
    WTS_CHECK(validateLauncherTarget(ps1File.wstring()).kind == TargetActionKind::Invalid);
#endif

    // 7. Shared path_security canonical checks and display_link parity
    WTS_CHECK(island::path_security::isSafeCanonicalWindowsPath(L"C:\\Users\\DotIsle\\app.exe"));
    WTS_CHECK(island::path_security::isSafeCanonicalWindowsPath(L"\\\\?\\C:\\Users\\DotIsle\\app.exe"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L"\\\\?\\UNC\\attacker\\share\\app.exe"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L"\\\\attacker\\share\\app.exe"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L"//attacker/share/app.exe"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L"C:\\Users\\DotIsle\\app.exe:ads"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L"\\\\?\\C:\\Users\\DotIsle\\app.exe:ads"));
    WTS_CHECK(!island::path_security::isSafeCanonicalWindowsPath(L""));
    WTS_CHECK(island::classifyDisplayLink(L"").kind == island::DisplayLinkKind::Empty);
    WTS_CHECK(!island::displayLinkValid(L"//attacker/share/doc.txt"));
    WTS_CHECK(!island::displayLinkValid(L"\\\\.\\pipe\\DotIsle"));
    WTS_CHECK(island::classifyResolvedLocalPath(subDir, L"").kind == island::DisplayLinkKind::LocalDirectory);
    WTS_CHECK(island::classifyResolvedLocalPath(exeFile, L".exe").kind == island::DisplayLinkKind::Invalid);
#ifdef _WIN32
    WTS_CHECK(island::path_security::normalizeCanonicalOutput(L"\\\\?\\C:\\Users\\DotIsle\\app.exe") ==
              L"C:\\Users\\DotIsle\\app.exe");
#endif

    if (g_failures != 0) {
        std::cerr << "widget_target_security_test FAILED (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "widget_target_security_test PASSED\n";
    return 0;
}
