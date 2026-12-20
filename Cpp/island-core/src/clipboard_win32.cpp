#include "clipboard_win32.h"
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace island {
namespace {

struct ClipboardGuard {
    bool open = false;
    explicit ClipboardGuard(HWND owner) : open(OpenClipboard(owner) != FALSE) {}
    ~ClipboardGuard() {
        if (open) CloseClipboard();
    }
    ClipboardGuard(const ClipboardGuard&) = delete;
    ClipboardGuard& operator=(const ClipboardGuard&) = delete;
};

UINT excludeMonitorFormat() {
    static const UINT fmt = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    return fmt;
}

UINT canIncludeHistoryFormat() {
    static const UINT fmt = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    return fmt;
}

std::wstring resolveSourceProcessName() {
    HWND owner = GetClipboardOwner();
    if (!owner) owner = GetForegroundWindow();
    if (!owner) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(owner, &pid);
    if (!pid) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t buf[1024]{};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring result;
    if (QueryFullProcessImageNameW(proc, 0, buf, &len) != FALSE && len > 0) {
        std::wstring_view full(buf, len);
        auto sep = full.find_last_of(L"\\/");
        result.assign(sep == std::wstring_view::npos ? full : full.substr(sep + 1));
    }
    CloseHandle(proc);
    return result;
}

std::wstring currentTimeLabel() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
}

uint64_t currentEpochMs() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    // Convert 100ns ticks since 1601-01-01 to ms since 1970-01-01.
    constexpr uint64_t kEpochDiff = 116444736000000000ull;
    return uli.QuadPart > kEpochDiff ? (uli.QuadPart - kEpochDiff) / 10000ull : 0ull;
}

void buildDibThumbnail(const uint8_t* dib, size_t dibSize, uint32_t& outW, uint32_t& outH, uint32_t& outThumbW,
                       uint32_t& outThumbH, std::shared_ptr<const std::vector<uint8_t>>& outThumbBgra) {
    if (!dib || dibSize < sizeof(BITMAPINFOHEADER)) return;
    BITMAPINFOHEADER bih{};
    std::memcpy(&bih, dib, sizeof(bih));
    if (bih.biSize < sizeof(BITMAPINFOHEADER) || bih.biSize > dibSize) return;
    if (bih.biWidth <= 0 || bih.biHeight == 0) return;

    const uint32_t srcW = static_cast<uint32_t>(bih.biWidth);
    const bool topDown = bih.biHeight < 0;
    const uint32_t srcH = static_cast<uint32_t>(topDown ? -bih.biHeight : bih.biHeight);
    outW = srcW;
    outH = srcH;

    if ((bih.biCompression != BI_RGB && bih.biCompression != BI_BITFIELDS) ||
        (bih.biBitCount != 24 && bih.biBitCount != 32)) {
        return;
    }

    size_t colorTableBytes = 0;
    if (bih.biCompression == BI_BITFIELDS && bih.biSize == sizeof(BITMAPINFOHEADER)) {
        colorTableBytes = 12;
    } else if (bih.biClrUsed > 0 && bih.biBitCount <= 8) {
        colorTableBytes = static_cast<size_t>(bih.biClrUsed) * 4;
    }
    const size_t pixelOffset = static_cast<size_t>(bih.biSize) + colorTableBytes;
    const size_t bytesPerPixel = static_cast<size_t>(bih.biBitCount) / 8;
    const size_t srcStride = ((static_cast<size_t>(srcW) * bytesPerPixel) + 3u) & ~size_t(3u);
    if (pixelOffset >= dibSize) return;
    if (srcH > (dibSize - pixelOffset) / std::max<size_t>(1, srcStride)) return;

    constexpr uint32_t kMaxThumb = 48;
    uint32_t tw = srcW;
    uint32_t th = srcH;
    if (tw > kMaxThumb || th > kMaxThumb) {
        if (tw >= th) {
            th = std::max<uint32_t>(1, static_cast<uint32_t>((static_cast<uint64_t>(th) * kMaxThumb) / tw));
            tw = kMaxThumb;
        } else {
            tw = std::max<uint32_t>(1, static_cast<uint32_t>((static_cast<uint64_t>(tw) * kMaxThumb) / th));
            th = kMaxThumb;
        }
    }

    auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(tw) * th * 4, uint8_t{255});
    const uint8_t* srcPixels = dib + pixelOffset;
    for (uint32_t y = 0; y < th; ++y) {
        uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / th);
        uint32_t dibRow = topDown ? sy : (srcH - 1u - sy);
        const uint8_t* rowPtr = srcPixels + static_cast<size_t>(dibRow) * srcStride;
        uint8_t* dstRow = pixels->data() + static_cast<size_t>(y) * tw * 4;
        for (uint32_t x = 0; x < tw; ++x) {
            uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(x) * srcW) / tw);
            const uint8_t* sp = rowPtr + static_cast<size_t>(sx) * bytesPerPixel;
            uint8_t* dp = dstRow + static_cast<size_t>(x) * 4;
            dp[0] = sp[0]; // B
            dp[1] = sp[1]; // G
            dp[2] = sp[2]; // R
            dp[3] = 255;   // opaque premultiplied BGRA
        }
    }
    outThumbW = tw;
    outThumbH = th;
    outThumbBgra = std::move(pixels);
}

} // namespace

