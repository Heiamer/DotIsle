#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island {

enum class ClipboardKind : uint8_t { text = 0, image = 1, files = 2 };

struct ClipboardEntry {
    std::wstring id;
    ClipboardKind kind = ClipboardKind::text;
    std::wstring preview;
    std::wstring fullText;
    std::vector<std::wstring> files;
    std::wstring sourceApp;
    std::wstring timeLabel;
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    uint32_t thumbnailWidth = 0;
    uint32_t thumbnailHeight = 0;
    std::shared_ptr<const std::vector<uint8_t>> thumbnailBgra;
    std::shared_ptr<const std::vector<uint8_t>> dibBytes;
    uint64_t byteSize = 0;
    uint64_t timestampMs = 0;
    uint64_t fingerprint = 0;
    bool pinned = false;
    bool truncated = false;

    bool isRestorable() const noexcept {
        if (kind == ClipboardKind::text) return !fullText.empty();
        if (kind == ClipboardKind::files) return !files.empty();
        if (kind == ClipboardKind::image) return dibBytes && !dibBytes->empty();
        return false;
    }

    bool operator==(const ClipboardEntry& other) const = default;
};

struct ClipboardPolicy {
    bool enabled = true;
    bool paused = false;
    bool autoPaste = false;
    bool ignoreSensitive = true;
    size_t historyLimit = 30;
    size_t maxPinned = 50;
    size_t maxTextChars = 16384;
    size_t maxFiles = 64;
    size_t maxImageBytes = 4u * 1024u * 1024u;
    std::vector<std::wstring> excludedApps{L"KeePass.exe", L"KeePassXC.exe", L"1Password.exe", L"Bitwarden.exe"};

    static size_t clampHistoryLimit(size_t value) {
        if (value < 10) return 10;
        if (value > 200) return 200;
        return value;
    }
};

struct ClipboardPrivacyFlags {
    bool excludeFromMonitor = false;
    std::optional<bool> canIncludeInHistory;
    std::wstring sourceProcess;
};

// Shared pure helpers used by both core model and renderer/host.
uint64_t clipboardFnv1a64(const uint8_t* data, size_t size);
uint64_t clipboardFingerprintText(std::wstring_view text);
uint64_t clipboardFingerprintFiles(const std::vector<std::wstring>& files);
uint64_t clipboardFingerprintImage(uint32_t width, uint32_t height, const uint8_t* data, size_t size);

std::wstring clipboardNormalizeAppName(std::wstring_view raw);
std::wstring clipboardMakeTextPreview(std::wstring_view text, size_t maxChars = 140);
std::wstring clipboardMakeFilesPreview(const std::vector<std::wstring>& files);
std::wstring clipboardMakeImagePreview(uint32_t width, uint32_t height, uint64_t byteSize);
std::wstring clipboardKindBadge(ClipboardKind kind);
bool clipboardContainsInsensitive(std::wstring_view haystack, std::wstring_view needle);
bool clipboardMatchesQuery(const ClipboardEntry& entry, std::wstring_view query);
bool clipboardLooksSensitive(std::wstring_view text);

class ClipboardHistory {
public:
    void setPolicy(const ClipboardPolicy& next);
    const ClipboardPolicy& policy() const { return policy_; }

    bool shouldIgnore(const ClipboardPrivacyFlags& flags) const;

    // Returns pointer to inserted/updated entry, or nullptr if ignored/empty.
    const ClipboardEntry* recordText(std::wstring_view text, const ClipboardPrivacyFlags& privacy, uint64_t timestampMs,
                                     std::wstring_view timeLabel);

    const ClipboardEntry* recordFiles(const std::vector<std::wstring>& files, const ClipboardPrivacyFlags& privacy,
                                      uint64_t timestampMs, std::wstring_view timeLabel);

    const ClipboardEntry* recordImage(uint32_t width, uint32_t height, uint64_t byteSize, uint32_t thumbW,
                                      uint32_t thumbH, std::shared_ptr<const std::vector<uint8_t>> thumbBgra,
                                      std::shared_ptr<const std::vector<uint8_t>> dibBytes,
                                      const ClipboardPrivacyFlags& privacy, uint64_t timestampMs,
                                      std::wstring_view timeLabel);

    bool setPinned(std::wstring_view id, bool pinned);
    bool togglePin(std::wstring_view id);
    bool remove(std::wstring_view id);
    size_t clearUnpinned();
    void clearAll();

    std::vector<ClipboardEntry> query(std::wstring_view keyword) const;
    std::optional<ClipboardEntry> find(std::wstring_view id) const;

    const std::vector<ClipboardEntry>& entries() const { return entries_; }
    size_t totalCount() const { return entries_.size(); }
    size_t pinnedCount() const;
    size_t unpinnedCount() const { return entries_.size() - pinnedCount(); }

    // Pinned-only UTF-8 JSON persistence (unpinned items stay in memory only).
    std::string serializePinnedJson() const;
    bool loadPinnedJson(std::string_view utf8Json);

    // Bounded sidecar binary persistence for pinned image payloads (dibBytes + thumbnailBgra).
    bool savePinnedImageBlobs(const std::filesystem::path& blobDir) const;
    void loadPinnedImageBlobs(const std::filesystem::path& blobDir);

private:
    ClipboardPolicy policy_;
    std::vector<ClipboardEntry> entries_;
    uint64_t nextSeq_ = 1;

    std::wstring nextId();
    const ClipboardEntry* insertOrBump(ClipboardEntry entry);
    void enforceLimits();
    void sortPinnedFirst();
};

} // namespace island
