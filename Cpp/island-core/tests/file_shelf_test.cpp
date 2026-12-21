#include "file_shelf.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace island;

namespace {

void expect(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

Path makeTempDir(const wchar_t* tag) {
    auto base = std::filesystem::temp_directory_path() / (Text(L"dotisle-shelf-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base);
    return base;
}

} // namespace

int main() {
    HRESULT hr = OleInitialize(nullptr);
    expect(SUCCEEDED(hr), "OleInitialize succeeds");

    // 1. Path security validation: reject UNC, device paths, ADS, command injection, relative paths
    expect(!FileShelf::validateLocalPath(L"").ok, "rejects empty path");
    expect(!FileShelf::validateLocalPath(L"\\\\server\\share\\file.txt").ok, "rejects UNC path");
    expect(!FileShelf::validateLocalPath(L"//server/share/file.txt").ok, "rejects forward-slash UNC path");
    expect(!FileShelf::validateLocalPath(L"\\\\?\\UNC\\server\\share\\file.txt").ok, "rejects extended UNC path");
    expect(!FileShelf::validateLocalPath(L"\\\\.\\PhysicalDrive0").ok, "rejects device path");
    expect(!FileShelf::validateLocalPath(L"\\??\\C:\\Windows\\System32\\cmd.exe").ok, "rejects NT namespace path");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt:evil.exe").ok, "rejects NTFS alternate data stream");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt & calc.exe").ok, "rejects command injection &");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt | whoami").ok, "rejects command injection pipe");
    expect(!FileShelf::validateLocalPath(L"ms-msdt:/id PCWDiagnostic").ok, "rejects URI scheme");
    expect(!FileShelf::validateLocalPath(L"relative\\file.txt").ok, "rejects relative path");

    // 2. Dangerous executable/script extension blocking
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\tool.exe"), "blocks .exe");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\run.BAT"), "blocks .BAT case-insensitively");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\script.ps1"), "blocks .ps1");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\evil.vbs"), "blocks .vbs");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\drop.lnk"), "blocks .lnk");
    expect(!FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\notes.txt"), "allows .txt");
    expect(!FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\photo.png"), "allows .png");

    // 3. Real local file staging, persistence, missing-file detection, and dangerous open rejection
    Path dir = makeTempDir(L"main");
    Path txtFile = dir / L"sample.txt";
    Path batFile = dir / L"danger.bat";
    {
        std::ofstream(txtFile) << "hello dotisle";
        std::ofstream(batFile) << "@echo off\n";
    }

    FileShelf shelf;
    shelf.load(dir, 10);
    expect(shelf.items().empty(), "clean shelf starts empty (zero fake entries)");

    Text txtId = shelf.addPath(txtFile.wstring());
    expect(!txtId.empty(), "adds real local txt file");
    expect(shelf.items().size() == 1, "shelf count is 1");
    expect(!shelf.items().front().missing, "staged file is present");

    Text batId = shelf.addPath(batFile.wstring());
    expect(!batId.empty(), "stages bat file for reveal/drag");
    bool blockedDangerousOpen = false;
    try {
        shelf.openItem(batId);
    } catch (const wchar_t*) {
        blockedDangerousOpen = true;
    }
    expect(blockedDangerousOpen, "openItem strictly blocks dangerous .bat execution");

    // Delete txt file on disk and verify honest missing-file detection
    std::filesystem::remove(txtFile);
    shelf.refreshAvailability();
    bool foundMissing = false;
    for (const auto& item : shelf.items()) {
        if (item.id == txtId) foundMissing = item.missing;
    }
    expect(foundMissing, "deleted file is honestly marked missing");

    bool rejectedMissingOpen = false;
    try {
        shelf.openItem(txtId);
    } catch (const wchar_t*) {
        rejectedMissingOpen = true;
    }
    expect(rejectedMissingOpen, "openItem rejects deleted/missing file");

    // Reload from disk and verify persistence
    FileShelf reloaded;
    reloaded.load(dir, 10);
    expect(reloaded.items().size() == 2, "persisted items reload cleanly");
    expect(reloaded.remove(batId), "remove deletes staged entry");
    reloaded.clear();
    expect(reloaded.items().empty(), "clear empties shelf");

    // 4. Corrupted file_shelf.json must be preserved byte-for-byte and block overwrites
    Path corruptDir = makeTempDir(L"corrupt");
    Path corruptFile = corruptDir / L"file_shelf.json";
    const std::string corruptPayload = "[{\"id\":\"sh-1\", CORRUPT_JSON";
    {
        std::ofstream(corruptFile, std::ios::binary) << corruptPayload;
    }
    FileShelf broken;
    broken.load(corruptDir, 10);
    expect(!broken.error().empty(), "corrupted file_shelf.json sets store error");
    bool blockedWrite = false;
    try {
        broken.clear();
    } catch (const wchar_t*) {
        blockedWrite = true;
    }
    expect(blockedWrite, "corrupted shelf refuses overwrite");
    std::ifstream verifyCorrupt(corruptFile, std::ios::binary);
    std::string afterBytes((std::istreambuf_iterator<char>(verifyCorrupt)), std::istreambuf_iterator<char>());
    expect(afterBytes == corruptPayload, "corrupted file_shelf.json preserved byte-for-byte");

    // 5. OLE IDropTarget COM lifecycle sanity check
    IDropTarget* target = FileShelf::createDropTarget([](std::vector<Text>) {});
    expect(target != nullptr, "createDropTarget returns valid IDropTarget");
    IDropTarget* qiTarget = nullptr;
    expect(SUCCEEDED(target->QueryInterface(IID_IDropTarget, reinterpret_cast<void**>(&qiTarget))) && qiTarget == target, "IDropTarget QueryInterface succeeds");
    qiTarget->Release();
    target->Release();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(corruptDir, ec);
    OleUninitialize();
    std::printf("file_shelf_test: ALL PASS\n");
    return 0;
}