CapturedClipboard captureWin32Clipboard(HWND ownerWindow, size_t maxTextChars, size_t maxFiles, size_t maxImageBytes) {
    CapturedClipboard out;
    ClipboardGuard guard(ownerWindow);
    if (!guard.open) {
        out.locked = true;
        return out;
    }

    out.timestampMs = currentEpochMs();
    out.timeLabel = currentTimeLabel();
    out.privacy.sourceProcess = resolveSourceProcessName();

    const UINT cfExclude = excludeMonitorFormat();
    if (cfExclude && IsClipboardFormatAvailable(cfExclude)) {
        out.privacy.excludeFromMonitor = true;
        return out;
    }

    const UINT cfCanHistory = canIncludeHistoryFormat();
    if (cfCanHistory && IsClipboardFormatAvailable(cfCanHistory)) {
        if (HANDLE h = GetClipboardData(cfCanHistory)) {
            if (GlobalSize(h) >= sizeof(DWORD)) {
                if (const auto* ptr = static_cast<const DWORD*>(GlobalLock(h))) {
                    out.privacy.canIncludeInHistory = (*ptr != 0);
                    GlobalUnlock(h);
                }
            }
        }
        if (out.privacy.canIncludeInHistory.has_value() && !(*out.privacy.canIncludeInHistory)) {
            return out;
        }
    }

    if (IsClipboardFormatAvailable(CF_HDROP)) {
        if (HANDLE h = GetClipboardData(CF_HDROP)) {
            auto hDrop = static_cast<HDROP>(GlobalLock(h));
            if (hDrop) {
                const UINT total = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
                const UINT count = std::min<UINT>(total, static_cast<UINT>(std::max<size_t>(1, maxFiles)));
                out.files.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    if (len > 0 && len < 32768) {
                        std::wstring path(len, L'\0');
                        if (DragQueryFileW(hDrop, i, path.data(), len + 1) > 0) {
                            out.files.push_back(std::move(path));
                        }
                    }
                }
                GlobalUnlock(h);
            }
        }
        if (!out.files.empty()) {
            out.kind = ClipboardKind::files;
            out.valid = true;
            return out;
        }
    }

    if (IsClipboardFormatAvailable(CF_DIB)) {
        if (HANDLE h = GetClipboardData(CF_DIB)) {
            const SIZE_T sz = GlobalSize(h);
            if (const auto* ptr = static_cast<const uint8_t*>(GlobalLock(h))) {
                out.byteSize = static_cast<uint64_t>(sz);
                buildDibThumbnail(ptr, static_cast<size_t>(sz), out.imageWidth, out.imageHeight, out.thumbWidth,
                                  out.thumbHeight, out.thumbBgra);
                if (sz > 0 && sz <= maxImageBytes) {
                    auto copy = std::make_shared<std::vector<uint8_t>>(ptr, ptr + sz);
                    out.dibBytes = std::move(copy);
                }
                GlobalUnlock(h);
            }
        }
        if (out.imageWidth > 0 || out.imageHeight > 0 || out.dibBytes) {
            out.kind = ClipboardKind::image;
            out.valid = true;
            return out;
        }
    }

    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            const SIZE_T bytes = GlobalSize(h);
            if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h))) {
                const size_t maxWchars = bytes / sizeof(wchar_t);
                const size_t scanLimit = std::min(maxWchars, maxTextChars + 1);
                size_t len = 0;
                while (len < scanLimit && ptr[len] != L'\0')
                    ++len;
                out.text.assign(ptr, len);
                out.byteSize = static_cast<uint64_t>(len * sizeof(wchar_t));
                GlobalUnlock(h);
            }
        }
        if (!out.text.empty()) {
            out.kind = ClipboardKind::text;
            out.valid = true;
            return out;
        }
    }

    return out;
}

