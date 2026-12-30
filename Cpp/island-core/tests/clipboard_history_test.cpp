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

    // 6. 脏 JSON 超大浮点数防 UB 与跨边界 Emoji 代理对安全截断回环
    Path edgeDir = makeTempDir(L"edge_surrogate_float");
    {
        std::ofstream(edgeDir / L"clipboard_history.json", std::ios::binary) << R"([
            {"id":"cb-huge-img","kind":"image","imageHash":"deadbeef","imagePath":"clipboard_images/x.png","copiedAt":1e30,"imageWidth":1e20,"imageHeight":1e20,"byteLength":1e30},
            {"id":"cb-huge-txt","kind":"text","text":"safe-after-huge-ts","copiedAt":1e30}
        ])";
    }
    ClipboardHistory edgeHist;
    edgeHist.load(edgeDir, 20, 1024, true);
    expect(edgeHist.error().empty(), "dirty huge float JSON loads safely without UB");
    expect(edgeHist.items().size() == 2, "both entries loaded from huge float JSON");
    expect(edgeHist.items()[0].copiedAtEpoch > 0, "huge copiedAt clamped to positive int64 max");
    expect(edgeHist.items()[1].copiedAtEpoch > 0, "huge text copiedAt clamped safely");

    // 构造跨 512 码元边界的 Emoji (U+1F600 = D83D DE00): 511 个 'A' + 1 个 Emoji (2 码元)
    Text emojiBoundary(511, L'A');
    emojiBoundary.push_back(static_cast<wchar_t>(0xD83D));
    emojiBoundary.push_back(static_cast<wchar_t>(0xDE00));
    auto recEmoji = edgeHist.recordText(emojiBoundary);
    expect(recEmoji.captured, "emoji boundary text captured");
    expect(!edgeHist.items().empty(), "edgeHist has captured emoji boundary item");
    const Text& savedEmoji = edgeHist.items()[0].text;
    expect(savedEmoji.size() == 511, "UTF-16 safe truncation backs off trailing high surrogate");
    expect(!savedEmoji.empty() && (static_cast<uint32_t>(savedEmoji.back()) < 0xD800u ||
                                   static_cast<uint32_t>(savedEmoji.back()) > 0xDBFFu),
           "truncated text must never end with a lone high surrogate");

    // 7. 灵动岛剪贴板扩展卡片多条历史独立选中回写 / 置顶 / 删除与越界回退
    Path cardDir = makeTempDir(L"card_select");
    ClipboardHistory cardHist;
    cardHist.load(cardDir, 20, 4096, true);
    cardHist.recordText(L"entry-oldest-3");
    cardHist.recordText(L"entry-middle-2");
    cardHist.recordText(L"entry-newest-1");
    expect(cardHist.items().size() == 3, "cardHist has 3 entries");
    const Text id0 = cardHist.items()[0].id;
    const Text id1 = cardHist.items()[1].id;
    const Text id2 = cardHist.items()[2].id;

    Activity card{};
    expect(cardHist.presentCard(card, true), "presentCard returns true with 3 entries");
    expect(card.blocks.size() == 3, "presentCard shows 3 blocks");
    expect(card.buttons.size() == 6, "presentCard includes paste/copy/pin/remove/select/clear when >1 entry");
    expect(card.buttons[0].id == L"paste:" + id0, "default paste button targets #1");
    expect(card.buttons[1].id == L"copy:" + id0, "default selected entry is #1");
    expect(card.buttons[4].id == L"select:1", "switch button advances from #1 to #2");

    // 切换选中第 2 条历史记录
    expect(cardHist.selectCardIndex(1), "selectCardIndex(1) succeeds");
    expect(cardHist.presentCard(card, true), "presentCard after select 1");
    expect(card.detail == L"entry-middle-2", "detail matches 2nd entry");
    expect(card.blocks[1].label.starts_with(L"▶ "), "2nd block carries active marker");
    expect(card.buttons[0].id == L"paste:" + id1, "paste button targets 2nd entry");
    expect(card.buttons[1].id == L"copy:" + id1, "copy button targets 2nd entry");
    expect(card.buttons[2].id == L"pin:" + id1, "pin button targets 2nd entry");
    expect(card.buttons[3].id == L"remove:" + id1, "remove button targets 2nd entry");
    expect(card.buttons[4].id == L"select:2", "switch button advances from #2 to #3");

    // 切换选中第 3 条历史记录并执行置顶与删除
    expect(cardHist.selectCardIndex(2), "selectCardIndex(2) succeeds");
    expect(cardHist.presentCard(card, true), "presentCard after select 2");
    expect(card.detail == L"entry-oldest-3", "detail matches 3rd entry");
    expect(card.buttons[0].id == L"paste:" + id2, "paste button targets 3rd entry");
    expect(card.buttons[1].id == L"copy:" + id2, "copy button targets 3rd entry");
    expect(card.buttons[4].id == L"select:0", "switch button wraps from #3 to #1");
    expect(cardHist.togglePin(id2), "pinning 3rd entry succeeds");
    expect(cardHist.remove(id2), "removing 3rd entry succeeds");
    expect(cardHist.selectedCardIndex() == 0, "removed selected entry falls back cleanly to index 0");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(corruptDir, ec);
    std::filesystem::remove_all(imgDir, ec);
    std::filesystem::remove_all(edgeDir, ec);
    std::filesystem::remove_all(cardDir, ec);
    }
    CoUninitialize();
    std::printf("clipboard_history_test: ALL PASS\n");
    return 0;
}
