#include "shelf.h"
#include "i18n.h"
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <format>

namespace island::shelf {
namespace fs = std::filesystem;

namespace {
uint64_t fnv1a64(std::wstring_view text) noexcept {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t ch : text) {
        uint32_t v = static_cast<uint32_t>(std::towlower(static_cast<wint_t>(ch)));
        hash ^= static_cast<uint64_t>(v & 0xFFu);
        hash *= 1099511628211ull;
        hash ^= static_cast<uint64_t>((v >> 8) & 0xFFu);
        hash *= 1099511628211ull;
    }
    return hash;
}

bool isDriveRoot(std::wstring_view p) noexcept {
    return p.size() == 3 && std::iswalpha(static_cast<wint_t>(p[0])) && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/');
}
} // namespace

std::wstring modeToString(TransferMode mode) {
    return mode == TransferMode::Move ? L"move" : L"copy";
}

TransferMode modeFromString(std::wstring_view text, TransferMode fallback) {
    if (text == L"move" || text == L"Move" || text == L"MOVE") return TransferMode::Move;
    if (text == L"copy" || text == L"Copy" || text == L"COPY") return TransferMode::Copy;
    return fallback;
}

std::wstring dropActionToString(DropAction action) {
    switch (action) {
    case DropAction::CopyToFolder:
        return L"copy";
    case DropAction::MoveToFolder:
        return L"move";
    case DropAction::Stage:
    default:
        return L"stage";
    }
}

DropAction dropActionFromString(std::wstring_view text, DropAction fallback) {
    if (text == L"copy" || text == L"Copy" || text == L"COPY") return DropAction::CopyToFolder;
    if (text == L"move" || text == L"Move" || text == L"MOVE") return DropAction::MoveToFolder;
    if (text == L"stage" || text == L"Stage" || text == L"STAGE") return DropAction::Stage;
    return fallback;
}

bool isSafeShelfPath(std::wstring_view raw) noexcept {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n'))
        ++start;
    while (end > start &&
           (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n'))
        --end;
    if (end - start >= 2 && raw[start] == L'"' && raw[end - 1] == L'"') {
        ++start;
        --end;
    }
    if (start >= end || (end - start) > 4096) return false;

    const std::wstring_view trimmed = raw.substr(start, end - start);
    for (wchar_t ch : trimmed) {
        if (ch == L'\0' || static_cast<uint32_t>(ch) < 0x20u) return false;
    }
    // Reject Windows device/extended namespaces and UNC paths.
    if (trimmed.starts_with(L"\\\\.\\") || trimmed.starts_with(L"\\\\?\\") || trimmed.starts_with(L"\\\\") ||
        trimmed.starts_with(L"//")) {
        return false;
    }
    // Reject path traversal segments ("..").
    size_t pos = 0;
    while (pos < trimmed.size()) {
        size_t sep = trimmed.find_first_of(L"\\/", pos);
        const std::wstring_view seg =
            (sep == std::wstring_view::npos) ? trimmed.substr(pos) : trimmed.substr(pos, sep - pos);
        if (seg == L"..") return false;
        if (sep == std::wstring_view::npos) break;
        pos = sep + 1;
    }
    // Require either Windows drive path (e.g. C:\...) or POSIX absolute path (/...).
    const bool isWinDrive = trimmed.size() >= 3 && std::iswalpha(static_cast<wint_t>(trimmed[0])) &&
                            trimmed[1] == L':' && (trimmed[2] == L'\\' || trimmed[2] == L'/');
    const bool isPosixAbs = trimmed[0] == L'/';
    return isWinDrive || isPosixAbs;
}

namespace {
constexpr wchar_t asciiLowerWide(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

bool asciiEqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLowerWide(a[i]) != asciiLowerWide(b[i])) return false;
    }
    return true;
}

std::wstring_view trimShelfPath(std::wstring_view path) noexcept {
    size_t start = 0;
    size_t end = path.size();
    while (start < end && (path[start] == L' ' || path[start] == L'\t' || path[start] == L'\r' || path[start] == L'\n'))
        ++start;
    while (end > start &&
           (path[end - 1] == L' ' || path[end - 1] == L'\t' || path[end - 1] == L'\r' || path[end - 1] == L'\n'))
        --end;
    if (end - start >= 2 && path[start] == L'"' && path[end - 1] == L'"') {
        ++start;
        --end;
    }
    return path.substr(start, end - start);
}
} // namespace