bool writeWin32Clipboard(HWND ownerWindow, const ClipboardEntry& entry, DWORD& outSequence) {
    if (!entry.isRestorable()) return false;

    // Pre-allocate and populate the clipboard payload before opening or clearing the OS clipboard
    // so allocation/validation failures can never wipe the user's active clipboard.
    UINT format = 0;
    HGLOBAL mem = nullptr;
    if (entry.kind == ClipboardKind::text) {
        format = CF_UNICODETEXT;
        const size_t bytes = (entry.fullText.size() + 1) * sizeof(wchar_t);
        mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            if (auto* dst = static_cast<wchar_t*>(GlobalLock(mem))) {
                std::memcpy(dst, entry.fullText.c_str(), bytes);
                GlobalUnlock(mem);
            } else {
                GlobalFree(mem);
                mem = nullptr;
            }
        }
    } else if (entry.kind == ClipboardKind::files) {
        format = CF_HDROP;
        size_t chars = 1; // final double-NUL terminator
        for (const auto& f : entry.files)
            chars += f.size() + 1;
        const size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (mem) {
            if (auto* base = static_cast<uint8_t*>(GlobalLock(mem))) {
                auto* df = reinterpret_cast<DROPFILES*>(base);
                df->pFiles = sizeof(DROPFILES);
                df->fWide = TRUE;
                auto* dst = reinterpret_cast<wchar_t*>(base + sizeof(DROPFILES));
                for (const auto& f : entry.files) {
                    std::memcpy(dst, f.c_str(), (f.size() + 1) * sizeof(wchar_t));
                    dst += f.size() + 1;
                }
                *dst = L'\0';
                GlobalUnlock(mem);
            } else {
                GlobalFree(mem);
                mem = nullptr;
            }
        }
    } else if (entry.kind == ClipboardKind::image) {
        format = CF_DIB;
        const size_t bytes = entry.dibBytes->size();
        mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            if (auto* dst = static_cast<uint8_t*>(GlobalLock(mem))) {
                std::memcpy(dst, entry.dibBytes->data(), bytes);
                GlobalUnlock(mem);
            } else {
                GlobalFree(mem);
                mem = nullptr;
            }
        }
    }
    if (!mem || format == 0) return false;

    // Bounded short retry for user-initiated copy (at most ~30ms total).
    bool opened = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(ownerWindow) != FALSE) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        GlobalFree(mem);
        return false;
    }

    bool ok = false;
    if (EmptyClipboard() != FALSE) {
        ok = (SetClipboardData(format, mem) != nullptr);
    }
    if (!ok) {
        GlobalFree(mem);
    }

    CloseClipboard();
    if (ok) {
        outSequence = GetClipboardSequenceNumber();
    }
    return ok;
}

void sendClipboardPasteChord() {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_CONTROL;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 'V';
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = 'V';
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_CONTROL;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

} // namespace island
