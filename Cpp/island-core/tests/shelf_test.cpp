// DotIsle OLE drag-and-drop file shelf unit tests (portable C++23)
#include "shelf.h"
#include "i18n.h"
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace island::shelf;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

int main() {
    const fs::path tmpDir = fs::temp_directory_path() / L"dotisle_shelf_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const fs::path fileA = tmpDir / L"report.pdf";
    const fs::path fileB = tmpDir / L"photo.png";
    const fs::path subDir = tmpDir / L"docs";
    fs::create_directories(subDir, ec);
    {
        std::ofstream(fileA, std::ios::binary) << "hello world";
        std::ofstream(fileB, std::ios::binary) << std::string(2048, 'x');
        std::ofstream(subDir / L"a.txt", std::ios::binary) << "1234";
        std::ofstream(subDir / L"b.txt", std::ios::binary) << "5678";
    }

    // 1. Add files, metadata, and deduplication
    {
        ShelfStore store;
        CHECK(store.empty(), "starts empty");
        CHECK(store.config().mode == TransferMode::Copy, "default mode is Copy");
        CHECK(store.config().maxItems == kDefaultMaxItems, "default maxItems is 20");
        CHECK(!store.config().persistOnExit, "default persistOnExit is false");
        CHECK(store.config().showPreviewBadge, "default showPreviewBadge is true");

        size_t added = store.addPaths({fileA.wstring(), fileB.wstring(), subDir.wstring()});
        CHECK(added == 3, "adds 3 paths");
        CHECK(store.size() == 3, "store has 3 items");
        CHECK(store.items()[0].displayName == L"docs", "most recent item is at front");
        CHECK(store.items()[0].isDirectory, "docs detected as directory");
        CHECK(store.items()[0].fileCount == 2, "docs fileCount is 2");
        CHECK(store.items()[0].sizeBytes == 8, "docs sizeBytes sums immediate files");

        const auto* itemB = store.findById(store.items()[1].id);
        CHECK(itemB != nullptr && itemB->displayName == L"photo.png", "photo.png present");
        CHECK(itemB->sizeBytes == 2048, "photo.png sizeBytes is 2048");
        CHECK(!itemB->missing, "photo.png exists");

        // Deduplication moves existing path to front without creating duplicate
        size_t dupAdded = store.addPaths({L"  \"" + fileA.wstring() + L"\"  "});
        CHECK(dupAdded == 1, "re-adding existing quoted path updates it");
        CHECK(store.size() == 3, "deduplicated count remains 3");
        CHECK(store.items()[0].displayName == L"report.pdf", "deduplicated item promoted to front");
    }

    // 2. Capacity enforcement and mode/config updates
    {
        ShelfStore store;
        store.setMaxItems(2);
        CHECK(store.config().maxItems == 2, "maxItems updated to 2");
        store.addPaths({fileA.wstring(), fileB.wstring(), subDir.wstring()});
        CHECK(store.size() == 2, "capacity cap trims to 2 items");

        store.setMode(TransferMode::Move);
        CHECK(store.config().mode == TransferMode::Move, "mode switched to Move");
        CHECK(modeToString(store.config().mode) == L"move", "modeToString move");
        CHECK(modeFromString(L"copy") == TransferMode::Copy, "modeFromString copy");

        store.setMaxItems(500);
        CHECK(store.config().maxItems == kMaxMaxItems, "maxItems clamped to upper bound");
        store.setMaxItems(0);
        CHECK(store.config().maxItems == kMinMaxItems, "maxItems clamped to lower bound");
        CHECK(store.size() == 1, "existing items trimmed when maxItems lowered");
    }

    // 3. Missing-file detection, validPathsForDrag, and pruneMissing
    {
        ShelfStore store;
        const fs::path tempFile = tmpDir / L"ephemeral.txt";
        { std::ofstream(tempFile) << "bye"; }
        store.addPaths({fileA.wstring(), tempFile.wstring()});
        CHECK(store.size() == 2, "2 items staged");

        fs::remove(tempFile, ec);
        size_t missing = store.validateAll();
        CHECK(missing == 1, "validateAll detects 1 missing file");

        auto dragPaths = store.validPathsForDrag();
        CHECK(dragPaths.size() == 1 && dragPaths[0] == normalizePath(fileA.wstring()),
              "validPathsForDrag skips missing file");

        size_t pruned = store.pruneMissing();
        CHECK(pruned == 1 && store.size() == 1, "pruneMissing removes stale entry");

        CHECK(store.removeById(store.items()[0].id), "removeById removes remaining item");
        CHECK(store.empty(), "store is empty after removeById");
    }

    // 4. Drop effect modifier overrides (Ctrl = Copy, Shift = Move)
    {
        const uint32_t both = kDropEffectCopy | kDropEffectMove;
        CHECK(resolveDropEffect(TransferMode::Copy, 0, both) == kDropEffectCopy, "Copy default");
        CHECK(resolveDropEffect(TransferMode::Move, 0, both) == kDropEffectMove, "Move default");
        CHECK(resolveDropEffect(TransferMode::Move, kKeyStateControl, both) == kDropEffectCopy,
              "Ctrl overrides Move -> Copy");
        CHECK(resolveDropEffect(TransferMode::Copy, kKeyStateShift, both) == kDropEffectMove,
              "Shift overrides Copy -> Move");
        CHECK(resolveDropEffect(TransferMode::Move, 0, kDropEffectCopy) == kDropEffectCopy,
              "Fallback when target only allows Copy");
        CHECK(resolveDropEffect(TransferMode::Copy, 0, kDropEffectNone) == kDropEffectNone,
              "None when target disallows all");
    }

    // 5. Formatting and DropAction parsing
    {
        CHECK(formatByteSize(512) == L"512 B", "format bytes");
        CHECK(formatByteSize(2048) == L"2.0 KB", "format KB");
        CHECK(formatByteSize(5u * 1024u * 1024u) == L"5.0 MB", "format MB");
        CHECK(dropActionFromString(L"copy") == DropAction::CopyToFolder, "dropAction copy");
        CHECK(dropActionFromString(L"move") == DropAction::MoveToFolder, "dropAction move");
        CHECK(dropActionFromString(L"stage") == DropAction::Stage, "dropAction stage");
        CHECK(dropActionToString(DropAction::MoveToFolder) == L"move", "dropActionToString move");
    }

    // 6. Safe path validation, TTL expiry, size limits, lifecycle config, and mock action adapter
    {
        CHECK(!isSafeShelfPath(L""), "rejects empty path");
        CHECK(!isSafeShelfPath(L"relative/path.txt"), "rejects relative path");
        CHECK(!isSafeShelfPath(L"C:\\Users\\..\\Windows\\win.ini"), "rejects traversal path");
        CHECK(!isSafeShelfPath(L"\\\\server\\share\\file.txt"), "rejects UNC path");
        CHECK(!isSafeShelfPath(L"\\\\.\\PhysicalDrive0"), "rejects device namespace");
        CHECK(isSafeShelfPath(fileA.wstring()), "accepts valid local path");

        struct MockAdapter : IShelfActionAdapter {
            std::wstring openedPath;
            std::vector<std::wstring> copiedPaths;
            bool openContainingFolder(const std::wstring& path) override {
                openedPath = path;
                return true;
            }
            bool copyPathsToClipboard(const std::vector<std::wstring>& paths) override {
                copiedPaths = paths;
                return true;
            }
        };

        ShelfStore store;
        auto adapter = std::make_shared<MockAdapter>();
        store.setActionAdapter(adapter);
        store.setTtlMinutes(10);
        store.setClearOnExit(true);
        CHECK(!store.config().persistOnExit && store.config().clearOnExit, "clearOnExit synced with persistOnExit");

        size_t staged = store.addPaths({fileA.wstring(), L"../bad.txt", fileB.wstring()}, true, 1000);
        CHECK(staged == 2, "safe validation accepts 2 valid files and rejects traversal");
        CHECK(store.totalSizeBytes() == 11 + 2048, "totalSizeBytes sums staged files");
        CHECK(store.items()[0].fileType == L"PNG", "extracts uppercase extension as fileType");

        ShelfConfig tight = store.config();
        tight.maxSingleFileBytes = 1024;
        tight.maxTotalBytes = 2000;
        store.setConfig(tight);
        CHECK(store.exceedsSingleFileLimit(store.items()[0]), "detects single file limit exceeded");
        CHECK(store.exceedsTotalSizeLimit(), "detects total size limit exceeded");

        CHECK(store.openContainingFolder(store.items()[0].id), "mock openContainingFolder succeeds");
        CHECK(adapter->openedPath == store.items()[0].path, "mock adapter received exact path");
        auto copied = store.copyPaths();
        CHECK(copied.size() == 2 && adapter->copiedPaths.size() == 2, "mock copyPaths copied all items");

        // Advance time by 5 minutes (< 10 min TTL) -> nothing pruned
        CHECK(store.pruneExpired(1000 + 300) == 0, "no items expired before TTL");
        // Refresh fileA at t=1500
        store.addPaths({fileA.wstring()}, true, 1500);
        // At t=1700, fileB (staged at 1000, age=700s >= 600s) expires, fileA (age=200s) survives
        CHECK(store.pruneExpired(1700) == 1, "pruneExpired removes only expired item");
        CHECK(store.size() == 1 && store.items()[0].displayName == L"report.pdf", "fresh item survives TTL");

        // Disabled shelf rejects new drops
        store.setEnabled(false);
        CHECK(store.addPaths({fileB.wstring()}, true, 1800) == 0, "disabled shelf ignores addPaths");
    }

    // 7. Shelf shell-open path security (UNC, device namespaces, dangerous executables/scripts vs safe local files)
    {
        // Reject UNC & Windows device namespace paths
        CHECK(!island::dnd::isSafeShelfOpenPath(L""), "openPath rejects empty path");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"\\\\attacker\\share\\report.pdf"), "openPath rejects UNC backslash");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"//attacker/share/report.pdf"), "openPath rejects UNC forward slash");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"\\\\?\\C:\\Users\\Alice\\report.pdf"),
              "openPath rejects \\\\?\\ extended path");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"\\\\?\\UNC\\attacker\\share\\report.pdf"),
              "openPath rejects \\\\?\\UNC path");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"\\\\.\\PhysicalDrive0"), "openPath rejects \\\\.\\ device path");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\..\\Windows\\win.ini"),
              "openPath rejects path traversal");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\report.pdf:evil.exe"),
              "openPath rejects NTFS ADS colon");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"relative\\report.pdf"), "openPath rejects relative path");

        // Reject all dangerous executable, script, shortcut, and long shell-executed extensions (case-insensitive)
        const wchar_t* kDangerousExts[] = {
            L".exe",
            L".EXE",
            L".com",
            L".bat",
            L".BAT",
            L".cmd",
            L".ps1",
            L".Ps1",
            L".psm1",
            L".vbs",
            L".vbe",
            L".js",
            L".jse",
            L".wsf",
            L".wsh",
            L".hta",
            L".scr",
            L".msi",
            L".msp",
            L".pif",
            L".lnk",
            L".LNK",
            L".cpl",
            L".reg",
            L".inf",
            L".msc",
            L".jar",
            L".settingcontent-ms",
            L".SETTINGCONTENT-MS",
            L".appref-ms",
            L".library-ms",
            L".searchConnector-ms",
            L".url",
            L".URL",
            L".chm",
            L".diagcab",
            L".iso",
            L".scf",
            L".jnlp",
            L".vhd",
            L".vhdx",
            L".sct",
            L".unknownext",
        };
        for (const wchar_t* ext : kDangerousExts) {
            const std::wstring candidate = std::wstring(L"C:\\Users\\Alice\\Downloads\\payload") + ext;
            CHECK(!island::dnd::isSafeShelfOpenPath(candidate), "openPath rejects dangerous extension");
        }
        // Reject double-extension and trailing dot/space Windows normalization bypasses
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\invoice.pdf.exe"),
              "openPath rejects double-extension .exe");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\payload.exe."),
              "openPath rejects trailing dot .exe bypass");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\payload.bat   "),
              "openPath rejects trailing space .bat bypass");
        CHECK(!island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\payload.settingcontent-ms. "),
              "openPath rejects trailing dot/space long dangerous extension bypass");

        // Allow safe local directories and normal document/image/media/archive files
        CHECK(island::dnd::isSafeShelfOpenPath(fileA.wstring()), "openPath accepts local PDF");
        CHECK(island::dnd::isSafeShelfOpenPath(fileB.wstring()), "openPath accepts local PNG");
        CHECK(island::dnd::isSafeShelfOpenPath(subDir.wstring()), "openPath accepts local directory");
        CHECK(island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\Documents\\"),
              "openPath accepts Windows local directory with trailing slash");
        CHECK(island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\Documents\\notes.docx"),
              "openPath accepts Windows local DOCX");
        CHECK(island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\Documents\\README.MARKDOWN"),
              "openPath accepts long safe extension .MARKDOWN");
        CHECK(island::dnd::isSafeShelfOpenPath(L"D:\\Media\\clip.mp4"), "openPath accepts Windows local MP4");
        CHECK(island::dnd::isSafeShelfOpenPath(L"D:\\Archives\\bundle.zip"), "openPath accepts Windows local ZIP");
        CHECK(island::dnd::isSafeShelfOpenPath(L"C:\\Users\\Alice\\Projects\\README"),
              "openPath accepts extensionless local path");
        CHECK(isSafeShelfOpenPathSyntax(L"C:\\Users\\Alice\\Projects\\my.app"),
              "syntax check allows dotted directory names for fs::is_directory handling");
    }

    // 7. Live localization for extractFileType (en-US & zh-CN)
    {
        auto findRepoRoot = []() -> fs::path {
#ifdef DOTISLE_REPO_ROOT
            {
                fs::path configured(DOTISLE_REPO_ROOT);
                if (fs::is_regular_file(configured / "Assets" / "Locales" / "zh-CN.json")) {
                    return configured;
                }
            }
#endif
            auto cur = fs::current_path();
            for (int i = 0; i < 6; ++i) {
                if (fs::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) {
                    return cur;
                }
                if (!cur.has_parent_path() || cur == cur.parent_path()) break;
                cur = cur.parent_path();
            }
            return {};
        };
        const auto root = findRepoRoot();
        CHECK(!root.empty(), "repo root found for locale catalog");
        if (!root.empty()) {
            island::i18n::setSystemLocaleOverrideForTest("en-US");
            island::i18n::init(root, "en-US");
            CHECK(extractFileType(L"C:\\docs", true) == L"Folder", "en-US folder type label");
            CHECK(extractFileType(L"C:\\README", false) == L"File", "en-US file type label");

            island::i18n::setSystemLocaleOverrideForTest("zh-CN");
            island::i18n::setLanguage("zh-CN");
            CHECK(extractFileType(L"C:\\docs", true) == L"\u6587\u4ef6\u5939", "zh-CN folder type label");
            CHECK(extractFileType(L"C:\\README", false) == L"\u6587\u4ef6", "zh-CN file type label");
            island::i18n::setSystemLocaleOverrideForTest("");
        }
    }

    fs::remove_all(tmpDir, ec);
    if (g_failures == 0) {
        std::printf("shelf_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "shelf_test: %d FAILURES\n", g_failures);
    return 1;
}
