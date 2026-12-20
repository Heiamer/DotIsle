#include "clipboard.h"
#include "i18n.h"
#include "json_util.h"
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <set>
#include <sstream>

namespace island {
namespace {

wchar_t asciiLower(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c + 32);
    return static_cast<wchar_t>(std::towlower(c));
}

constexpr wchar_t kReplacementChar = static_cast<wchar_t>(0xFFFD);

constexpr bool isHighSurrogate(uint32_t cp) noexcept {
    return cp >= 0xD800u && cp <= 0xDBFFu;
}

constexpr bool isLowSurrogate(uint32_t cp) noexcept {
    return cp >= 0xDC00u && cp <= 0xDFFFu;
}

constexpr bool isSurrogateCodeUnit(uint32_t cp) noexcept {
    return cp >= 0xD800u && cp <= 0xDFFFu;
}

std::wstring sanitizeWideText(std::wstring_view input, size_t maxUnits, bool* outTruncated = nullptr) {
    if (outTruncated) *outTruncated = false;
    if (maxUnits == 0 || input.empty()) {
        if (outTruncated && !input.empty()) *outTruncated = true;
        return {};
    }
    std::wstring out;
    out.reserve(std::min(input.size(), maxUnits));
    size_t i = 0;
    while (i < input.size()) {
        const uint32_t u = static_cast<uint32_t>(input[i]);
        if (u == 0u) {
            ++i;
            continue;
        }
        if (isHighSurrogate(u)) {
            if (i + 1 < input.size() && isLowSurrogate(static_cast<uint32_t>(input[i + 1]))) {
                if (out.size() + 2 > maxUnits) {
                    if (outTruncated) *outTruncated = true;
                    break;
                }
                out.push_back(input[i]);
                out.push_back(input[i + 1]);
                i += 2;
                continue;
            }
            if (out.size() + 1 > maxUnits) {
                if (outTruncated) *outTruncated = true;
                break;
            }
            out.push_back(kReplacementChar);
            ++i;
            continue;
        }
        if (isLowSurrogate(u)) {
            if (out.size() + 1 > maxUnits) {
                if (outTruncated) *outTruncated = true;
                break;
            }
            out.push_back(kReplacementChar);
            ++i;
            continue;
        }
        if constexpr (sizeof(wchar_t) > 2) {
            if (u > 0x10FFFFu) {
                if (out.size() + 1 > maxUnits) {
                    if (outTruncated) *outTruncated = true;
                    break;
                }
                out.push_back(kReplacementChar);
                ++i;
                continue;
            }
        }
        if (out.size() + 1 > maxUnits) {
            if (outTruncated) *outTruncated = true;
            break;
        }
        out.push_back(input[i]);
        ++i;
    }
    return out;
}

std::wstring utf8ToWide(std::string_view input) {
    std::wstring out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        uint32_t cp = 0;
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == 0u) {
            ++i;
            continue;
        }
        if (c < 0x80u) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            if (i + 1 >= input.size()) {
                out.push_back(kReplacementChar);
                break;
            }
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            if ((c1 & 0xC0u) != 0x80u) {
                out.push_back(kReplacementChar);
                i += 1;
                continue;
            }
            cp = (static_cast<uint32_t>(c & 0x1Fu) << 6) | static_cast<uint32_t>(c1 & 0x3Fu);
            if (cp < 0x80u) {
                out.push_back(kReplacementChar);
                i += 2;
                continue;
            }
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            if (i + 2 >= input.size()) {
                out.push_back(kReplacementChar);
                break;
            }
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) {
                out.push_back(kReplacementChar);
                i += 1;
                continue;
            }
            cp = (static_cast<uint32_t>(c & 0x0Fu) << 12) | (static_cast<uint32_t>(c1 & 0x3Fu) << 6) |
                 static_cast<uint32_t>(c2 & 0x3Fu);
            if (cp < 0x800u || isSurrogateCodeUnit(cp)) {
                out.push_back(kReplacementChar);
                i += 3;
                continue;
            }
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            if (i + 3 >= input.size()) {
                out.push_back(kReplacementChar);
                break;
            }
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(input[i + 3]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
                out.push_back(kReplacementChar);
                i += 1;
                continue;
            }
            cp = (static_cast<uint32_t>(c & 0x07u) << 18) | (static_cast<uint32_t>(c1 & 0x3Fu) << 12) |
                 (static_cast<uint32_t>(c2 & 0x3Fu) << 6) | static_cast<uint32_t>(c3 & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) {
                out.push_back(kReplacementChar);
                i += 4;
                continue;
            }
            i += 4;
        } else {
            out.push_back(kReplacementChar);
            i += 1;
            continue;
        }
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                out.push_back(static_cast<wchar_t>(cp));
            } else {
                cp -= 0x10000u;
                out.push_back(static_cast<wchar_t>(0xD800u | (cp >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00u | (cp & 0x3FFu)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

std::string wideToUtf8(std::wstring_view input) {
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(input[i]);
        if (isHighSurrogate(cp)) {
            if (i + 1 < input.size()) {
                const uint32_t lo = static_cast<uint32_t>(input[i + 1]);
                if (isLowSurrogate(lo)) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    ++i;
                } else {
                    cp = 0xFFFDu;
                }
            } else {
                cp = 0xFFFDu;
            }
        } else if (isLowSurrogate(cp) || cp > 0x10FFFFu) {
            cp = 0xFFFDu;
        }
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

void appendJsonString(std::string& out, std::wstring_view wide) {
    island::json_util::appendJsonString(out, wideToUtf8(wide));
}

using island::json_util::JsonCursor;

std::wstring fileBaseName(std::wstring_view path) {
    auto sep = path.find_last_of(L"\\/");
    if (sep == std::wstring_view::npos) return std::wstring(path);
    return std::wstring(path.substr(sep + 1));
}

} // namespace

uint64_t clipboardFnv1a64(const uint8_t* data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        hash ^= static_cast<uint64_t>(data[i]);
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t clipboardFingerprintText(std::wstring_view text) {
    return clipboardFnv1a64(reinterpret_cast<const uint8_t*>(text.data()), text.size() * sizeof(wchar_t));
}

uint64_t clipboardFingerprintFiles(const std::vector<std::wstring>& files) {
    uint64_t hash = 14695981039346656037ull;
    for (const auto& f : files) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(f.data());
        for (size_t i = 0; i < f.size() * sizeof(wchar_t); ++i) {
            hash ^= static_cast<uint64_t>(bytes[i]);
            hash *= 1099511628211ull;
        }
        hash ^= 0xFFu;
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t clipboardFingerprintImage(uint32_t width, uint32_t height, const uint8_t* data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    uint32_t dims[2]{width, height};
    const auto* dimBytes = reinterpret_cast<const uint8_t*>(dims);
    for (size_t i = 0; i < sizeof(dims); ++i) {
        hash ^= static_cast<uint64_t>(dimBytes[i]);
        hash *= 1099511628211ull;
    }
    if (data && size > 0) {
        // Sample up to 64 KiB across the buffer so hashing large images stays sub-millisecond.
        const size_t step = size > 65536 ? (size / 65536) : 1;
        for (size_t i = 0; i < size; i += step) {
            hash ^= static_cast<uint64_t>(data[i]);
            hash *= 1099511628211ull;
        }
    }
    return hash;
}

std::wstring clipboardNormalizeAppName(std::wstring_view raw) {
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t' || raw.front() == L'"'))
        raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t' || raw.back() == L'"'))
        raw.remove_suffix(1);
    auto sep = raw.find_last_of(L"\\/");
    if (sep != std::wstring_view::npos) raw.remove_prefix(sep + 1);
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t c : raw)
        out.push_back(asciiLower(c));
    if (out.ends_with(L".exe")) out.resize(out.size() - 4);
    return out;
}

std::wstring clipboardMakeTextPreview(std::wstring_view text, size_t maxChars) {
    if (maxChars == 0 || text.empty()) return {};
    std::wstring out;
    out.reserve(std::min(text.size(), maxChars));
    auto appendEllipsisSafe = [&]() {
        while (!out.empty() && out.back() == L' ') {
            out.pop_back();
        }
        if (out.size() >= maxChars) {
            // Avoid leaving an orphaned high surrogate when replacing the trailing code unit with '…'.
            if (out.size() >= 2 && isLowSurrogate(static_cast<uint32_t>(out.back())) &&
                isHighSurrogate(static_cast<uint32_t>(out[out.size() - 2]))) {
                out.pop_back();
                out.pop_back();
            } else {
                out.pop_back();
            }
        }
        if (out.size() < maxChars) {
            out.push_back(L'…');
        }
    };
    bool lastSpace = true;
    size_t i = 0;
    while (i < text.size()) {
        const wchar_t c = text[i];
        const uint32_t u = static_cast<uint32_t>(c);
        if (c == L'\r' || c == L'\n' || c == L'\t' || c == L' ') {
            if (!lastSpace && out.size() < maxChars) {
                out.push_back(L' ');
                lastSpace = true;
            }
            ++i;
            continue;
        }
        if (u < 0x20u || u == 0x7Fu) {
            ++i;
            continue;
        }
        if (isHighSurrogate(u)) {
            if (i + 1 < text.size() && isLowSurrogate(static_cast<uint32_t>(text[i + 1]))) {
                if (out.size() + 2 > maxChars) {
                    appendEllipsisSafe();
                    break;
                }
                out.push_back(c);
                out.push_back(text[i + 1]);
                lastSpace = false;
                i += 2;
                continue;
            }
            // Lone high surrogate: replace safely with U+FFFD.
            if (out.size() + 1 > maxChars) {
                appendEllipsisSafe();
                break;
            }
            out.push_back(kReplacementChar);
            lastSpace = false;
            ++i;
            continue;
        }
        if (isLowSurrogate(u)) {
            // Lone low surrogate: replace safely with U+FFFD.
            if (out.size() + 1 > maxChars) {
                appendEllipsisSafe();
                break;
            }
            out.push_back(kReplacementChar);
            lastSpace = false;
            ++i;
            continue;
        }
        if (out.size() >= maxChars) {
            appendEllipsisSafe();
            break;
        }
        out.push_back(c);
        lastSpace = false;
        ++i;
    }
    while (!out.empty() && out.back() == L' ')
        out.pop_back();
    return out;
}

std::wstring clipboardMakeFilesPreview(const std::vector<std::wstring>& files) {
    if (files.empty()) return i18n::tr("island.clipboard.files.empty", L"空文件列表");
    std::wstring first = fileBaseName(files.front());
    if (first.empty()) first = files.front();
    if (files.size() == 1) return first;
    return i18n::trFormat("island.clipboard.files.multiple", L"{first} 等 {count} 个文件",
                          {{L"first", first}, {L"count", std::to_wstring(files.size())}});
}

std::wstring clipboardMakeImagePreview(uint32_t width, uint32_t height, uint64_t byteSize) {
    std::wstring out = i18n::tr("island.clipboard.kind.image", L"图片");
    if (width > 0 && height > 0) {
        out += L" " + std::to_wstring(width) + L"×" + std::to_wstring(height);
    }
    if (byteSize >= 1024ull * 1024ull) {
        uint64_t tenths = (byteSize * 10ull) / (1024ull * 1024ull);
        out += L" · " + std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + L" MB";
    } else if (byteSize >= 1024ull) {
        out += L" · " + std::to_wstring(byteSize / 1024ull) + L" KB";
    }
    return out;
}

std::wstring clipboardKindBadge(ClipboardKind kind) {
    switch (kind) {
    case ClipboardKind::text:
        return i18n::tr("island.clipboard.kind.text", L"文本");
    case ClipboardKind::image:
        return i18n::tr("island.clipboard.kind.image", L"图片");
    case ClipboardKind::files:
        return i18n::tr("island.clipboard.kind.files", L"文件");
    }
    return i18n::tr("island.clipboard.kind.text", L"文本");
}

bool clipboardContainsInsensitive(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                          [](wchar_t a, wchar_t b) { return asciiLower(a) == asciiLower(b); });
    return it != haystack.end();
}

bool clipboardMatchesQuery(const ClipboardEntry& entry, std::wstring_view query) {
    while (!query.empty() && (query.front() == L' ' || query.front() == L'\t'))
        query.remove_prefix(1);
    while (!query.empty() && (query.back() == L' ' || query.back() == L'\t'))
        query.remove_suffix(1);
    if (query.empty()) return true;
    if (clipboardContainsInsensitive(entry.preview, query)) return true;
    if (!entry.fullText.empty() && clipboardContainsInsensitive(entry.fullText, query)) return true;
    if (!entry.sourceApp.empty() && clipboardContainsInsensitive(entry.sourceApp, query)) return true;
    if (clipboardContainsInsensitive(clipboardKindBadge(entry.kind), query)) return true;
    for (const auto& file : entry.files) {
        if (clipboardContainsInsensitive(file, query)) return true;
    }
    return false;
}

bool clipboardLooksSensitive(std::wstring_view text) {
    while (!text.empty() &&
           (text.front() == L' ' || text.front() == L'\t' || text.front() == L'\r' || text.front() == L'\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           (text.back() == L' ' || text.back() == L'\t' || text.back() == L'\r' || text.back() == L'\n')) {
        text.remove_suffix(1);
    }
    if (text.empty()) return false;
    if (text.contains(L"-----BEGIN ") && text.contains(L"PRIVATE KEY-----")) {
        return true;
    }
    auto hasTokenPrefix = [&](std::wstring_view prefix, size_t minLen) {
        if (text.size() < minLen || !text.starts_with(prefix)) return false;
        for (wchar_t c : text) {
            if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') return false;
        }
        return true;
    };
    if (hasTokenPrefix(L"ghp_", 24) || hasTokenPrefix(L"github_pat_", 24) || hasTokenPrefix(L"sk-", 24) ||
        hasTokenPrefix(L"AKIA", 20) || hasTokenPrefix(L"xoxb-", 20) || hasTokenPrefix(L"xoxp-", 20)) {
        return true;
    }
    return false;
}

void ClipboardHistory::setPolicy(const ClipboardPolicy& next) {
    policy_ = next;
    policy_.historyLimit = ClipboardPolicy::clampHistoryLimit(policy_.historyLimit);
    if (policy_.maxPinned == 0) policy_.maxPinned = 50;
    if (policy_.maxTextChars < 256) policy_.maxTextChars = 256;
    if (policy_.maxFiles == 0) policy_.maxFiles = 64;
    enforceLimits();
}

bool ClipboardHistory::shouldIgnore(const ClipboardPrivacyFlags& flags) const {
    if (!policy_.enabled || policy_.paused) return true;
    if (policy_.ignoreSensitive) {
        if (flags.excludeFromMonitor) return true;
        if (flags.canIncludeInHistory.has_value() && !(*flags.canIncludeInHistory)) return true;
    }
    if (!flags.sourceProcess.empty() && !policy_.excludedApps.empty()) {
        std::wstring normSource = clipboardNormalizeAppName(flags.sourceProcess);
        if (!normSource.empty()) {
            for (const auto& excluded : policy_.excludedApps) {
                if (clipboardNormalizeAppName(excluded) == normSource) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::wstring ClipboardHistory::nextId() {
    return L"clip-" + std::to_wstring(nextSeq_++);
}

const ClipboardEntry* ClipboardHistory::recordText(std::wstring_view text, const ClipboardPrivacyFlags& privacy,
                                                   uint64_t timestampMs, std::wstring_view timeLabel) {
    if (shouldIgnore(privacy)) return nullptr;
    if (text.empty()) return nullptr;
    bool allSpace = std::all_of(text.begin(), text.end(),
                                [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; });
    if (allSpace) return nullptr;
    if (policy_.ignoreSensitive && clipboardLooksSensitive(text)) return nullptr;

    ClipboardEntry entry;
    entry.kind = ClipboardKind::text;
    entry.byteSize = static_cast<uint64_t>(text.size() * sizeof(wchar_t));
    bool truncated = false;
    entry.fullText = sanitizeWideText(text, policy_.maxTextChars, &truncated);
    entry.truncated = truncated;
    if (entry.fullText.empty()) return nullptr;
    entry.preview = clipboardMakeTextPreview(entry.fullText);
    if (entry.preview.empty()) return nullptr;
    entry.sourceApp = privacy.sourceProcess;
    entry.timestampMs = timestampMs;
    entry.timeLabel.assign(timeLabel);
    entry.fingerprint = clipboardFingerprintText(entry.fullText);
    return insertOrBump(std::move(entry));
}

const ClipboardEntry* ClipboardHistory::recordFiles(const std::vector<std::wstring>& files,
                                                    const ClipboardPrivacyFlags& privacy, uint64_t timestampMs,
                                                    std::wstring_view timeLabel) {
    if (shouldIgnore(privacy)) return nullptr;
    if (files.empty()) return nullptr;

    ClipboardEntry entry;
    entry.kind = ClipboardKind::files;
    const size_t limit = std::min(files.size(), policy_.maxFiles);
    entry.files.reserve(limit);
    uint64_t totalBytes = 0;
    for (size_t i = 0; i < limit; ++i) {
        if (!files[i].empty()) {
            entry.files.push_back(files[i]);
            totalBytes += static_cast<uint64_t>(files[i].size() * sizeof(wchar_t));
        }
    }
    if (entry.files.empty()) return nullptr;
    entry.truncated = files.size() > policy_.maxFiles;
    entry.byteSize = totalBytes;
    entry.preview = clipboardMakeFilesPreview(entry.files);
    entry.sourceApp = privacy.sourceProcess;
    entry.timestampMs = timestampMs;
    entry.timeLabel.assign(timeLabel);
    entry.fingerprint = clipboardFingerprintFiles(entry.files);
    return insertOrBump(std::move(entry));
}

const ClipboardEntry* ClipboardHistory::recordImage(uint32_t width, uint32_t height, uint64_t byteSize, uint32_t thumbW,
                                                    uint32_t thumbH,
                                                    std::shared_ptr<const std::vector<uint8_t>> thumbBgra,
                                                    std::shared_ptr<const std::vector<uint8_t>> dibBytes,
                                                    const ClipboardPrivacyFlags& privacy, uint64_t timestampMs,
                                                    std::wstring_view timeLabel) {
    if (shouldIgnore(privacy)) return nullptr;
    if (width == 0 && height == 0 && (!dibBytes || dibBytes->empty())) return nullptr;

    ClipboardEntry entry;
    entry.kind = ClipboardKind::image;
    entry.imageWidth = width;
    entry.imageHeight = height;
    entry.thumbnailWidth = thumbW;
    entry.thumbnailHeight = thumbH;
    entry.thumbnailBgra = std::move(thumbBgra);
    if (dibBytes && !dibBytes->empty() && dibBytes->size() <= policy_.maxImageBytes) {
        entry.dibBytes = std::move(dibBytes);
    } else if ((dibBytes && dibBytes->size() > policy_.maxImageBytes) ||
               (!dibBytes && byteSize > policy_.maxImageBytes)) {
        entry.truncated = true;
    }
    entry.byteSize = byteSize > 0 ? byteSize : (entry.dibBytes ? static_cast<uint64_t>(entry.dibBytes->size()) : 0ull);
    entry.preview = clipboardMakeImagePreview(width, height, entry.byteSize);
    entry.sourceApp = privacy.sourceProcess;
    entry.timestampMs = timestampMs;
    entry.timeLabel.assign(timeLabel);
    const uint8_t* fpData =
        entry.dibBytes && !entry.dibBytes->empty()
            ? entry.dibBytes->data()
            : (entry.thumbnailBgra && !entry.thumbnailBgra->empty() ? entry.thumbnailBgra->data() : nullptr);
    const size_t fpSize = entry.dibBytes && !entry.dibBytes->empty()
                              ? entry.dibBytes->size()
                              : (entry.thumbnailBgra ? entry.thumbnailBgra->size() : 0);
    entry.fingerprint = clipboardFingerprintImage(width, height, fpData, fpSize);
    return insertOrBump(std::move(entry));
}

const ClipboardEntry* ClipboardHistory::insertOrBump(ClipboardEntry entry) {
    // Deduplicate identical item (consecutive or existing).
    for (size_t i = 0; i < entries_.size(); ++i) {
        auto& existing = entries_[i];
        if (existing.kind == entry.kind && existing.fingerprint == entry.fingerprint) {
            bool same = false;
            if (entry.kind == ClipboardKind::text)
                same = (existing.fullText == entry.fullText);
            else if (entry.kind == ClipboardKind::files)
                same = (existing.files == entry.files);
            else
                same = (existing.imageWidth == entry.imageWidth && existing.imageHeight == entry.imageHeight);
            if (same) {
                existing.timestampMs = entry.timestampMs;
                if (!entry.timeLabel.empty()) existing.timeLabel = entry.timeLabel;
                if (!entry.sourceApp.empty()) existing.sourceApp = entry.sourceApp;
                if (entry.kind == ClipboardKind::image && !existing.dibBytes && entry.dibBytes) {
                    existing.dibBytes = entry.dibBytes;
                }
                if (entry.kind == ClipboardKind::image && !existing.thumbnailBgra && entry.thumbnailBgra) {
                    existing.thumbnailBgra = entry.thumbnailBgra;
                    existing.thumbnailWidth = entry.thumbnailWidth;
                    existing.thumbnailHeight = entry.thumbnailHeight;
                }
                if (!existing.pinned) {
                    // Move bumped unpinned item to the top of the unpinned section.
                    ClipboardEntry moved = std::move(existing);
                    entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(i));
                    size_t firstUnpinned = pinnedCount();
                    auto it =
                        entries_.insert(entries_.begin() + static_cast<ptrdiff_t>(firstUnpinned), std::move(moved));
                    return &(*it);
                }
                return &entries_[i];
            }
        }
    }

    entry.id = nextId();
    size_t firstUnpinned = pinnedCount();
    auto it = entries_.insert(entries_.begin() + static_cast<ptrdiff_t>(firstUnpinned), std::move(entry));
    std::wstring insertedId = it->id;
    enforceLimits();
    for (const auto& e : entries_) {
        if (e.id == insertedId) return &e;
    }
    return nullptr;
}

void ClipboardHistory::sortPinnedFirst() {
    std::stable_partition(entries_.begin(), entries_.end(), [](const ClipboardEntry& e) { return e.pinned; });
}

void ClipboardHistory::enforceLimits() {
    sortPinnedFirst();
    size_t pinned = pinnedCount();
    if (pinned > policy_.maxPinned) {
        entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(policy_.maxPinned),
                       entries_.begin() + static_cast<ptrdiff_t>(pinned));
        pinned = policy_.maxPinned;
    }
    size_t unpinned = entries_.size() - pinned;
    if (unpinned > policy_.historyLimit) {
        entries_.resize(pinned + policy_.historyLimit);
    }
}

bool ClipboardHistory::setPinned(std::wstring_view id, bool pinned) {
    auto it = std::find_if(entries_.begin(), entries_.end(), [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries_.end()) return false;
    if (it->pinned == pinned) return true;
    if (pinned && pinnedCount() >= policy_.maxPinned) {
        return false;
    }
    ClipboardEntry item = std::move(*it);
    entries_.erase(it);
    item.pinned = pinned;
    if (pinned) {
        entries_.insert(entries_.begin(), std::move(item));
    } else {
        size_t firstUnpinned = pinnedCount();
        entries_.insert(entries_.begin() + static_cast<ptrdiff_t>(firstUnpinned), std::move(item));
        enforceLimits();
    }
    return true;
}

bool ClipboardHistory::togglePin(std::wstring_view id) {
    auto it = std::find_if(entries_.begin(), entries_.end(), [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries_.end()) return false;
    return setPinned(id, !it->pinned);
}

bool ClipboardHistory::remove(std::wstring_view id) {
    auto it = std::find_if(entries_.begin(), entries_.end(), [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries_.end()) return false;
    entries_.erase(it);
    return true;
}

size_t ClipboardHistory::clearUnpinned() {
    size_t before = entries_.size();
    std::erase_if(entries_, [](const ClipboardEntry& e) { return !e.pinned; });
    return before - entries_.size();
}

void ClipboardHistory::clearAll() {
    entries_.clear();
}

std::vector<ClipboardEntry> ClipboardHistory::query(std::wstring_view keyword) const {
    std::vector<ClipboardEntry> result;
    result.reserve(entries_.size());
    for (const auto& entry : entries_) {
        if (clipboardMatchesQuery(entry, keyword)) {
            result.push_back(entry);
        }
    }
    return result;
}

std::optional<ClipboardEntry> ClipboardHistory::find(std::wstring_view id) const {
    for (const auto& entry : entries_) {
        if (entry.id == id) return entry;
    }
    return std::nullopt;
}

size_t ClipboardHistory::pinnedCount() const {
    return static_cast<size_t>(
        std::count_if(entries_.begin(), entries_.end(), [](const ClipboardEntry& e) { return e.pinned; }));
}

std::string ClipboardHistory::serializePinnedJson() const {
    std::string out = "{\"version\":1,\"pinned\":[";
    bool first = true;
    for (const auto& entry : entries_) {
        if (!entry.pinned) continue;
        if (!first) out.push_back(',');
        first = false;
        out += "{\"id\":";
        appendJsonString(out, entry.id);
        out += ",\"kind\":";
        const wchar_t* kindStr =
            entry.kind == ClipboardKind::files ? L"files" : (entry.kind == ClipboardKind::image ? L"image" : L"text");
        appendJsonString(out, kindStr);
        out += ",\"preview\":";
        appendJsonString(out, entry.preview);
        out += ",\"fullText\":";
        appendJsonString(out, entry.fullText);
        out += ",\"files\":[";
        for (size_t i = 0; i < entry.files.size(); ++i) {
            if (i > 0) out.push_back(',');
            appendJsonString(out, entry.files[i]);
        }
        out += "],\"sourceApp\":";
        appendJsonString(out, entry.sourceApp);
        out += ",\"timeLabel\":";
        appendJsonString(out, entry.timeLabel);
        out += ",\"imageWidth\":" + std::to_string(entry.imageWidth);
        out += ",\"imageHeight\":" + std::to_string(entry.imageHeight);
        out += ",\"byteSize\":" + std::to_string(entry.byteSize);
        out += ",\"timestampMs\":" + std::to_string(entry.timestampMs);
        out += ",\"truncated\":";
        out += (entry.truncated ? "true" : "false");
        out.push_back('}');
    }
    out += "]}";
    return out;
}

bool ClipboardHistory::loadPinnedJson(std::string_view utf8Json) {
    JsonCursor cur{utf8Json, 0};
    if (!cur.consume('{')) return false;
    std::vector<ClipboardEntry> loaded;
    bool foundPinned = false;
    if (!cur.consume('}')) {
        for (;;) {
            std::string key;
            if (!cur.parseString(key) || !cur.consume(':')) return false;
            if (key == "pinned") {
                foundPinned = true;
                if (!cur.consume('[')) return false;
                if (!cur.consume(']')) {
                    for (;;) {
                        if (!cur.consume('{')) return false;
                        ClipboardEntry entry;
                        entry.pinned = true;
                        if (!cur.consume('}')) {
                            for (;;) {
                                std::string fkey;
                                if (!cur.parseString(fkey) || !cur.consume(':')) return false;
                                if (fkey == "id") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    entry.id = utf8ToWide(v);
                                } else if (fkey == "kind") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    if (v == "files")
                                        entry.kind = ClipboardKind::files;
                                    else if (v == "image")
                                        entry.kind = ClipboardKind::image;
                                    else
                                        entry.kind = ClipboardKind::text;
                                } else if (fkey == "preview") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    entry.preview = utf8ToWide(v);
                                } else if (fkey == "fullText") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    entry.fullText = utf8ToWide(v);
                                } else if (fkey == "files") {
                                    if (!cur.consume('[')) return false;
                                    if (!cur.consume(']')) {
                                        for (;;) {
                                            std::string v;
                                            if (!cur.parseString(v)) return false;
                                            if (entry.files.size() < policy_.maxFiles) {
                                                entry.files.push_back(utf8ToWide(v));
                                            }
                                            if (cur.consume(']')) break;
                                            if (!cur.consume(',')) return false;
                                        }
                                    }
                                } else if (fkey == "sourceApp") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    entry.sourceApp = utf8ToWide(v);
                                } else if (fkey == "timeLabel") {
                                    std::string v;
                                    if (!cur.parseString(v)) return false;
                                    entry.timeLabel = utf8ToWide(v);
                                } else if (fkey == "imageWidth") {
                                    uint64_t v = 0;
                                    if (!cur.parseUint64(v)) return false;
                                    entry.imageWidth = static_cast<uint32_t>(v);
                                } else if (fkey == "imageHeight") {
                                    uint64_t v = 0;
                                    if (!cur.parseUint64(v)) return false;
                                    entry.imageHeight = static_cast<uint32_t>(v);
                                } else if (fkey == "byteSize") {
                                    uint64_t v = 0;
                                    if (!cur.parseUint64(v)) return false;
                                    entry.byteSize = v;
                                } else if (fkey == "timestampMs") {
                                    uint64_t v = 0;
                                    if (!cur.parseUint64(v)) return false;
                                    entry.timestampMs = v;
                                } else if (fkey == "truncated") {
                                    bool v = false;
                                    if (!cur.parseBool(v)) return false;
                                    entry.truncated = v;
                                } else {
                                    if (!cur.skipValue()) return false;
                                }
                                if (cur.consume('}')) break;
                                if (!cur.consume(',')) return false;
                            }
                        }
                        if (entry.id.empty()) entry.id = nextId();
                        if (entry.kind == ClipboardKind::text) {
                            bool truncated = false;
                            entry.fullText = sanitizeWideText(entry.fullText, policy_.maxTextChars, &truncated);
                            if (truncated) entry.truncated = true;
                            if (entry.preview.empty()) {
                                entry.preview = clipboardMakeTextPreview(entry.fullText);
                            } else {
                                entry.preview = sanitizeWideText(entry.preview, 140);
                            }
                            entry.fingerprint = clipboardFingerprintText(entry.fullText);
                        } else if (entry.kind == ClipboardKind::files) {
                            if (entry.preview.empty()) entry.preview = clipboardMakeFilesPreview(entry.files);
                            entry.fingerprint = clipboardFingerprintFiles(entry.files);
                        } else {
                            if (entry.preview.empty())
                                entry.preview =
                                    clipboardMakeImagePreview(entry.imageWidth, entry.imageHeight, entry.byteSize);
                            entry.fingerprint =
                                clipboardFingerprintImage(entry.imageWidth, entry.imageHeight, nullptr, 0);
                        }
                        if (!entry.preview.empty() && loaded.size() < policy_.maxPinned) {
                            loaded.push_back(std::move(entry));
                        }
                        if (cur.consume(']')) break;
                        if (!cur.consume(',')) return false;
                    }
                }
            } else {
                if (!cur.skipValue()) return false;
            }
            if (cur.consume('}')) break;
            if (!cur.consume(',')) return false;
        }
    }
    if (!foundPinned) return false;
    // Remove existing pinned items and prepend loaded pinned items.
    std::erase_if(entries_, [](const ClipboardEntry& e) { return e.pinned; });
    entries_.insert(entries_.begin(), std::make_move_iterator(loaded.begin()), std::make_move_iterator(loaded.end()));
    // Advance nextSeq_ past any loaded clip-<N> IDs so new IDs never collide.
    for (const auto& e : entries_) {
        if (e.id.starts_with(L"clip-")) {
            uint64_t num = 0;
            bool ok = true;
            for (size_t k = 5; k < e.id.size(); ++k) {
                if (e.id[k] < L'0' || e.id[k] > L'9') {
                    ok = false;
                    break;
                }
                num = num * 10 + static_cast<uint64_t>(e.id[k] - L'0');
            }
            if (ok && num >= nextSeq_) nextSeq_ = num + 1;
        }
    }
    enforceLimits();
    return true;
}

namespace {
constexpr uint32_t kBlobMagic = 0x42434944u; // "DICB"
constexpr uint32_t kBlobVersion = 1u;
constexpr uint32_t kMaxThumbBytes = 1024u * 1024u; // 1 MiB safety cap for thumbnails

struct PinnedBlobHeader {
    uint32_t magic = kBlobMagic;
    uint32_t version = kBlobVersion;
    uint32_t thumbWidth = 0;
    uint32_t thumbHeight = 0;
    uint32_t thumbBytes = 0;
    uint32_t dibBytes = 0;
};

std::wstring sanitizeBlobFilename(std::wstring_view id) {
    if (id.empty()) return {};
    std::wstring out;
    out.reserve(id.size() + 4);
    for (wchar_t ch : id) {
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') || ch == L'-' ||
            ch == L'_') {
            out.push_back(ch);
        } else {
            out.push_back(L'_');
        }
    }
    if (out.empty() || out.size() > 64) return {};
    out += L".bin";
    return out;
}
} // namespace

bool ClipboardHistory::savePinnedImageBlobs(const std::filesystem::path& blobDir) const {
    if (blobDir.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code ec;

    std::set<std::wstring> activeFiles;
    bool ok = true;
    for (const auto& entry : entries_) {
        if (!entry.pinned || entry.kind != ClipboardKind::image) continue;
        if (!entry.dibBytes || entry.dibBytes->empty() || entry.dibBytes->size() > policy_.maxImageBytes) continue;
        const std::wstring name = sanitizeBlobFilename(entry.id);
        if (name.empty()) continue;

        if (!fs::exists(blobDir, ec)) {
            ec.clear();
            fs::create_directories(blobDir, ec);
            if (ec) return false;
        }

        const fs::path finalPath = blobDir / name;
        const fs::path tmpPath = blobDir / (name + L".tmp");

        PinnedBlobHeader hdr{};
        hdr.thumbWidth = entry.thumbnailWidth;
        hdr.thumbHeight = entry.thumbnailHeight;
        const bool hasValidThumb = entry.thumbnailBgra && !entry.thumbnailBgra->empty() &&
                                   entry.thumbnailBgra->size() <= kMaxThumbBytes && entry.thumbnailWidth > 0 &&
                                   entry.thumbnailHeight > 0;
        hdr.thumbBytes = hasValidThumb ? static_cast<uint32_t>(entry.thumbnailBgra->size()) : 0u;
        hdr.dibBytes = static_cast<uint32_t>(entry.dibBytes->size());

        bool wrote = false;
        {
            std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
                if (hdr.thumbBytes > 0) {
                    ofs.write(reinterpret_cast<const char*>(entry.thumbnailBgra->data()),
                              static_cast<std::streamsize>(hdr.thumbBytes));
                }
                ofs.write(reinterpret_cast<const char*>(entry.dibBytes->data()),
                          static_cast<std::streamsize>(hdr.dibBytes));
                ofs.flush();
                wrote = ofs.good();
            }
        }
        if (wrote) {
            ec.clear();
            fs::rename(tmpPath, finalPath, ec);
            if (ec) {
                std::error_code rmEc;
                fs::remove(finalPath, rmEc);
                ec.clear();
                fs::rename(tmpPath, finalPath, ec);
            }
            if (!ec) {
                activeFiles.insert(name);
            } else {
                std::error_code rmEc;
                fs::remove(tmpPath, rmEc);
                ok = false;
            }
        } else {
            std::error_code rmEc;
            fs::remove(tmpPath, rmEc);
            ok = false;
        }
    }

    // Clean up orphaned sidecar files when pinned images are unpinned, deleted, or cleared.
    ec.clear();
    if (fs::is_directory(blobDir, ec) && !ec) {
        std::vector<fs::path> stale;
        for (const auto& dirEntry : fs::directory_iterator(blobDir, ec)) {
            if (ec) break;
            std::error_code fEc;
            if (!dirEntry.is_regular_file(fEc) || fEc) continue;
            const std::wstring fn = dirEntry.path().filename().wstring();
            if (fn.ends_with(L".bin") && !activeFiles.contains(fn)) {
                stale.push_back(dirEntry.path());
            } else if (fn.ends_with(L".tmp")) {
                stale.push_back(dirEntry.path());
            }
        }
        for (const auto& p : stale) {
            std::error_code rmEc;
            fs::remove(p, rmEc);
        }
    }
    return ok;
}

void ClipboardHistory::loadPinnedImageBlobs(const std::filesystem::path& blobDir) {
    if (blobDir.empty()) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(blobDir, ec) || ec) return;

    for (auto& entry : entries_) {
        if (!entry.pinned || entry.kind != ClipboardKind::image) continue;
        const std::wstring name = sanitizeBlobFilename(entry.id);
        if (name.empty()) continue;
        const fs::path blobPath = blobDir / name;
        ec.clear();
        if (!fs::is_regular_file(blobPath, ec) || ec) continue;
        const auto fileSize = fs::file_size(blobPath, ec);
        if (ec || fileSize < sizeof(PinnedBlobHeader)) continue;

        std::ifstream ifs(blobPath, std::ios::binary);
        if (!ifs) continue;
        PinnedBlobHeader hdr{};
        if (!ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) continue;
        if (hdr.magic != kBlobMagic || hdr.version != kBlobVersion) continue;
        if (hdr.dibBytes == 0 || hdr.dibBytes > policy_.maxImageBytes) continue;
        if (hdr.thumbBytes > kMaxThumbBytes) continue;
        const uint64_t expectedSize = static_cast<uint64_t>(sizeof(PinnedBlobHeader)) + hdr.thumbBytes + hdr.dibBytes;
        if (expectedSize != static_cast<uint64_t>(fileSize)) continue;

        std::shared_ptr<std::vector<uint8_t>> thumb;
        if (hdr.thumbBytes > 0) {
            thumb = std::make_shared<std::vector<uint8_t>>(hdr.thumbBytes);
            if (!ifs.read(reinterpret_cast<char*>(thumb->data()), static_cast<std::streamsize>(hdr.thumbBytes))) {
                continue;
            }
        }
        auto dib = std::make_shared<std::vector<uint8_t>>(hdr.dibBytes);
        if (!ifs.read(reinterpret_cast<char*>(dib->data()), static_cast<std::streamsize>(hdr.dibBytes))) {
            continue;
        }

        entry.dibBytes = std::move(dib);
        if (thumb && hdr.thumbWidth > 0 && hdr.thumbHeight > 0 &&
            thumb->size() >= static_cast<size_t>(hdr.thumbWidth) * hdr.thumbHeight * 4u) {
            entry.thumbnailWidth = hdr.thumbWidth;
            entry.thumbnailHeight = hdr.thumbHeight;
            entry.thumbnailBgra = std::move(thumb);
        }
        entry.fingerprint = clipboardFingerprintImage(entry.imageWidth, entry.imageHeight, entry.dibBytes->data(),
                                                      entry.dibBytes->size());
    }
}

} // namespace island
