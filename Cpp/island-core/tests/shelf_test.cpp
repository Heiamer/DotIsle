// DotIsle OLE drag-and-drop file shelf unit tests (portable C++23)
#include "shelf.h"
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

    fs::remove_all(tmpDir, ec);
    if (g_failures == 0) {
        std::printf("shelf_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "shelf_test: %d FAILURES\n", g_failures);
    return 1;
}
