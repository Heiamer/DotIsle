#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace island::clipboard_core {

inline constexpr size_t kMaxImageWidth = 16384;
inline constexpr size_t kMaxImageHeight = 16384;
inline constexpr size_t kMaxSingleImageBytes = 4 * 1024 * 1024;       // 4 MiB per image
inline constexpr size_t kMinImageCacheQuotaBytes = 1 * 1024 * 1024;   // 1 MiB
inline constexpr size_t kMaxImageCacheQuotaBytes = 256 * 1024 * 1024; // 256 MiB
inline constexpr size_t kDefaultImageCacheQuotaBytes = 32 * 1024 * 1024; // 32 MiB
inline constexpr size_t kMaxClipboardFiles = 64;
inline constexpr size_t kMaxIgnoredProcesses = 64;

enum class ClipboardKind : uint8_t {
    Text = 0,
    Image = 1,
    Files = 2,
};

inline std::string_view kindToString(ClipboardKind kind) noexcept {
    switch (kind) {
    case ClipboardKind::Text: return "text";
    case ClipboardKind::Image: return "image";
    case ClipboardKind::Files: return "files";
    }
    return "text";
}

inline std::optional<ClipboardKind> parseClipboardKind(std::string_view raw) noexcept {
    std::string lower;
    lower.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    if (lower == "text") return ClipboardKind::Text;
    if (lower == "image") return ClipboardKind::Image;
    if (lower == "files" || lower == "file") return ClipboardKind::Files;
    return std::nullopt;
}

inline std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

inline std::string_view trimAscii(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

// Extracts lowercase executable base name (e.g. "C:\Program Files\KeePassXC\KeePassXC.exe" -> "keepassxc.exe").
inline std::string normalizeProcessName(std::string_view raw) {
    std::string_view trimmed = trimAscii(raw);
    if (trimmed.empty()) return {};
    const size_t slashPos = trimmed.find_last_of("\\/");
    if (slashPos != std::string_view::npos) {
        trimmed = trimmed.substr(slashPos + 1);
    }
    std::string lower = toLowerAscii(trimmed);
    // Reject control characters
    for (unsigned char c : lower) {
        if (c < 0x20u || c == 0x7Fu) return {};
    }
    return lower;
}

inline std::string stripExeSuffix(std::string_view normalized) {
    if (normalized.size() > 4 && normalized.ends_with(".exe")) {
        return std::string(normalized.substr(0, normalized.size() - 4));
    }
    return std::string(normalized);
}

inline constexpr std::array<std::string_view, 12> kDefaultIgnoredProcesses = {{
    "keepass.exe",
    "keepassxc.exe",
    "1password.exe",
    "bitwarden.exe",
    "lastpass.exe",
    "dashlane.exe",
    "enpass.exe",
    "roboform.exe",
    "nordpass.exe",
    "protonpass.exe",
    "vaultwarden.exe",
    "passwordsafe.exe",
}};

inline bool isProcessBlacklisted(
    std::string_view processPathOrName,
    const std::vector<std::string>& customBlacklist,
    bool includeDefaults = true) {
    const std::string proc = normalizeProcessName(processPathOrName);
    if (proc.empty()) return false;
    const std::string procBase = stripExeSuffix(proc);

    auto matches = [&](std::string_view entry) -> bool {
        const std::string norm = normalizeProcessName(entry);
        if (norm.empty()) return false;
        return proc == norm || procBase == stripExeSuffix(norm);
    };

    if (includeDefaults) {
        for (const auto& def : kDefaultIgnoredProcesses) {
            if (matches(def)) return true;
        }
    }
    for (const auto& custom : customBlacklist) {
        if (matches(custom)) return true;
    }
    return false;
}

inline uint64_t fnv1a64(const uint8_t* data, size_t size) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < size; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline std::string hexHash64(uint64_t value) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[value & 0xFu];
        value >>= 4u;
    }
    return out;
}

