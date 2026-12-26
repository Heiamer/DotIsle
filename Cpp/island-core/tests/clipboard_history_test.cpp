#include "clipboard_history.h"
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
    CoUninitialize();
    std::printf("clipboard_history_test: ALL PASS\n");
    return 0;
}