bool isSafeShelfOpenPathSyntax(std::wstring_view path) noexcept {
    if (!isSafeShelfPath(path)) return false;

    const std::wstring_view trimmed = trimShelfPath(path);
    if (trimmed.empty() || trimmed.size() > 2048) return false;

    // Reject additional Windows device/extended prefixes and NTFS Alternate Data Streams (extra colons).
    if (trimmed.starts_with(L"\\?") || trimmed.starts_with(L"/?") || trimmed.starts_with(L"\\.") ||
        trimmed.starts_with(L"/.")) {
        return false;
    }
    const bool isWinDrive =
        trimmed.size() >= 3 &&
        ((trimmed[0] >= L'A' && trimmed[0] <= L'Z') || (trimmed[0] >= L'a' && trimmed[0] <= L'z')) &&
        trimmed[1] == L':' && (trimmed[2] == L'\\' || trimmed[2] == L'/');
    if (isWinDrive) {
        if (trimmed.size() >= 2 && std::wstring_view(trimmed).substr(2).contains(L':')) return false;
    } else if (trimmed.contains(L':')) {
        return false;
    }
    return true;
}

bool isSafeShelfOpenPath(std::wstring_view path) noexcept {
    if (!isSafeShelfOpenPathSyntax(path)) return false;

    const std::wstring_view trimmed = trimShelfPath(path);

    // Trailing path separator indicates a directory path (no file extension to check).
    if (trimmed.back() == L'\\' || trimmed.back() == L'/') return true;

    const size_t sep = trimmed.find_last_of(L"\\/");
    std::wstring_view fileName = (sep == std::wstring_view::npos) ? trimmed : trimmed.substr(sep + 1);
    // Strip trailing dots and spaces to defeat Windows filename normalization bypasses (e.g. "evil.exe.").
    while (!fileName.empty() && (fileName.back() == L'.' || fileName.back() == L' ')) {
        fileName.remove_suffix(1);
    }
    if (fileName.empty()) return true;

    const size_t dot = fileName.rfind(L'.');
    if (dot == std::wstring_view::npos || dot == 0) return true;

    const std::wstring_view rawExt = fileName.substr(dot);

    // Strict allowlist of non-executable document, text, data, image, media, and safe archive extensions.
    // Modeled on island::isAllowedLocalFileExtension in display_link.h; never allows shell-executed types
    // such as .exe, .lnk, .url, .chm, .iso, .diagcab, .settingcontent-ms, .appref-ms, .library-ms, etc.
    static constexpr std::wstring_view kAllowedExtensions[] = {
        L".txt", L".md",   L".markdown", L".log",  L".csv",  L".tsv",  L".json", L".yaml", L".yml", L".xml",
        L".ini", L".toml", L".pdf",      L".rtf",  L".doc",  L".docx", L".xls",  L".xlsx", L".ppt", L".pptx",
        L".odt", L".ods",  L".odp",      L".epub", L".png",  L".jpg",  L".jpeg", L".gif",  L".bmp", L".webp",
        L".ico", L".tif",  L".tiff",     L".avif", L".heic", L".mp3",  L".flac", L".wav",  L".ogg", L".m4a",
        L".aac", L".wma",  L".opus",     L".mp4",  L".mkv",  L".mov",  L".avi",  L".webm", L".wmv", L".m4v",
        L".zip", L".7z",   L".tar",      L".gz",   L".tgz",  L".rar",
    };
    for (std::wstring_view allowed : kAllowedExtensions) {
        if (asciiEqualsIgnoreCase(rawExt, allowed)) return true;
    }
    return false;
}