inline uint16_t readLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

inline uint32_t readLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

inline int32_t readLeI32(const uint8_t* p) noexcept {
    uint32_t u = readLe32(p);
    int32_t s = 0;
    std::memcpy(&s, &u, sizeof(s));
    return s;
}

inline void writeLe16(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

inline void writeLe32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
}

struct DibInfo {
    bool valid = false;
    uint32_t headerSize = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint16_t bitCount = 0;
    uint32_t compression = 0;
    uint32_t pixelOffsetInDib = 0;
    std::string hash;
    std::string error;
};

// Validates a CF_DIB / CF_DIBV5 memory block without UB or integer overflow.
inline DibInfo parseDibBuffer(const uint8_t* data, size_t size, size_t maxBytes = kMaxSingleImageBytes) {
    DibInfo info{};
    if (!data || size < 40u) {
        info.error = "DIB 数据为空或头部不完整";
        return info;
    }
    if (size > maxBytes) {
        info.error = "DIB 图片数据超过单条配额上限";
        return info;
    }

    const uint32_t biSize = readLe32(data + 0);
    // Standard BITMAPINFOHEADER(40), BITMAPV2(52), BITMAPV3(56), BITMAPV4(108), BITMAPV5(124)
    if (biSize < 40u || biSize > 256u || static_cast<size_t>(biSize) > size) {
        info.error = "DIB 头部长度无效";
        return info;
    }

    const int32_t rawW = readLeI32(data + 4);
    const int32_t rawH = readLeI32(data + 8);
    const uint16_t planes = readLe16(data + 12);
    const uint16_t bpp = readLe16(data + 14);
    const uint32_t compression = readLe32(data + 16);
    const uint32_t clrUsed = readLe32(data + 32);

    if (rawW <= 0 || rawH == 0 || rawH == INT32_MIN) {
        info.error = "DIB 图片宽高无效";
        return info;
    }
    const uint32_t w = static_cast<uint32_t>(rawW);
    const uint32_t h = static_cast<uint32_t>(rawH < 0 ? -rawH : rawH);
    if (w > kMaxImageWidth || h > kMaxImageHeight) {
        info.error = "DIB 图片尺寸超过安全上限";
        return info;
    }
    if (planes != 1u) {
        info.error = "DIB 颜色平面数无效";
        return info;
    }
    if (bpp != 1u && bpp != 4u && bpp != 8u && bpp != 16u && bpp != 24u && bpp != 32u) {
        info.error = "DIB 位深不受支持";
        return info;
    }
    // Accept BI_RGB(0), BI_RLE8(1), BI_RLE4(2), BI_BITFIELDS(3)
    if (compression > 3u) {
        info.error = "DIB 压缩格式不受支持";
        return info;
    }

    uint64_t colorTableBytes = 0;
    if (bpp <= 8u) {
        const uint64_t maxColors = 1ULL << bpp;
        const uint64_t count = (clrUsed == 0u) ? maxColors : std::min<uint64_t>(clrUsed, maxColors);
        colorTableBytes = count * 4ULL;
    } else if (compression == 3u && biSize == 40u) {
        // BI_BITFIELDS with 40-byte BITMAPINFOHEADER appends 3 DWORD color masks
        colorTableBytes = 12ULL;
    } else if (clrUsed > 0u && clrUsed <= 256u) {
        colorTableBytes = static_cast<uint64_t>(clrUsed) * 4ULL;
    }

    const uint64_t pixelOff = static_cast<uint64_t>(biSize) + colorTableBytes;
    if (pixelOff >= size) {
        info.error = "DIB 缺少像素数据";
        return info;
    }

    // For uncompressed BI_RGB(0) or BI_BITFIELDS(3), verify buffer holds all scanlines
    if (compression == 0u || compression == 3u) {
        const uint64_t rowBits = static_cast<uint64_t>(w) * static_cast<uint64_t>(bpp);
        const uint64_t stride = ((rowBits + 31ULL) / 32ULL) * 4ULL;
        if (stride > maxBytes || static_cast<uint64_t>(h) > (maxBytes / std::max<uint64_t>(1ULL, stride))) {
            info.error = "DIB 像素缓冲区溢出";
            return info;
        }
        const uint64_t requiredPixels = stride * static_cast<uint64_t>(h);
        if (pixelOff + requiredPixels > size) {
            info.error = "DIB 像素数据被截断";
            return info;
        }
    }

    info.valid = true;
    info.headerSize = biSize;
    info.width = w;
    info.height = h;
    info.bitCount = bpp;
    info.compression = compression;
    info.pixelOffsetInDib = static_cast<uint32_t>(pixelOff);
    info.hash = hexHash64(fnv1a64(data, size));
    return info;
}

