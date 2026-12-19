#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::shelf {

enum class TransferMode { Copy, Move };
enum class DropAction { Stage, CopyToFolder, MoveToFolder };

constexpr size_t kDefaultMaxItems = 20;
constexpr size_t kMinMaxItems = 1;
constexpr size_t kMaxMaxItems = 100;

// Mirror standard Win32 DROPEFFECT_* and MK_* values for portable drop-effect resolution.
constexpr uint32_t kDropEffectNone = 0u;
constexpr uint32_t kDropEffectCopy = 1u;
constexpr uint32_t kDropEffectMove = 2u;
constexpr uint32_t kKeyStateShift = 0x0004u;
constexpr uint32_t kKeyStateControl = 0x0008u;

struct ShelfItem {
    std::wstring id;
    std::wstring path;
    std::wstring displayName;
    uint64_t sizeBytes = 0;
    uint32_t fileCount = 1;
    bool isDirectory = false;
    bool missing = false;
    uint64_t iconCacheKey = 0;

    bool operator==(const ShelfItem&) const = default;
};

struct ShelfConfig {
    TransferMode mode = TransferMode::Copy;
    size_t maxItems = kDefaultMaxItems;
    bool persistOnExit = false;

    bool operator==(const ShelfConfig&) const = default;
};

struct TransferStatus {
    bool busy = false;
    std::wstring message;
    std::wstring error;
    size_t completed = 0;
    size_t total = 0;

    bool operator==(const TransferStatus&) const = default;
};

std::wstring modeToString(TransferMode mode);
TransferMode modeFromString(std::wstring_view text, TransferMode fallback = TransferMode::Copy);

std::wstring dropActionToString(DropAction action);
DropAction dropActionFromString(std::wstring_view text, DropAction fallback = DropAction::Stage);

std::wstring normalizePath(std::wstring_view raw);
std::wstring extractDisplayName(std::wstring_view normalizedPath);
std::wstring formatByteSize(uint64_t bytes);
uint64_t computeIconCacheKey(std::wstring_view normalizedPath, bool isDirectory);

// Computes the effective OLE drop effect (Copy vs Move) honoring Ctrl (force Copy)
// and Shift (force Move) modifier overrides against the target's allowed effects.
uint32_t resolveDropEffect(TransferMode mode, uint32_t keyState, uint32_t allowedEffects);

class ShelfStore {
public:
    ShelfStore() = default;

    const std::vector<ShelfItem>& items() const noexcept { return items_; }
    const ShelfConfig& config() const noexcept { return config_; }
    const TransferStatus& status() const noexcept { return status_; }
    uint64_t revision() const noexcept { return revision_; }
    bool empty() const noexcept { return items_.empty(); }
    size_t size() const noexcept { return items_.size(); }

    size_t addPaths(const std::vector<std::wstring>& rawPaths, bool checkFilesystem = true);
    bool removeById(std::wstring_view id);
    bool removeByPath(std::wstring_view rawPath);
    size_t clear();

    void setMode(TransferMode mode);
    void setMaxItems(size_t maxItems);
    void setPersistOnExit(bool persist);
    void setTransferStatus(TransferStatus status);

    // Checks existence of all staged paths on disk and updates each item's `missing` flag.
    // Returns the number of items currently marked missing.
    size_t validateAll();

    // Removes all items currently marked missing. Returns the number of removed items.
    size_t pruneMissing();

    // Validates the requested item (or all items if itemId is empty) and returns existing paths.
    std::vector<std::wstring> validPathsForDrag(std::wstring_view itemId = {});

    // Finds an item by ID (returns nullptr if not found).
    const ShelfItem* findById(std::wstring_view id) const noexcept;

private:
    static std::wstring foldCase(std::wstring_view text);
    void enforceCapacity();
    void populateMetadata(ShelfItem& item, bool checkFilesystem);

    std::vector<ShelfItem> items_;
    ShelfConfig config_{};
    TransferStatus status_{};
    uint64_t nextSeq_ = 1;
    uint64_t revision_ = 0;
};

} // namespace island::shelf
