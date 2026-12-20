#include "clipboard.h"
#include "i18n.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace island;

static int g_failures = 0;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

int main() {
    // 1. Record text, image metadata/thumbnail, and files + consecutive deduplication
    {
        ClipboardHistory h;
        ClipboardPrivacyFlags pub{};
        pub.sourceProcess = L"Code.exe";

        auto* e1 = h.recordText(L"Hello\n  World", pub, 1000, L"10:01");
        CHECK(e1 != nullptr, "1. record text succeeds");
        CHECK(e1->preview == L"Hello World", "1. preview normalizes whitespace");
        CHECK(h.totalCount() == 1, "1. count is 1");

        // Consecutive identical text is deduplicated and updates timestamp
        auto* e1dup = h.recordText(L"Hello\n  World", pub, 2000, L"10:02");
        CHECK(e1dup != nullptr, "1. dedup returns existing entry");
        CHECK(h.totalCount() == 1, "1. consecutive duplicate does not grow history");
        CHECK(h.entries().front().timestampMs == 2000 && h.entries().front().timeLabel == L"10:02",
              "1. dedup refreshes timestamp");

        // Record files
        auto* ef = h.recordFiles({L"C:\\Users\\alice\\report.pdf", L"C:\\Users\\alice\\notes.md"}, pub, 3000, L"10:03");
        CHECK(ef != nullptr && ef->kind == ClipboardKind::files, "1. record files succeeds");
        CHECK(ef->preview == L"report.pdf 等 2 个文件", "1. multi-file preview");
        CHECK(h.totalCount() == 2, "1. count is 2");

        // Record image with thumbnail and bounded DIB
        auto thumb = std::make_shared<std::vector<uint8_t>>(size_t{4 * 4 * 4}, uint8_t{0xAB});
        auto dib = std::make_shared<std::vector<uint8_t>>(size_t{1024}, uint8_t{0x11});
        auto* ei = h.recordImage(1920, 1080, 204800, 4, 4, thumb, dib, pub, 4000, L"10:04");
        CHECK(ei != nullptr && ei->kind == ClipboardKind::image, "1. record image succeeds");
        CHECK(ei->imageWidth == 1920 && ei->imageHeight == 1080, "1. image dimensions");
        CHECK(ei->thumbnailBgra != nullptr && ei->dibBytes != nullptr, "1. image thumbnail and dib preserved");
        CHECK(h.totalCount() == 3, "1. count is 3");
        CHECK(h.entries().front().kind == ClipboardKind::image, "1. newest item at front");
    }

    // 2. Privacy filtering: ExcludeClipboardContentFromMonitorProcessing, CanIncludeInClipboardHistory, excluded apps, paused
    {
        ClipboardHistory h;
        ClipboardPrivacyFlags excludedFmt{};
        excludedFmt.excludeFromMonitor = true;
        excludedFmt.sourceProcess = L"notepad.exe";
        CHECK(h.recordText(L"super-secret-1", excludedFmt, 1000, L"10:00") == nullptr,
              "2. ExcludeClipboardContentFromMonitorProcessing skips recording");

        ClipboardPrivacyFlags noHistory{};
        noHistory.canIncludeInHistory = false;
        noHistory.sourceProcess = L"notepad.exe";
        CHECK(h.recordText(L"super-secret-2", noHistory, 1001, L"10:00") == nullptr,
              "2. CanIncludeInClipboardHistory=0 skips recording");

        ClipboardPrivacyFlags keepass{};
        keepass.sourceProcess = L"C:\\Program Files\\KeePass\\KEEPASS.EXE";
        CHECK(h.recordText(L"super-secret-3", keepass, 1002, L"10:00") == nullptr,
              "2. excluded app path matches case-insensitively");

        ClipboardPrivacyFlags bitwarden{};
        bitwarden.sourceProcess = L"bitwarden";
        CHECK(h.recordText(L"super-secret-4", bitwarden, 1003, L"10:00") == nullptr,
              "2. excluded app without .exe matches");

        auto policy = h.policy();
        policy.paused = true;
        h.setPolicy(policy);
        ClipboardPrivacyFlags normal{};
        normal.sourceProcess = L"notepad.exe";
        CHECK(h.recordText(L"paused-text", normal, 1004, L"10:00") == nullptr, "2. paused capture skips recording");
        CHECK(h.totalCount() == 0, "2. zero sensitive items recorded");
    }

    // 3. Pinning, bounded eviction, single delete, clear-unpinned, and pinned-only persistence
    {
        ClipboardHistory h;
        ClipboardPolicy policy = h.policy();
        policy.historyLimit = 10;
        h.setPolicy(policy);

        ClipboardPrivacyFlags pub{};
        pub.sourceProcess = L"Terminal.exe";
        auto* first = h.recordText(L"pinned-snippet-alpha", pub, 100, L"09:00");
        CHECK(first != nullptr, "3. insert first");
        std::wstring pinnedId = first->id;
        CHECK(h.togglePin(pinnedId), "3. pin first item");

        for (int i = 0; i < 15; ++i) {
            h.recordText(L"transient-" + std::to_wstring(i), pub, 200 + static_cast<uint64_t>(i), L"09:01");
        }
        CHECK(h.pinnedCount() == 1, "3. pinned item survives bounded eviction");
        CHECK(h.unpinnedCount() == 10, "3. unpinned items capped at historyLimit=10");
        CHECK(h.entries().front().id == pinnedId && h.entries().front().pinned, "3. pinned item stays at top of list");

        // Persist pinned items only
        std::string json = h.serializePinnedJson();
        CHECK(json.find("pinned-snippet-alpha") != std::string::npos, "3. pinned item serialized");
        CHECK(json.find("transient-") == std::string::npos, "3. unpinned items never persisted");

        // Reload into a fresh instance (simulating app restart)
        ClipboardHistory restored;
        CHECK(restored.loadPinnedJson(json), "3. loadPinnedJson succeeds");
        CHECK(restored.totalCount() == 1 && restored.pinnedCount() == 1, "3. only pinned restored");
        CHECK(restored.entries().front().fullText == L"pinned-snippet-alpha", "3. pinned text restored");

        // Single delete & clear unpinned
        std::wstring removeId = h.entries()[1].id;
        CHECK(h.remove(removeId), "3. remove single unpinned item");
        CHECK(h.unpinnedCount() == 9, "3. unpinned count decremented");
        size_t cleared = h.clearUnpinned();
        CHECK(cleared == 9, "3. clearUnpinned returns removed count");
        CHECK(h.totalCount() == 1 && h.entries().front().id == pinnedId, "3. clearUnpinned preserves pinned");
    }

    // 4. Incremental keyword search
    {
        ClipboardHistory h;
        ClipboardPrivacyFlags pub{};
        pub.sourceProcess = L"Edge.exe";
        h.recordText(L"https://github.com/Heiamer/DotIsle", pub, 100, L"11:00");
        h.recordText(L"Quarterly budget summary", pub, 200, L"11:01");
        h.recordFiles({L"D:\\Docs\\Invoice_2026.pdf"}, pub, 300, L"11:02");

        auto q1 = h.query(L"dotisle");
        CHECK(q1.size() == 1 && q1[0].fullText.find(L"DotIsle") != std::wstring::npos,
              "4. case-insensitive text search");
        auto q2 = h.query(L"invoice");
        CHECK(q2.size() == 1 && q2[0].kind == ClipboardKind::files, "4. search matches filename");
        auto q3 = h.query(L"文件");
        CHECK(q3.size() == 1 && q3[0].kind == ClipboardKind::files, "4. search matches kind badge");
        auto q4 = h.query(L"edge");
        CHECK(q4.size() == 3, "4. search matches source app");
        auto q5 = h.query(L"nonexistent-xyz");
        CHECK(q5.empty(), "4. non-matching query returns empty");
    }

    // 5. Oversized payload capping / truncation
    {
        ClipboardHistory h;
        ClipboardPolicy policy = h.policy();
        policy.maxTextChars = 512;
        policy.maxImageBytes = 1024;
        h.setPolicy(policy);

        ClipboardPrivacyFlags pub{};
        std::wstring huge(2000, L'A');
        auto* t = h.recordText(huge, pub, 100, L"12:00");
        CHECK(t != nullptr && t->truncated && t->fullText.size() == 512,
              "5. oversized text is truncated to maxTextChars");

        auto hugeDib = std::make_shared<std::vector<uint8_t>>(size_t{4096}, uint8_t{0x55});
        auto* img = h.recordImage(4000, 3000, 4096, 0, 0, nullptr, hugeDib, pub, 200, L"12:01");
        CHECK(img != nullptr && img->truncated && img->dibBytes == nullptr,
              "5. oversized DIB payload is dropped while metadata stays");
    }

    // 6. Sensitive content heuristic toggle and explicit setPinned(id, bool)
    {
        ClipboardHistory h;
        ClipboardPrivacyFlags pub{};
        pub.sourceProcess = L"Code.exe";

        CHECK(clipboardLooksSensitive(L"ghp_1234567890abcdefghijklmnop"), "6. detects GitHub PAT");
        CHECK(clipboardLooksSensitive(L"-----BEGIN RSA PRIVATE KEY-----\nabc\n-----END RSA PRIVATE KEY-----"),
              "6. detects PEM private key");
        CHECK(!clipboardLooksSensitive(L"Regular clipboard sentence"), "6. normal text not flagged sensitive");

        CHECK(h.recordText(L"ghp_1234567890abcdefghijklmnop", pub, 100, L"13:00") == nullptr,
              "6. ignoreSensitive=true blocks secret token");

        auto policy = h.policy();
        policy.ignoreSensitive = false;
        h.setPolicy(policy);
        auto* allowed = h.recordText(L"ghp_1234567890abcdefghijklmnop", pub, 101, L"13:01");
        CHECK(allowed != nullptr, "6. ignoreSensitive=false allows token capture");

        std::wstring id = allowed->id;
        CHECK(h.setPinned(id, true), "6. explicit setPinned(true)");
        CHECK(h.pinnedCount() == 1, "6. pinned count is 1");
        CHECK(h.setPinned(id, true), "6. idempotent setPinned(true)");
        CHECK(h.setPinned(id, false), "6. explicit setPinned(false)");
        CHECK(h.pinnedCount() == 0, "6. unpinned count back to 0");
    }

    // 9. isRestorable, oversized (>4 MiB) image truncation, and pinned image sidecar persistence
    {
        ClipboardHistory h;
        ClipboardPrivacyFlags priv;
        priv.sourceProcess = L"snippingtool.exe";

        const auto* txt = h.recordText(L"restorable text", priv, 1000, L"10:00");
        CHECK(txt != nullptr && txt->isRestorable(), "text entry is restorable");

        const auto* fls = h.recordFiles({L"C:\\Users\\Alice\\doc.pdf"}, priv, 1001, L"10:01");
        CHECK(fls != nullptr && fls->isRestorable(), "files entry is restorable");

        ClipboardEntry emptyText;
        emptyText.kind = ClipboardKind::text;
        CHECK(!emptyText.isRestorable(), "empty text entry is not restorable");

        ClipboardEntry emptyFiles;
        emptyFiles.kind = ClipboardKind::files;
        CHECK(!emptyFiles.isRestorable(), "empty files entry is not restorable");

        auto dib = std::make_shared<std::vector<uint8_t>>(std::vector<uint8_t>{0x28, 0x00, 0x00, 0x00, 1, 2, 3, 4});
        auto thumb = std::make_shared<std::vector<uint8_t>>(size_t{16}, uint8_t{0xAA}); // 2x2 BGRA
        const auto* imgOk = h.recordImage(100, 80, dib->size(), 2, 2, thumb, dib, priv, 1002, L"10:02");
        CHECK(imgOk != nullptr && imgOk->isRestorable() && !imgOk->truncated,
              "valid image under maxImageBytes is restorable and not truncated");
        const std::wstring pinnedImgId = imgOk->id;

        // Oversized image (>4 MiB) captured without dibBytes must be marked truncated & non-restorable
        const uint64_t oversizedBytes = 5ull * 1024ull * 1024ull;
        const auto* imgBig = h.recordImage(3840, 2160, oversizedBytes, 2, 2, thumb, nullptr, priv, 1003, L"10:03");
        CHECK(imgBig != nullptr, "oversized image metadata recorded");
        CHECK(imgBig->truncated, "oversized image without dibBytes is marked truncated");
        CHECK(!imgBig->isRestorable(), "oversized image without dibBytes is not restorable");

        // Pin the valid image, persist JSON + sidecar blobs, reload into fresh ClipboardHistory
        CHECK(h.setPinned(pinnedImgId, true), "pin valid image");
        const std::filesystem::path blobDir = std::filesystem::temp_directory_path() / L"dotisle_clip_blobs_test";
        std::error_code ec;
        std::filesystem::remove_all(blobDir, ec);

        const std::string json = h.serializePinnedJson();
        CHECK(h.savePinnedImageBlobs(blobDir), "savePinnedImageBlobs succeeds");

        ClipboardHistory reloaded;
        CHECK(reloaded.loadPinnedJson(json), "loadPinnedJson succeeds");
        auto beforeBlob = reloaded.find(pinnedImgId);
        CHECK(beforeBlob.has_value() && !beforeBlob->isRestorable(),
              "metadata-only pinned image before blob load is not restorable");

        reloaded.loadPinnedImageBlobs(blobDir);
        auto afterBlob = reloaded.find(pinnedImgId);
        CHECK(afterBlob.has_value() && afterBlob->isRestorable(), "pinned image becomes restorable after blob load");
        CHECK(afterBlob->dibBytes && *afterBlob->dibBytes == *dib, "reloaded dibBytes match original");
        CHECK(afterBlob->thumbnailBgra && *afterBlob->thumbnailBgra == *thumb && afterBlob->thumbnailWidth == 2 &&
                  afterBlob->thumbnailHeight == 2,
              "reloaded thumbnailBgra and dimensions match original");

        // Corrupt sidecar file degrades gracefully to restorable = false without failing loadPinnedJson
        {
            const std::filesystem::path corruptFile = blobDir / (pinnedImgId + L".bin");
            std::ofstream ofs(corruptFile, std::ios::binary | std::ios::trunc);
            ofs << "CORRUPT_HEADER";
        }
        ClipboardHistory corruptReload;
        CHECK(corruptReload.loadPinnedJson(json), "loadPinnedJson still succeeds with corrupt sidecar");
        corruptReload.loadPinnedImageBlobs(blobDir);
        auto corruptEntry = corruptReload.find(pinnedImgId);
        CHECK(corruptEntry.has_value() && !corruptEntry->isRestorable(),
              "corrupt sidecar gracefully degrades to restorable = false");

        // Unpinning and saving cleans up orphaned sidecar blob files
        CHECK(h.setPinned(pinnedImgId, false), "unpin image");
        CHECK(h.savePinnedImageBlobs(blobDir), "savePinnedImageBlobs cleans orphans");
        CHECK(!std::filesystem::exists(blobDir / (pinnedImgId + L".bin"), ec),
              "orphaned sidecar blob file deleted after unpin");

        std::filesystem::remove_all(blobDir, ec);
    }

    // 7. Live localization for clipboard previews and badges (en-US zero-CJK & zh-CN switch)
    {
        auto findRepoRoot = []() -> std::filesystem::path {
#ifdef DOTISLE_REPO_ROOT
            {
                std::filesystem::path configured(DOTISLE_REPO_ROOT);
                if (std::filesystem::is_regular_file(configured / "Assets" / "Locales" / "zh-CN.json")) {
                    return configured;
                }
            }
#endif
            auto cur = std::filesystem::current_path();
            for (int i = 0; i < 6; ++i) {
                if (std::filesystem::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) {
                    return cur;
                }
                if (!cur.has_parent_path() || cur == cur.parent_path()) break;
                cur = cur.parent_path();
            }
            return {};
        };
        const auto root = findRepoRoot();
        CHECK(!root.empty(), "7. repo root found for locale catalog");
        if (!root.empty()) {
            island::i18n::setSystemLocaleOverrideForTest("en-US");
            island::i18n::init(root, "en-US");
            CHECK(clipboardMakeFilesPreview({}) == L"Empty file list", "7. en-US empty files preview");
            CHECK(clipboardMakeFilesPreview({L"C:\\a\\report.pdf", L"C:\\a\\notes.md"}) == L"report.pdf and 2 files",
                  "7. en-US multi-file preview");
            CHECK(clipboardMakeImagePreview(1920, 1080, 204800).starts_with(L"Image 1920"), "7. en-US image preview");
            CHECK(clipboardKindBadge(ClipboardKind::text) == L"Text", "7. en-US text badge");
            CHECK(clipboardKindBadge(ClipboardKind::image) == L"Image", "7. en-US image badge");
            CHECK(clipboardKindBadge(ClipboardKind::files) == L"File", "7. en-US files badge");

            island::i18n::setSystemLocaleOverrideForTest("zh-CN");
            island::i18n::setLanguage("zh-CN");
            CHECK(clipboardMakeFilesPreview({L"C:\\a\\report.pdf", L"C:\\a\\notes.md"}) ==
                      L"report.pdf \u7b49 2 \u4e2a\u6587\u4ef6",
                  "7. zh-CN multi-file preview");
            CHECK(clipboardKindBadge(ClipboardKind::files) == L"\u6587\u4ef6", "7. zh-CN files badge");
            island::i18n::setSystemLocaleOverrideForTest("");
        }
    }

    if (g_failures == 0) {
        std::printf("ALL_CLIPBOARD_TESTS_PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "CLIPBOARD_TESTS_FAILED: %d\n", g_failures);
    return 1;
}
