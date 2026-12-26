#pragma once
#include "store.h"
#include <vector>

namespace island {

struct ClipboardEntry {
    Text id;
    Text text;
    Text preview;
    Text imagePath;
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

    static unsigned clampMaxItems(double raw);
    static unsigned clampMaxItemBytes(double raw);

    // Returns true if the registered clipboard format name indicates privacy / password manager content.
    static bool isExcludedFormatName(View formatName);

    // Checks the currently opened Win32 clipboard for Windows privacy & password-manager formats.
    static bool isCurrentClipboardSensitive();

    void load(const Path& directory, unsigned maxItems = kDefaultMaxItems, unsigned maxItemBytes = kDefaultMaxItemBytes, bool excludeSensitive = true);
    void configure(unsigned maxItems, unsigned maxItemBytes, bool excludeSensitive);

    // Captures text directly (used by both Win32 clipboard listener and unit tests).
    ClipboardCaptureResult recordText(View rawText, bool sensitiveHint = false);

    // Reads real Win32 clipboard (CF_UNICODETEXT) when WM_CLIPBOARDUPDATE fires.
    ClipboardCaptureResult captureFromSystemClipboard(HWND owner = nullptr);

    // Writes an existing history entry back to the real Win32 clipboard.
    bool copyBackToSystemClipboard(View id, HWND owner = nullptr);

    bool setPinned(View id, bool pinned);
    bool togglePin(View id);
    bool remove(View id);
    void clear(bool includePinned = false);

    Array listJson() const;
    Object snapshot() const;
    bool presentCard(Activity& card, bool enabled) const;

    const std::vector<ClipboardEntry>& items() const { return entries; }
    const Text& error() const { return storeError; }
    unsigned suppressedPrivacyCount() const { return privacySkipped; }

private:
    Path storagePath;
    Text storeError;
    unsigned maxEntries = kDefaultMaxItems;
    unsigned maxBytes = kDefaultMaxItemBytes;
    bool excludeSensitiveFormats = true;
    unsigned privacySkipped = 0;
    Text lastSelfWrittenText;
    ULONGLONG lastSelfWrittenAt = 0;
    std::vector<ClipboardEntry> entries;

    void enforceLimit();
    void persist();
    static Text buildPreview(View text);
    static int64_t nowEpoch();
};

} // namespace island