// Wraps a validated CF_DIB / CF_DIBV5 buffer into a standard BMP file (14-byte BITMAPFILEHEADER + DIB).
inline bool buildBmpFromDib(const uint8_t* dibData, size_t dibSize, std::vector<uint8_t>& outBmp, DibInfo* outInfo = nullptr) {
    DibInfo info = parseDibBuffer(dibData, dibSize);
    if (outInfo) *outInfo = info;
    if (!info.valid) {
        outBmp.clear();
        return false;
    }
    const size_t totalSize = 14u + dibSize;
    if (totalSize > UINT32_MAX) {
        outBmp.clear();
        return false;
    }
    outBmp.resize(totalSize);
    std::memset(outBmp.data(), 0, 14u);
    outBmp[0] = 'B';
    outBmp[1] = 'M';
    writeLe32(outBmp.data() + 2, static_cast<uint32_t>(totalSize));
    writeLe32(outBmp.data() + 10, 14u + info.pixelOffsetInDib);
    std::memcpy(outBmp.data() + 14u, dibData, dibSize);
    return true;
}

// Extracts raw DIB bytes from a BMP file (strips 14-byte BITMAPFILEHEADER and re-validates).
inline bool extractDibFromBmp(const uint8_t* bmpData, size_t bmpSize, std::vector<uint8_t>& outDib, DibInfo* outInfo = nullptr) {
    if (!bmpData || bmpSize <= 14u || bmpData[0] != 'B' || bmpData[1] != 'M') {
        outDib.clear();
        return false;
    }
    const uint8_t* dibPtr = bmpData + 14u;
    const size_t dibSize = bmpSize - 14u;
    DibInfo info = parseDibBuffer(dibPtr, dibSize);
    if (outInfo) *outInfo = info;
    if (!info.valid) {
        outDib.clear();
        return false;
    }
    outDib.assign(dibPtr, dibPtr + dibSize);
    return true;
}

inline std::vector<std::string> sanitizeFileList(const std::vector<std::string>& rawFiles) {
    std::vector<std::string> out;
    std::set<std::string> seenLower;
    for (const auto& f : rawFiles) {
        if (out.size() >= kMaxClipboardFiles) break;
        std::string trimmed(trimAscii(f));
        if (trimmed.empty() || trimmed.size() > 32000u) continue;
        bool bad = false;
        for (unsigned char c : trimmed) {
            if (c < 0x20u || c == 0x7Fu) {
                bad = true;
                break;
            }
        }
        if (bad) continue;
        if (seenLower.insert(toLowerAscii(trimmed)).second) {
            out.push_back(std::move(trimmed));
        }
    }
    return out;
}

inline std::string computeFilesFingerprint(const std::vector<std::string>& files) {
    std::string joined;
    for (const auto& f : files) {
        joined += toLowerAscii(f);
        joined.push_back('\n');
    }
    return hexHash64(fnv1a64(reinterpret_cast<const uint8_t*>(joined.data()), joined.size()));
}

