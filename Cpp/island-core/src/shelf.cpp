#include "shelf.h"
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
    item.iconCacheKey = computeIconCacheKey(item.path, item.isDirectory);
}

size_t ShelfStore::addPaths(const std::vector<std::wstring>& rawPaths, bool checkFilesystem) {
    size_t changed = 0;
    for (const auto& raw : rawPaths) {
        auto norm = normalizePath(raw);
        if (norm.empty()) continue;
        auto folded = foldCase(norm);

        auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const ShelfItem& existing) { return foldCase(existing.path) == folded; });
        if (it != items_.end()) {
            ShelfItem updated = std::move(*it);
            items_.erase(it);
            updated.path = norm;
            populateMetadata(updated, checkFilesystem);
            items_.insert(items_.begin(), std::move(updated));
            ++changed;
            continue;
        }

        ShelfItem item;
        item.id = L"shelf-" + std::to_wstring(nextSeq_++);
        item.path = std::move(norm);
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

void ShelfStore::setPersistOnExit(bool persist) {
    if (config_.persistOnExit == persist) return;
    config_.persistOnExit = persist;
    ++revision_;
}

void ShelfStore::setTransferStatus(TransferStatus status) {
    if (status_ == status) return;
    status_ = std::move(status);
    ++revision_;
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
