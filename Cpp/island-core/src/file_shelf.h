#pragma once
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

    static ShelfValidationResult validateLocalPath(View rawPath);
    static bool isDangerousExecutableExtension(View path);
    static unsigned clampMaxItems(double raw);

    void load(const Path& directory, unsigned maxItems = kDefaultMaxItems);
    void setMaxItems(unsigned maxItems);

    // Adds a validated local file/directory path. Returns item id or throws wchar_t* error.
    Text addPath(View rawPath);
    unsigned addPaths(const std::vector<Text>& rawPaths);
    bool remove(View id);
    void clear();

    // Checks filesystem existence for every staged item without fabricating missing entries.
    void refreshAvailability();

    // Opens a safe local file with ShellExecuteW (strictly blocks UNC/scripts/executables).
    void openItem(View id);
    // Reveals the item in Windows Explorer (/select).
    void revealItem(View id);

    // Returns existing validated paths suitable for OLE DoDragDrop (single item or all items).
    std::vector<Text> collectDraggablePaths(View id = {}) const;

    // Starts a real Win32 OLE DoDragDrop operation (must be called on STA UI thread with OleInitialize).
    static HRESULT startOleDrag(const std::vector<Text>& paths, DWORD* outEffect = nullptr);

    // Creates a real Win32 OLE IDropTarget that validates dropped CF_HDROP files and notifies drag hover enter/leave.
    static IDropTarget* createDropTarget(std::function<void(std::vector<Text>)> onDrop,
                                         std::function<void(bool)> onDragHover = {},
                                         std::function<void()> onRejectNonFile = {});

    Array listJson() const;
    Object snapshot() const;
    bool presentCard(Activity& card, bool enabled, bool dragHover = false) const;

    const std::vector<ShelfItem>& items() const { return entries; }
    const Text& error() const { return storeError; }

private:
    Path storagePath;
    Text storeError;
    unsigned maxEntries = kDefaultMaxItems;
    std::vector<ShelfItem> entries;

    void persist();
    static int64_t nowEpoch();
};

} // namespace island