struct SearchQuery {
    std::string keyword;
    std::string kind; // "", "all", "text", "image", "files"
    bool pinnedOnly = false;
    size_t limit = 50;
    size_t offset = 0;
};

struct SearchableEntry {
    std::string kind = "text";
    std::string text;
    std::string preview;
    std::string imageHash;
    std::string sourceApp;
    std::vector<std::string> files;
    bool pinned = false;
};

inline bool matchesSearchQuery(const SearchableEntry& entry, const SearchQuery& q) {
    if (q.pinnedOnly && !entry.pinned) return false;
    const std::string kindFilter = toLowerAscii(trimAscii(q.kind));
    if (!kindFilter.empty() && kindFilter != "all") {
        if (toLowerAscii(entry.kind) != kindFilter) return false;
    }
    const std::string kw = toLowerAscii(trimAscii(q.keyword));
    if (kw.empty()) return true;

    if (toLowerAscii(entry.text).find(kw) != std::string::npos) return true;
    if (toLowerAscii(entry.preview).find(kw) != std::string::npos) return true;
    if (toLowerAscii(entry.imageHash).find(kw) != std::string::npos) return true;
    if (toLowerAscii(entry.sourceApp).find(kw) != std::string::npos) return true;
    for (const auto& f : entry.files) {
        if (toLowerAscii(f).find(kw) != std::string::npos) return true;
    }
    return false;
}

// Identifies Windows desktop/taskbar shell window classes that must never receive synthetic Ctrl+V.
inline bool isShellWindowClassName(std::string_view className) {
    const std::string lower = toLowerAscii(trimAscii(className));
    if (lower.empty()) return false;
    static constexpr std::array<std::string_view, 7> kShellClasses = {{
        "progman",
        "workerw",
        "shell_traywnd",
        "shell_secondarytraywnd",
        "notifyiconoverflowwindow",
        "tasklistthumbnailwnd",
        "mstasklistwclass",
    }};
    for (const auto& cls : kShellClasses) {
        if (lower == cls) return true;
    }
    return false;
}

struct PasteTargetCandidate {
    uint64_t hwnd = 0;
    uint32_t ownerPid = 0;
    bool exists = false;
    bool visible = false;
    bool minimized = false;
    bool isSelfWindow = false;
    bool isShellWindow = false;
    uint32_t expectedPid = 0;
};

struct ModifierKeyState {
    bool shiftDown = false;
    bool altDown = false;
    bool winDown = false;
    bool ctrlDown = false;
};

// Rejects synthetic Ctrl+V when Shift/Alt/Win are physically held so we never
// accidentally trigger Ctrl+Shift+V, Ctrl+Alt+V, or Win+Ctrl+V.
inline bool hasConflictingModifierHeld(const ModifierKeyState& state) noexcept {
    return state.shiftDown || state.altDown || state.winDown;
}

struct AutoPasteDecision {
    bool shouldPaste = false;
    uint64_t targetHwnd = 0;
    std::string reason;
};

// Pure C++23 previous external foreground window tracker.
// Ignores own-process windows and desktop/taskbar shell windows so auto-paste
// always targets the user's real prior application window (HWND + PID pair).
class FocusWindowTracker {
public:
    struct TrackedTarget {
        uint64_t hwnd = 0;
        uint32_t pid = 0;
        constexpr bool valid() const noexcept { return hwnd != 0 && pid != 0; }
    };

    void observeForeground(
        uint64_t hwnd,
        uint32_t ownerPid,
        uint32_t selfPid,
        bool isSelfWindow,
        bool isShellWindow) noexcept {
        if (hwnd == 0 || ownerPid == 0 || isSelfWindow || isShellWindow) return;
        if (selfPid != 0 && ownerPid == selfPid) return;
        lastExternalHwnd_ = hwnd;
        lastExternalPid_ = ownerPid;
    }

