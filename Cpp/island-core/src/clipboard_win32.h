#pragma once
#include "clipboard.h"
#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace island {

struct CapturedClipboard {
    bool locked = false;      // OpenClipboard failed due to transient contention; caller should retry with backoff.
    bool valid = false;       // True when a supported payload was read.
    ClipboardKind kind = ClipboardKind::text;
    ClipboardPrivacyFlags privacy;
    std::wstring text;
    std::vector<std::wstring> files;
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    uint64_t byteSize = 0;
    uint32_t thumbWidth = 0;
    uint32_t thumbHeight = 0;
    std::shared_ptr<const std::vector<uint8_t>> thumbBgra;
    std::shared_ptr<const std::vector<uint8_t>> dibBytes;
    uint64_t timestampMs = 0;
    std::wstring timeLabel;
};

// Non-blocking Win32 clipboard read. Never sleeps on the calling thread; returns locked=true on contention.
CapturedClipboard captureWin32Clipboard(
    HWND ownerWindow,
    size_t maxTextChars,
    size_t maxFiles,
    size_t maxImageBytes);

// Writes a ClipboardEntry back to the Win32 clipboard. Records the resulting clipboard sequence number
// in outSequence so the WM_CLIPBOARDUPDATE listener can ignore self-writes.
bool writeWin32Clipboard(HWND ownerWindow, const ClipboardEntry& entry, DWORD& outSequence);

// Synthesizes Ctrl+V into the currently focused window (used only when ClipboardAutoPaste is enabled).
void sendClipboardPasteChord();

} // namespace island