std::wstring normalizePath(std::wstring_view raw) {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n'))
        ++start;
    while (end > start &&
           (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n'))
        --end;
    if (end - start >= 2 && raw[start] == L'"' && raw[end - 1] == L'"') {
        ++start;
        --end;
    }
    if (start >= end) return {};

    std::wstring text(raw.substr(start, end - start));
#ifdef _WIN32
    std::replace(text.begin(), text.end(), L'/', L'\\');
#endif
    std::error_code ec;
    fs::path p(text);
    p = p.lexically_normal();
    std::wstring out = p.wstring();

    // Strip trailing separator unless it's a root path (e.g. "/" or "C:\").
    while (out.size() > 1 && (out.back() == L'\\' || out.back() == L'/')) {
        if (isDriveRoot(out)) break;
        out.pop_back();
    }
    return out;
}

std::wstring extractDisplayName(std::wstring_view normalizedPath) {
    if (normalizedPath.empty()) return {};
    fs::path p(normalizedPath);
    auto name = p.filename().wstring();
    if (!name.empty() && name != L"." && name != L"\\") return name;
    return std::wstring(normalizedPath);
}

std::wstring extractFileType(std::wstring_view normalizedPath, bool isDirectory) {
    if (isDirectory) return i18n::tr("island.shelf.type.folder", L"文件夹");
    fs::path p(normalizedPath);
    auto ext = p.extension().wstring();
    if (ext.size() <= 1) return i18n::tr("island.shelf.type.file", L"文件");
    ext.erase(ext.begin());
    for (auto& ch : ext) {
        ch = static_cast<wchar_t>(std::towupper(static_cast<wint_t>(ch)));
    }
    return ext;
}

std::wstring formatByteSize(uint64_t bytes) {
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (bytes < 1024u) return std::format(L"{} B", bytes);
    if (bytes < 1024u * 1024u) return std::format(L"{:.1f} KB", static_cast<double>(bytes) / kKiB);
    if (bytes < 1024ull * 1024ull * 1024ull) return std::format(L"{:.1f} MB", static_cast<double>(bytes) / kMiB);
    return std::format(L"{:.2f} GB", static_cast<double>(bytes) / kGiB);
}

uint64_t computeIconCacheKey(std::wstring_view normalizedPath, bool isDirectory) {
    if (isDirectory) return fnv1a64(L"<dir>");
    fs::path p(normalizedPath);
    auto ext = p.extension().wstring();
    if (ext.empty()) return fnv1a64(L"<file>");
    // Executables, shortcuts, and icons have per-file icons.
    std::wstring lower = ext;
    for (auto& ch : lower)
        ch = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
    if (lower == L".exe" || lower == L".lnk" || lower == L".ico" || lower == L".cur") {
        return fnv1a64(normalizedPath);
    }
    return fnv1a64(lower);
}

uint32_t resolveDropEffect(TransferMode mode, uint32_t keyState, uint32_t allowedEffects) {
    const bool ctrl = (keyState & kKeyStateControl) != 0;
    const bool shift = (keyState & kKeyStateShift) != 0;
    uint32_t desired = (mode == TransferMode::Move) ? kDropEffectMove : kDropEffectCopy;
    if (ctrl && !shift)
        desired = kDropEffectCopy;
    else if (shift && !ctrl)
        desired = kDropEffectMove;

    if ((allowedEffects & desired) != 0) return desired;
    if ((allowedEffects & kDropEffectCopy) != 0) return kDropEffectCopy;
    if ((allowedEffects & kDropEffectMove) != 0) return kDropEffectMove;
    return kDropEffectNone;
}

std::wstring ShelfStore::foldCase(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
    }
    return out;
}

void ShelfStore::enforceCapacity() {
    if (items_.size() > config_.maxItems) {
        items_.resize(config_.maxItems);
    }
}

void ShelfStore::populateMetadata(ShelfItem& item, bool checkFilesystem) {
    item.displayName = extractDisplayName(item.path);
    if (!checkFilesystem) {
        item.missing = false;
        item.fileType = extractFileType(item.path, item.isDirectory);
        item.iconCacheKey = computeIconCacheKey(item.path, item.isDirectory);
        return;
    }
    std::error_code ec;
    const bool exists = fs::exists(fs::path(item.path), ec);
    if (ec || !exists) {
        item.missing = true;
        item.sizeBytes = 0;
        item.fileCount = 1;
        item.isDirectory = false;
        item.fileType = extractFileType(item.path, false);
        item.iconCacheKey = computeIconCacheKey(item.path, false);
        return;
    }
    item.missing = false;
    item.isDirectory = fs::is_directory(fs::path(item.path), ec);
    if (ec) item.isDirectory = false;

    if (item.isDirectory) {
        item.sizeBytes = 0;
        uint32_t count = 0;
        constexpr uint32_t kScanCap = 512;
        for (const auto& entry :
             fs::directory_iterator(fs::path(item.path), fs::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            ++count;
            std::error_code szEc;
            if (entry.is_regular_file(szEc) && !szEc) {
                auto sz = entry.file_size(szEc);
                if (!szEc) item.sizeBytes += static_cast<uint64_t>(sz);
            }
            if (count >= kScanCap) break;
        }
        item.fileCount = std::max<uint32_t>(1u, count);
    } else {
        auto sz = fs::file_size(fs::path(item.path), ec);
        item.sizeBytes = ec ? 0u : static_cast<uint64_t>(sz);
        item.fileCount = 1u;
    }
    item.fileType = extractFileType(item.path, item.isDirectory);
    item.iconCacheKey = computeIconCacheKey(item.path, item.isDirectory);
}

size_t ShelfStore::addPaths(const std::vector<std::wstring>& rawPaths, bool checkFilesystem, uint64_t nowSec) {
    if (!config_.enabled) return 0;
    size_t changed = 0;
    for (const auto& raw : rawPaths) {
        if (!isSafeShelfPath(raw)) continue;
        auto norm = normalizePath(raw);
        if (norm.empty()) continue;
        auto folded = foldCase(norm);

        auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const ShelfItem& existing) { return foldCase(existing.path) == folded; });
        if (it != items_.end()) {
            ShelfItem updated = std::move(*it);
            items_.erase(it);
            updated.path = norm;
            if (nowSec > 0) updated.stagedAtSec = nowSec;
            populateMetadata(updated, checkFilesystem);
            items_.insert(items_.begin(), std::move(updated));
            ++changed;
            continue;
        }

        ShelfItem item;
        item.id = L"shelf-" + std::to_wstring(nextSeq_++);
        item.path = std::move(norm);
        item.stagedAtSec = nowSec;
        populateMetadata(item, checkFilesystem);
        items_.insert(items_.begin(), std::move(item));
        ++changed;
    }
    if (changed > 0) {
        enforceCapacity();
        ++revision_;
    }
    return changed;
}

