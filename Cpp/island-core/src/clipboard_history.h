#pragma once
#include "clipboard_core.h"
#include "store.h"
#include <cstdint>
#include <vector>

namespace island {

struct ClipboardEntry {
    Text id;
    Text kind = L"text"; // "text" | "image" | "files"
    Text text;
    Text preview;
    Text imagePath;
    Text imageHash;
    unsigned imageWidth = 0;
    unsigned imageHeight = 0;
    std::vector<Text> files;
    Text sourceApp;
    bool pinned = false;
    bool truncated = false;
    size_t byteLength = 0;
    int64_t copiedAtEpoch = 0;
};

struct ClipboardCaptureResult {
    bool captured = false;
    bool excludedForPrivacy = false;
    bool duplicate = false;
    Text id;
    Text kind;
    Text reason;
};

class ClipboardHistory {
public:
    static constexpr unsigned kMinItems = 5;
    static constexpr unsigned kMaxItems = 200;
    static constexpr unsigned kDefaultMaxItems = 50;
    static constexpr unsigned kMinItemBytes = 1024;
    static constexpr unsigned kMaxItemBytes = 262144;
    static constexpr unsigned kDefaultMaxItemBytes = 65536;
    static constexpr size_t kCardVisibleEntries = 3;

    static unsigned clampMaxItems(double raw);
    static unsigned clampMaxItemBytes(double raw);

    // Returns true if the registered clipboard format name indicates privacy / password manager content.
    static bool isExcludedFormatName(View formatName);

    // Checks the currently opened Win32 clipboard for Windows privacy & password-manager formats.
    static bool isCurrentClipboardSensitive();

    // Queries the executable name of the current Win32 clipboard owner window (empty if unavailable).
    static Text queryCurrentClipboardOwnerProcess();

    void load(const Path& directory,
              unsigned maxItems = kDefaultMaxItems,
              unsigned maxItemBytes = kDefaultMaxItemBytes,
              bool excludeSensitive = true,
              const std::vector<Text>& ignoredProcesses = {});
    void configure(unsigned maxItems,
                   unsigned maxItemBytes,
                   bool excludeSensitive,
                   const std::vector<Text>& ignoredProcesses = {});

    bool isProcessIgnored(View processNameOrPath) const;

    // Captures text directly (used by both Win32 clipboard listener and unit tests).
    ClipboardCaptureResult recordText(View rawText, bool sensitiveHint = false, View sourceApp = {});

    // Captures a CF_DIB / CF_DIBV5 image buffer into the quota-controlled local cache directory.
    ClipboardCaptureResult recordImage(const uint8_t* dibData, size_t dibSize, View sourceApp = {}, bool sensitiveHint = false);

    // Captures a CF_HDROP file path list.
    ClipboardCaptureResult recordFiles(const std::vector<Text>& rawPaths, View sourceApp = {}, bool sensitiveHint = false);

    // Reads real Win32 clipboard (CF_HDROP / CF_UNICODETEXT / CF_DIBV5 / CF_DIB) when WM_CLIPBOARDUPDATE fires.
    ClipboardCaptureResult captureFromSystemClipboard(HWND owner = nullptr);

    // Writes an existing history entry (text / image / files) back to the real Win32 clipboard.
    bool copyBackToSystemClipboard(View id, HWND owner = nullptr);

    struct AutoPasteResult {
        bool copied = false;
        bool pasted = false;
        Text errorCode;
        Text message;
    };

    // Writes entry back to clipboard, restores focus to targetHwnd, and sends Ctrl+V via SendInput.
    AutoPasteResult restoreFocusAndPaste(View id, HWND targetHwnd, HWND selfHwnd = nullptr);

    // Returns draggable local file paths for image (cached BMP) or files entries.
    std::vector<Text> collectDraggablePaths(View id) const;

    // Searches clipboard entries by keyword, kind ("text"/"image"/"files"/"all"), and pinned flag.
    Object search(View keyword, View kind = {}, bool pinnedOnly = false, unsigned limit = 50, unsigned offset = 0) const;

    bool setPinned(View id, bool pinned);
    bool togglePin(View id);
    bool remove(View id);
    void clear(bool includePinned = false);

    Array listJson() const;
    Object snapshot() const;
    size_t selectedCardIndex() const;
    bool selectCardIndex(size_t index);
    bool selectCardEntry(View id);
    bool presentCard(Activity& card, bool enabled) const;

    const std::vector<ClipboardEntry>& items() const { return entries; }
    const Text& error() const { return storeError; }
    unsigned suppressedPrivacyCount() const { return privacySkipped; }

private:
    Path storagePath;
    Path imageCacheDir;
    Text storeError;
    unsigned maxEntries = kDefaultMaxItems;
    unsigned maxBytes = kDefaultMaxItemBytes;
    size_t maxImageCacheBytes = clipboard_core::kDefaultImageCacheQuotaBytes;
    bool excludeSensitiveFormats = true;
    std::vector<std::string> customIgnoredProcessesUtf8;
    unsigned privacySkipped = 0;
    Text lastSelfWrittenFingerprint;
    ULONGLONG lastSelfWrittenAt = 0;
    Text selectedCardEntryId;
    std::vector<ClipboardEntry> entries;

    void enforceLimit();
    void enforceImageCacheQuota();
    void cleanupOrphanedImageFile(const Text& path) const;
    void persist();
    static Object entryToJson(const ClipboardEntry& item);
    static Text buildPreview(View text);
    static Text buildFilesPreview(const std::vector<Text>& files);
    static int64_t nowEpoch();
};

} // namespace island
