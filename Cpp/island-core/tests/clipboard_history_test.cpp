#include "clipboard_history.h"
#include "settings_merge.h"
#include "utf8_util.h"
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
    auto base = std::filesystem::temp_directory_path() / (Text(L"dotisle-clip-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base);
    return base;
}

} // namespace

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    expect(SUCCEEDED(hr), "CoInitializeEx succeeds");

    {
    // 1. Privacy & password manager format recognition
    expect(ClipboardHistory::isExcludedFormatName(L"ExcludeClipboardContentFromMonitorProcessing"), "excludes Windows monitor-processing privacy format");
    expect(ClipboardHistory::isExcludedFormatName(L"CanIncludeInClipboardHistory"), "recognizes CanIncludeInClipboardHistory");
    expect(ClipboardHistory::isExcludedFormatName(L"Clipboard Viewer Ignore"), "excludes Clipboard Viewer Ignore");
    expect(ClipboardHistory::isExcludedFormatName(L"clipboard viewer ignore format"), "excludes case-insensitive viewer ignore");
    expect(ClipboardHistory::isExcludedFormatName(L"org.nspasteboard.ConcealedType"), "excludes ConcealedType");
    expect(!ClipboardHistory::isExcludedFormatName(L"Rich Text Format"), "does not exclude normal RTF format");

    // 2. Bounds clamping
    expect(ClipboardHistory::clampMaxItems(1) == ClipboardHistory::kMinItems, "clamps min items");
    expect(ClipboardHistory::clampMaxItems(9999) == ClipboardHistory::kMaxItems, "clamps max items");
    expect(ClipboardHistory::clampMaxItemBytes(16) == ClipboardHistory::kMinItemBytes, "clamps min item bytes");
    expect(ClipboardHistory::clampMaxItemBytes(9999999) == ClipboardHistory::kMaxItemBytes, "clamps max item bytes");

    // 3. Deduplication, privacy exclusion, truncation, pinning, eviction, persistence
    Path dir = makeTempDir(L"main");
    ClipboardHistory history;
    history.load(dir, 5, 1024, true);
    expect(history.items().empty(), "clean clipboard history starts empty (zero fake entries)");

    auto priv = history.recordText(L"super-secret-password", true);
    expect(!priv.captured && priv.excludedForPrivacy, "sensitive clipboard item is excluded");
    expect(history.suppressedPrivacyCount() == 1, "privacy skip counter increments");
    expect(history.items().empty(), "excluded item not stored");

    auto blank = history.recordText(L"   \t\r\n  ", false);
    expect(!blank.captured, "whitespace-only text ignored");

    auto r1 = history.recordText(L"first entry");
    auto r2 = history.recordText(L"second entry");
    expect(r1.captured && r2.captured && history.items().size() == 2, "two distinct entries recorded");
    expect(history.items().front().id == r2.id, "newest entry at front");

    // Deduplicate r1 -> moves to front without creating duplicate
    auto r1Dup = history.recordText(L"first entry");
    expect(r1Dup.captured && r1Dup.duplicate && r1Dup.id == r1.id, "duplicate promotes existing id");
    expect(history.items().size() == 2 && history.items().front().id == r1.id, "dedup preserves count and promotes");

    // Pin r1 and overflow maxItems (5) -> pinned item survives eviction
    expect(history.setPinned(r1.id, true), "pins r1");
    for (int i = 0; i < 8; ++i) {
        history.recordText(L"bulk-" + std::to_wstring(i));
    }
    expect(history.items().size() == 5, "enforces maxItems cap of 5");
    expect(history.items().front().id == r1.id && history.items().front().pinned, "pinned entry survives eviction");

    // Clear unpinned preserves pinned
    history.clear(false);
    expect(history.items().size() == 1 && history.items().front().id == r1.id, "clear(false) keeps pinned entry");

    // Oversized item truncation (maxBytes = 1024 -> 512 wchar_t)
    Text huge(2000, L'A');
    auto rHuge = history.recordText(huge);
    expect(rHuge.captured, "oversized entry captured with truncation");
    bool foundTruncated = false;
    for (const auto& item : history.items()) {
        if (item.id == rHuge.id) {
            foundTruncated = item.truncated && item.byteLength <= 1024;
        }
    }
    expect(foundTruncated, "oversized entry truncated within maxItemBytes");

    // Reload from disk
    ClipboardHistory reloaded;
    reloaded.load(dir, 5, 1024, true);
    expect(reloaded.items().size() == 2, "reloads persisted entries");
    expect(reloaded.remove(rHuge.id), "removes entry by id");
    reloaded.clear(true);
    expect(reloaded.items().empty(), "clear(true) removes all including pinned");

    // 3b. Multimodal image & files capture, search, and process blacklist
    reloaded.configure(10, 4096, true, {L"customvault.exe"});
    expect(reloaded.isProcessIgnored(L"1Password.exe"), "default blacklist blocks 1Password.exe");
    expect(reloaded.isProcessIgnored(L"C:\\Tools\\CustomVault.exe"), "custom blacklist blocks CustomVault.exe");
    expect(!reloaded.isProcessIgnored(L"notepad.exe"), "non-blacklisted process allowed");

    // Build a valid 2x2 32-bit DIB
    std::vector<uint8_t> dib(40 + 2 * 2 * 4, 0);
    dib[0] = 40; dib[4] = 2; dib[8] = 2; dib[12] = 1; dib[14] = 32; dib[20] = 16;
    auto imgRes = reloaded.recordImage(dib.data(), dib.size(), L"mspaint.exe", false);
    expect(imgRes.captured && !imgRes.id.empty(), "records valid DIB image into local cache");

    auto fileRes = reloaded.recordFiles({L"C:\\Temp\\demo.txt", L"C:\\Temp\\slides.pdf"}, L"explorer.exe", false);
    expect(fileRes.captured && !fileRes.id.empty(), "records file list entry");

    auto textRes = reloaded.recordText(L"DotIsle search keyword", false, L"notepad.exe");
    expect(textRes.captured, "records searchable text entry");

    auto searchText = reloaded.search(L"keyword", L"text", false, 20, 0);
    expect(static_cast<int>(searchText.GetNamedNumber(L"totalMatched", 0.0)) == 1 &&
               searchText.GetNamedArray(L"items").Size() == 1,
           "search filters by keyword and text kind");
    auto searchImg = reloaded.search(L"", L"image", false, 20, 0);
    expect(static_cast<int>(searchImg.GetNamedNumber(L"totalMatched", 0.0)) == 1,
           "search filters image entries");
    auto searchFiles = reloaded.search(L"slides.pdf", L"files", false, 20, 0);
    expect(static_cast<int>(searchFiles.GetNamedNumber(L"totalMatched", 0.0)) == 1,
           "search matches file paths");

    auto blockedProc = reloaded.recordText(L"vault secret", false, L"KeePassXC.exe");
    expect(!blockedProc.captured && blockedProc.excludedForPrivacy, "password manager owner process is excluded");

    // 3c. Arbitrary history entry ID copy-back, ClipboardAutoPaste settings.json persistence,
    //     HWND+PID safe pasteToWindow rejection, and CF_HDROP drag-out path collection (including '&' and '\'')
    reloaded.configure(10, 4096, true, {L"customvault.exe"}, true);
    expect(reloaded.autoPasteEnabled(), "autoPasteEnabled reflects configured flag");
    expect(reloaded.snapshot().GetNamedBoolean(L"autoPaste", false), "snapshot exposes autoPaste flag");
    expect(!ClipboardHistory::pasteToWindow(nullptr, 0, nullptr), "pasteToWindow rejects null HWND");
    expect(!ClipboardHistory::isTargetWindowSafeForAutoPaste(nullptr, 0, nullptr),
           "isTargetWindowSafeForAutoPaste rejects null HWND");

    // Own-process window and mismatched expectedPid must be strictly rejected
    HWND ownTestHwnd = CreateWindowExW(
        0, L"STATIC", L"dotisle-autopaste-self-test", WS_POPUP | WS_VISIBLE,
        0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (ownTestHwnd) {
        const uint32_t selfPid = static_cast<uint32_t>(GetCurrentProcessId());
        expect(!ClipboardHistory::isTargetWindowSafeForAutoPaste(ownTestHwnd, selfPid, ownTestHwnd),
               "isTargetWindowSafeForAutoPaste rejects own-process window");
        expect(!ClipboardHistory::pasteToWindow(ownTestHwnd, selfPid, ownTestHwnd),
               "pasteToWindow rejects own-process window");
        expect(!ClipboardHistory::isTargetWindowSafeForAutoPaste(ownTestHwnd, selfPid + 12345u, nullptr),
               "isTargetWindowSafeForAutoPaste rejects mismatched expectedPid");
        DestroyWindow(ownTestHwnd);
    }

    // Real settings.json write/reload persistence for ClipboardAutoPaste
    {
        Path settingsDir = makeTempDir(L"settings-autopaste");
        Path settingsFile = settingsDir / L"settings.json";
        // Clean install default must be false
        {
            const auto defaults = settings_merge::canonicalDefaultSettingsObject();
            const auto& defObj = defaults.asObject();
            const auto itDef = defObj.find("ClipboardAutoPaste");
            expect(itDef != defObj.end() && itDef->second.isBool() && !itDef->second.asBool(),
                   "canonical default ClipboardAutoPaste is false");
        }
        auto readFileUtf8 = [](const Path& p) -> std::string {
            std::ifstream in(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        // Write settings.json with ClipboardAutoPaste = true, reload from disk, and feed into ClipboardHistory
        {
            Object cfg;
            cfg.SetNamedValue(L"ClipboardHistoryEnabled", flag(true));
            cfg.SetNamedValue(L"ClipboardAutoPaste", flag(true));
            saveJson(settingsFile, cfg);
        }
        {
            const std::string rawUtf8 = readFileUtf8(settingsFile);
            backup::JsonValue parsed;
            std::string parseErr;
            expect(backup::parseJsonStrict(rawUtf8, parsed, &parseErr) && parsed.isObject(),
                   "reloaded settings.json parses cleanly");
            const auto merged = settings_merge::normalizeSettingsJsonValue(parsed);
            const auto& obj = merged.asObject();
            const auto apIt = obj.find("ClipboardAutoPaste");
            expect(apIt != obj.end() && apIt->second.isBool() && apIt->second.asBool(),
                   "ClipboardAutoPaste=true persists and reloads from settings.json");

            ClipboardHistory persistedAutoPaste;
            persistedAutoPaste.load(settingsDir, 20, 4096, true, {}, apIt->second.asBool());
            expect(persistedAutoPaste.autoPasteEnabled(),
                   "ClipboardHistory loaded from persisted settings.json enables autoPaste");
            expect(persistedAutoPaste.snapshot().GetNamedBoolean(L"autoPaste", false),
                   "ClipboardHistory snapshot reflects persisted ClipboardAutoPaste=true");
        }
        // Toggle back to false, write & reload
        {
            Object cfg;
            cfg.SetNamedValue(L"ClipboardHistoryEnabled", flag(true));
            cfg.SetNamedValue(L"ClipboardAutoPaste", flag(false));
            saveJson(settingsFile, cfg);
            const std::string rawUtf8 = readFileUtf8(settingsFile);
            backup::JsonValue parsed;
            std::string parseErr;
            expect(backup::parseJsonStrict(rawUtf8, parsed, &parseErr) && parsed.isObject(),
                   "toggled settings.json parses cleanly");
            const auto merged = settings_merge::normalizeSettingsJsonValue(parsed);
            const auto& obj = merged.asObject();
            const auto apIt = obj.find("ClipboardAutoPaste");
            expect(apIt != obj.end() && apIt->second.isBool() && !apIt->second.asBool(),
                   "ClipboardAutoPaste=false persists and reloads from settings.json");
        }
        std::error_code sEc;
        std::filesystem::remove_all(settingsDir, sEc);
    }

    Path dragFile = dir / L"R&D O'Reilly demo.txt";
    {
        std::ofstream(dragFile) << "clipboard drag payload";
    }
    auto realFileEntry = reloaded.recordFiles(
        {dragFile.wstring(), L"\\\\server\\share\\evil.txt", L"C:\\Temp\\..\\Windows\\win.ini"},
        L"explorer.exe",
        false);
    expect(realFileEntry.captured && !realFileEntry.id.empty(), "records file entry containing local (&/') and unsafe paths");
    auto newerText = reloaded.recordText(L"newer top entry", false, L"notepad.exe");
    expect(newerText.captured && reloaded.items().front().id == newerText.id, "newer text becomes latest entry");

    // Operate on non-latest history entry by ID (not limited to index 0)
    auto draggable = reloaded.collectDraggablePaths(realFileEntry.id);
    expect(draggable.size() == 1 && draggable.front() == dragFile.wstring(),
           "collectDraggablePaths allows valid '&'/'\\'' local filenames and filters UNC/traversal paths");
    expect(reloaded.collectDraggablePaths(newerText.id).empty(),
           "collectDraggablePaths returns empty for non-files text entry");
    expect(reloaded.copyBackToSystemClipboard(textRes.id),
           "copyBackToSystemClipboard succeeds for non-latest historical entry ID");

    // 4. Corrupted clipboard_history.json preserved byte-for-byte
    Path corruptDir = makeTempDir(L"corrupt");
    Path corruptFile = corruptDir / L"clipboard_history.json";
    const std::string corruptPayload = "[{\"id\":\"cb-bad\", BROKEN";
    {
        std::ofstream(corruptFile, std::ios::binary) << corruptPayload;
    }
    ClipboardHistory broken;
    broken.load(corruptDir, 20, 4096, true);
    expect(!broken.error().empty(), "corrupted clipboard_history.json sets error");
    auto blocked = broken.recordText(L"should not overwrite");
    expect(!blocked.captured, "corrupted history refuses new writes");
    std::ifstream verifyCorrupt(corruptFile, std::ios::binary);
    std::string afterBytes((std::istreambuf_iterator<char>(verifyCorrupt)), std::istreambuf_iterator<char>());
    expect(afterBytes == corruptPayload, "corrupted clipboard_history.json preserved byte-for-byte");

    // 5. imagePath preserved across load/record/persist and unsafe paths stripped
    Path imgDir = makeTempDir(L"imgpath");
    {
        std::ofstream(imgDir / L"clipboard_history.json", std::ios::binary) << R"([
            {"id":"cb-img-ok","text":"has-safe-image","pinned":false,"copiedAt":1700000100,"imagePath":"clipboard_images\\clip1.png"},
            {"id":"cb-img-bad","text":"has-evil-image","pinned":false,"copiedAt":1700000090,"imagePath":"../settings.json"}
        ])";
    }
    ClipboardHistory withImg;
    withImg.load(imgDir, 20, 4096, true);
    expect(withImg.items().size() == 2, "loaded both entries with imagePath");
    expect(withImg.items()[0].imagePath == L"clipboard_images/clip1.png", "valid imagePath normalized and retained");
    expect(withImg.items()[1].imagePath.empty(), "unsafe traversal imagePath stripped on load");
    auto rNew = withImg.recordText(L"after-image-load");
    expect(rNew.captured, "new text capture triggers persist");
    ClipboardHistory reloadedImg;
    reloadedImg.load(imgDir, 20, 4096, true);
    bool foundSafeImg = false;
    for (const auto& item : reloadedImg.items()) {
        if (item.id == L"cb-img-ok" && item.imagePath == L"clipboard_images/clip1.png") {
            foundSafeImg = true;
        }
        expect(item.imagePath.find(L"..") == Text::npos, "no traversal imagePath persisted");
    }
    expect(foundSafeImg, "valid imagePath survives persist and reload");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(corruptDir, ec);
    std::filesystem::remove_all(imgDir, ec);
    }
    CoUninitialize();
    std::printf("clipboard_history_test: ALL PASS\n");
    return 0;
}