bool ShelfStore::removeById(std::wstring_view id) {
    auto it = std::find_if(items_.begin(), items_.end(), [&](const ShelfItem& item) { return item.id == id; });
    if (it == items_.end()) return false;
    items_.erase(it);
    ++revision_;
    return true;
}

bool ShelfStore::removeByPath(std::wstring_view rawPath) {
    auto norm = normalizePath(rawPath);
    if (norm.empty()) return false;
    auto folded = foldCase(norm);
    auto it = std::find_if(items_.begin(), items_.end(),
                           [&](const ShelfItem& item) { return foldCase(item.path) == folded; });
    if (it == items_.end()) return false;
    items_.erase(it);
    ++revision_;
    return true;
}

size_t ShelfStore::clear() {
    size_t n = items_.size();
    if (n == 0) return 0;
    items_.clear();
    ++revision_;
    return n;
}

void ShelfStore::setConfig(const ShelfConfig& next) {
    ShelfConfig normalized = next;
    normalized.maxItems = std::clamp(normalized.maxItems, kMinMaxItems, kMaxMaxItems);
    normalized.ttlMinutes = std::min(normalized.ttlMinutes, kMaxTtlMinutes);
    normalized.persistOnExit = !normalized.clearOnExit;
    if (normalized.maxSingleFileBytes == 0) normalized.maxSingleFileBytes = kDefaultMaxSingleFileBytes;
    if (normalized.maxTotalBytes == 0) normalized.maxTotalBytes = kDefaultMaxTotalBytes;
    if (config_ == normalized && items_.size() <= normalized.maxItems) return;
    config_ = normalized;
    enforceCapacity();
    ++revision_;
}

void ShelfStore::setEnabled(bool enabled) {
    if (config_.enabled == enabled) return;
    config_.enabled = enabled;
    ++revision_;
}

void ShelfStore::setAutoExpandOnDrag(bool autoExpand) {
    if (config_.autoExpandOnDrag == autoExpand) return;
    config_.autoExpandOnDrag = autoExpand;
    ++revision_;
}

void ShelfStore::setMode(TransferMode mode) {
    if (config_.mode == mode) return;
    config_.mode = mode;
    ++revision_;
}

void ShelfStore::setMaxItems(size_t maxItems) {
    size_t clamped = std::clamp(maxItems, kMinMaxItems, kMaxMaxItems);
    if (config_.maxItems == clamped && items_.size() <= clamped) return;
    config_.maxItems = clamped;
    enforceCapacity();
    ++revision_;
}

void ShelfStore::setTtlMinutes(uint32_t ttlMinutes) {
    uint32_t clamped = std::min(ttlMinutes, kMaxTtlMinutes);
    if (config_.ttlMinutes == clamped) return;
    config_.ttlMinutes = clamped;
    ++revision_;
}