    uint64_t lastExternalHwnd() const noexcept { return lastExternalHwnd_; }
    uint32_t lastExternalPid() const noexcept { return lastExternalPid_; }
    TrackedTarget lastExternalTarget() const noexcept { return {lastExternalHwnd_, lastExternalPid_}; }

    void clear() noexcept {
        lastExternalHwnd_ = 0;
        lastExternalPid_ = 0;
    }

private:
    uint64_t lastExternalHwnd_ = 0;
    uint32_t lastExternalPid_ = 0;
};

inline AutoPasteDecision evaluateAutoPaste(
    bool autoPasteEnabled,
    bool copySucceeded,
    const PasteTargetCandidate& target,
    uint32_t selfPid) {
    if (!copySucceeded) {
        return {false, 0, "剪贴板回写未成功，跳过自动粘贴"};
    }
    if (!autoPasteEnabled) {
        return {false, 0, "自动粘贴开关未开启"};
    }
    if (target.hwnd == 0 || !target.exists) {
        return {false, 0, "未找到可恢复的前一个焦点窗口"};
    }
    if (target.isSelfWindow || (selfPid != 0 && target.ownerPid == selfPid)) {
        return {false, 0, "安全拦截：禁止向自身进程窗口发送自动粘贴"};
    }
    if (target.expectedPid != 0 && target.ownerPid != target.expectedPid) {
        return {false, 0, "安全拦截：目标窗口进程 PID 已变更（句柄可能已被复用）"};
    }
    if (target.isShellWindow) {
        return {false, 0, "跳过桌面或任务栏壳层窗口"};
    }
    if (!target.visible || target.minimized) {
        return {false, 0, "目标窗口不可见或已最小化，跳过自动粘贴"};
    }
    return {true, target.hwnd, "允许恢复目标窗口并发送 Ctrl+V"};
}

// Validates that a clipboard file path is a safe local drive absolute path suitable for OLE drag-out.
// Allows legitimate Windows filename characters such as '&' and '\'' while strictly blocking
// control characters, Windows illegal path characters, path traversal segments (".."),
// ADS streams (extra ':'), and UNC/device prefixes.
inline bool isSafeLocalDragPath(std::string_view rawPath) {
    const std::string_view trimmed = trimAscii(rawPath);
    if (trimmed.size() < 3 || trimmed.size() > 32000u) return false;
    for (unsigned char ch : trimmed) {
        if (ch < 0x20u || ch == 0x7Fu) return false;
        switch (ch) {
        case '|': case '<': case '>': case '"': case '*': case '?':
            return false;
        default:
            break;
        }
    }
    if (trimmed.starts_with("\\\\") || trimmed.starts_with("//") ||
        trimmed.starts_with("\\?" "?\\") || trimmed.starts_with("/?" "?/")) {
        return false;
    }
    const unsigned char drive = static_cast<unsigned char>(trimmed[0]);
    if (!std::isalpha(drive) || trimmed[1] != ':' || (trimmed[2] != '\\' && trimmed[2] != '/')) {
        return false;
    }
    if (trimmed.find(':', 2) != std::string_view::npos) {
        return false;
    }
    // Strictly reject ".." path traversal segments
    size_t pos = 3;
    while (pos < trimmed.size()) {
        const size_t sep = trimmed.find_first_of("\\/", pos);
        const std::string_view segment = (sep == std::string_view::npos)
            ? trimmed.substr(pos)
            : trimmed.substr(pos, sep - pos);
        if (segment == "..") {
            return false;
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    if (trimmed.back() == '.' || trimmed.back() == ' ') {
        return false;
    }
    return true;
}

template <typename EntryT>
inline std::optional<size_t> selectEntryIndexById(
    const std::vector<EntryT>& entries,
    std::string_view targetId) noexcept {
    if (targetId.empty()) return std::nullopt;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].id == targetId) return i;
    }
    return std::nullopt;
}

} // namespace island::clipboard_core
