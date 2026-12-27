#pragma once
#include "file_shelf_core.h"
#include "store.h"
#include <ole2.h>
#include <functional>
#include <vector>

namespace island {

struct ShelfItem {
    Text id;
    Text path;
    Text name;
    bool isDirectory = false;
    bool missing = false;
    bool pinned = false;
    uint64_t sizeBytes = 0;
    int64_t addedAtEpoch = 0;
};

struct ShelfValidationResult {
    bool ok = false;
    Text normalizedPath;
    Text reason;
};

class FileShelf {
public:
    static constexpr unsigned kMinItems = 5;
    static constexpr unsigned kMaxItems = 100;
    static constexpr unsigned kDefaultMaxItems = 24;
    static constexpr unsigned kMinTtlHours = file_shelf_core::kMinTtlHours;
    static constexpr unsigned kMaxTtlHours = file_shelf_core::kMaxTtlHours;
    static constexpr unsigned kDefaultTtlHours = file_shelf_core::kDefaultTtlHours;

    static ShelfValidationResult validateLocalPath(View rawPath);
    static bool isDangerousExecutableExtension(View path);
    static unsigned clampMaxItems(double raw);
    static unsigned clampTtlHours(double raw);

    void load(const Path& directory,
              unsigned maxItems = kDefaultMaxItems,
              unsigned ttlHoursVal = kDefaultTtlHours,
              bool autoClearDrag = false);
    void setMaxItems(unsigned maxItems);
    void configure(unsigned maxItems, unsigned ttlHoursVal = kDefaultTtlHours, bool autoClearDrag = false);

    // Adds a validated local file/directory path. Returns item id or throws wchar_t* error.
    Text addPath(View rawPath);
    unsigned addPaths(const std::vector<Text>& rawPaths);
    bool setPinned(View id, bool pinned);
    bool togglePin(View id);
    bool remove(View id);
    void clear(bool includePinned = false);

    // Checks filesystem existence for every staged item without fabricating missing entries.
    // Returns true if any item's missing/isDirectory/sizeBytes state changed.
    bool refreshAvailability();

    // Removes unpinned items whose real addedAtEpoch has exceeded ttlHours. Uses real system clock when nowSec <= 0.
    unsigned pruneExpired(int64_t nowSec = 0);

    // Refreshes filesystem existence and removes all missing items. Returns count removed.
    unsigned pruneMissing();

    // Copies one staged item (or all existing items when id is empty) to Win32 clipboard as CF_HDROP.
    unsigned copyToClipboard(View id = {}, HWND owner = nullptr) const;

    // Removes non-pinned dragged items when autoClearAfterDrag is enabled and dragResult == DRAGDROP_S_DROP with valid effect,
    // and refreshes availability on DROPEFFECT_MOVE (including Explorer optimized move via CFSTR_PERFORMEDDROPEFFECT).
    // Reports both removedCount and availabilityChanged.
    file_shelf_core::DragCompletionSummary onDragCompleted(
        const std::vector<Text>& draggedPaths,
        DWORD dropEffect,
        HRESULT dragResult = DRAGDROP_S_DROP,
        DWORD performedDropEffect = DROPEFFECT_NONE);

    // Opens a safe local file with ShellExecuteW (strictly blocks UNC/scripts/executables).
    void openItem(View id);
    // Reveals the item in Windows Explorer (/select).
    void revealItem(View id);

    // Returns existing validated paths suitable for OLE DoDragDrop (single item or all items).
    std::vector<Text> collectDraggablePaths(View id = {}) const;

    // Starts a real Win32 OLE DoDragDrop operation (must be called on STA UI thread with OleInitialize).
    static HRESULT startOleDrag(const std::vector<Text>& paths,
                                DWORD* outEffect = nullptr,
                                DWORD allowedEffects = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK);

    // Creates a real Win32 OLE IDropTarget that validates dropped CF_HDROP files and notifies drag hover enter/leave.
    static IDropTarget* createDropTarget(std::function<void(std::vector<Text>)> onDrop,
                                         std::function<void(bool)> onDragHover = {},
                                         std::function<void()> onRejectNonFile = {});

    Array listJson() const;
    Object snapshot() const;
    bool presentCard(Activity& card, bool enabled, bool dragHover = false) const;

    const std::vector<ShelfItem>& items() const { return entries; }
    const Text& error() const { return storeError; }
    unsigned ttlHours() const { return ttlHoursValue; }
    bool autoClearAfterDrag() const { return autoClearDragEnabled; }

private:
    Path storagePath;
    Text storeError;
    unsigned maxEntries = kDefaultMaxItems;
    unsigned ttlHoursValue = kDefaultTtlHours;
    bool autoClearDragEnabled = false;
    std::vector<ShelfItem> entries;

    void enforceLimit();
    void persist();
    static int64_t nowEpoch();
};

} // namespace island