void ShelfStore::setPersistOnExit(bool persist) {
    if (config_.persistOnExit == persist && config_.clearOnExit == !persist) return;
    config_.persistOnExit = persist;
    config_.clearOnExit = !persist;
    ++revision_;
}

void ShelfStore::setClearOnExit(bool clearOnExit) {
    setPersistOnExit(!clearOnExit);
}

void ShelfStore::setTransferStatus(TransferStatus status) {
    if (status_ == status) return;
    status_ = std::move(status);
    ++revision_;
}

void ShelfStore::setActionAdapter(std::shared_ptr<IShelfActionAdapter> adapter) {
    actionAdapter_ = std::move(adapter);
}

bool ShelfStore::openContainingFolder(std::wstring_view itemId) const {
    const auto* item = findById(itemId);
    if (!item || !actionAdapter_) return false;
    return actionAdapter_->openContainingFolder(item->path);
}

std::vector<std::wstring> ShelfStore::copyPaths(std::wstring_view itemId) const {
    std::vector<std::wstring> paths;
    if (!itemId.empty()) {
        if (const auto* item = findById(itemId)) {
            paths.push_back(item->path);
        }
    } else {
        paths.reserve(items_.size());
        for (const auto& item : items_) {
            if (!item.missing) paths.push_back(item.path);
        }
    }
    if (!paths.empty() && actionAdapter_) {
        actionAdapter_->copyPathsToClipboard(paths);
    }
    return paths;
}

uint64_t ShelfStore::totalSizeBytes() const noexcept {
    uint64_t total = 0;
    for (const auto& item : items_) {
        total += item.sizeBytes;
    }
    return total;
}

bool ShelfStore::exceedsSingleFileLimit(const ShelfItem& item) const noexcept {
    return config_.maxSingleFileBytes > 0 && item.sizeBytes > config_.maxSingleFileBytes;
}

bool ShelfStore::exceedsTotalSizeLimit() const noexcept {
    return config_.maxTotalBytes > 0 && totalSizeBytes() > config_.maxTotalBytes;
}

size_t ShelfStore::pruneExpired(uint64_t nowSec) {
    if (config_.ttlMinutes == 0 || nowSec == 0) return 0;
    const uint64_t ttlSec = static_cast<uint64_t>(config_.ttlMinutes) * 60ull;
    const size_t before = items_.size();
    std::erase_if(items_, [&](const ShelfItem& item) {
        return item.stagedAtSec > 0 && nowSec > item.stagedAtSec && (nowSec - item.stagedAtSec) >= ttlSec;
    });
    const size_t removed = before - items_.size();
    if (removed > 0) ++revision_;
    return removed;
}

size_t ShelfStore::validateAll() {
    size_t missingCount = 0;
    bool changed = false;
    for (auto& item : items_) {
        std::error_code ec;
        bool exists = fs::exists(fs::path(item.path), ec);
        bool nowMissing = ec || !exists;
        if (item.missing != nowMissing) {
            item.missing = nowMissing;
            changed = true;
        }
        if (nowMissing) ++missingCount;
    }
    if (changed) ++revision_;
    return missingCount;
}

size_t ShelfStore::pruneMissing() {
    size_t before = items_.size();
    items_.erase(std::remove_if(items_.begin(), items_.end(), [](const ShelfItem& item) { return item.missing; }),
                 items_.end());
    size_t removed = before - items_.size();
    if (removed > 0) ++revision_;
    return removed;
}

std::vector<std::wstring> ShelfStore::validPathsForDrag(std::wstring_view itemId) {
    std::vector<std::wstring> result;
    bool changed = false;
    for (auto& item : items_) {
        if (!itemId.empty() && item.id != itemId) continue;
        std::error_code ec;
        bool exists = fs::exists(fs::path(item.path), ec);
        bool nowMissing = ec || !exists;
        if (item.missing != nowMissing) {
            item.missing = nowMissing;
            changed = true;
        }
        if (!nowMissing) {
            result.push_back(item.path);
        }
    }
    if (changed) ++revision_;
    return result;
}

const ShelfItem* ShelfStore::findById(std::wstring_view id) const noexcept {
    for (const auto& item : items_) {
        if (item.id == id) return &item;
    }
    return nullptr;
}

} // namespace island::shelf
