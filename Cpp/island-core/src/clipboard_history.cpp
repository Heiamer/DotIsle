#include "clipboard_history.h"
#include "clipboard_history_core.h"
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <set>

namespace island {

namespace {

Text toLowerAscii(View input) {
    Text out(input);
    for (auto& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

bool isWhitespaceOnly(View text) {
    for (wchar_t ch : text) {
        if (!std::iswspace(ch)) return false;
    }
    return true;
}

std::string wideToUtf8(View input) {
    if (input.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

Text utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) return {};
    Text out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return out;
}

struct ClipDropFilesHeader {
    DWORD pFiles;
    POINT pt;
    BOOL fNC;
    BOOL fWide;
};
static_assert(sizeof(ClipDropFilesHeader) == 20);

HGLOBAL buildClipboardHDrop(const std::vector<Text>& paths) {
    size_t totalChars = 1;
    for (const auto& p : paths) {
        totalChars += p.size() + 1;
    }
    const size_t totalBytes = sizeof(ClipDropFilesHeader) + totalChars * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hMem) return nullptr;
    auto* df = static_cast<ClipDropFilesHeader*>(GlobalLock(hMem));
    if (!df) {
        GlobalFree(hMem);
        return nullptr;
    }
    df->pFiles = sizeof(ClipDropFilesHeader);
    df->fWide = TRUE;
    auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(ClipDropFilesHeader));
    for (const auto& p : paths) {
        std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = L'\0';
    GlobalUnlock(hMem);
    return hMem;
}

bool writeBinaryFileAtomic(const Path& target, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
        if (ec) return false;
    }
    Path tmp = target;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

bool readBinaryFileBounded(const Path& path, size_t maxBytes, std::vector<uint8_t>& out) {
    out.clear();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz > maxBytes) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    out.resize(static_cast<size_t>(sz));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    return in.good() || static_cast<size_t>(in.gcount()) == static_cast<size_t>(sz);
}

} // namespace

int64_t ClipboardHistory::nowEpoch() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

unsigned ClipboardHistory::clampMaxItems(double raw) {
    if (!std::isfinite(raw)) return kDefaultMaxItems;
    return static_cast<unsigned>(std::clamp(std::round(raw), static_cast<double>(kMinItems), static_cast<double>(kMaxItems)));
}

unsigned ClipboardHistory::clampMaxItemBytes(double raw) {
    if (!std::isfinite(raw)) return kDefaultMaxItemBytes;
    return static_cast<unsigned>(std::clamp(std::round(raw), static_cast<double>(kMinItemBytes), static_cast<double>(kMaxItemBytes)));
}

bool ClipboardHistory::isExcludedFormatName(View formatName) {
    if (formatName.empty()) return false;
    Text lower = toLowerAscii(formatName);
    static const std::set<Text> kPrivacyFormats{
        L"excludeclipboardcontentfrommonitorprocessing",
        L"canincludeinclipboardhistory",
        L"canuploadclipboardtocloud",
        L"clipboard viewer ignore",
        L"clipboard viewer ignore format",
        L"org.nspasteboard.concealedtype",
        L"org.nspasteboard.transienttype",
        L"org.nspasteboard.autogeneratedtype",
        L"keepassclipboard",
    };
    return kPrivacyFormats.contains(lower);
}

bool ClipboardHistory::isCurrentClipboardSensitive() {
    UINT fmt = 0;
    wchar_t nameBuf[256]{};
    while ((fmt = EnumClipboardFormats(fmt)) != 0) {
        if (fmt < 0xC000) continue; // Registered format names live in 0xC000..0xFFFF
        int len = GetClipboardFormatNameW(fmt, nameBuf, ARRAYSIZE(nameBuf));
        if (len <= 0) continue;
        View name(nameBuf, static_cast<size_t>(len));
        if (!isExcludedFormatName(name)) continue;

        Text lower = toLowerAscii(name);
        if (lower == L"canincludeinclipboardhistory" || lower == L"canuploadclipboardtocloud") {
            HANDLE hData = GetClipboardData(fmt);
            // fail-closed：若存在该隐私标记格式但无法读取其值，默认视为敏感内容并跳过
            DWORD allowValue = 0;
            if (hData) {
                const auto* flagPtr = static_cast<const DWORD*>(GlobalLock(hData));
                if (flagPtr) {
                    if (GlobalSize(hData) >= sizeof(DWORD)) {
                        allowValue = *flagPtr;
                    }
                    GlobalUnlock(hData);
                }
            }
            if (allowValue == 0) return true;
            continue;
        }
        // Any other privacy/password-manager format excludes the clipboard item unconditionally.
        return true;
    }
    return false;
}

Text ClipboardHistory::queryCurrentClipboardOwnerProcess() {
    HWND clipOwner = GetClipboardOwner();
    if (!clipOwner) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(clipOwner, &pid);
    if (pid == 0) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t imgBuf[1024]{};
    DWORD len = ARRAYSIZE(imgBuf);
    Text result;
    if (QueryFullProcessImageNameW(hProc, 0, imgBuf, &len) && len > 0) {
        std::string norm = clipboard_core::normalizeProcessName(wideToUtf8(View(imgBuf, len)));
        result = utf8ToWide(norm);
    }
    CloseHandle(hProc);
    return result;
}

bool ClipboardHistory::isProcessIgnored(View processNameOrPath) const {
    if (processNameOrPath.empty()) return false;
    return clipboard_core::isProcessBlacklisted(wideToUtf8(processNameOrPath), customIgnoredProcessesUtf8, true);
}

Text ClipboardHistory::buildPreview(View text) {
    Text out;
    out.reserve(std::min<size_t>(text.size(), 96));
    bool prevSpace = false;
    for (wchar_t ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (!prevSpace && !out.empty()) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else if (ch >= 0x20) {
            out.push_back(ch);
            prevSpace = (ch == L' ');
        }
        if (out.size() >= 84) {
            out.append(L"…");
            break;
        }
    }
    return out;
}

Text ClipboardHistory::buildFilesPreview(const std::vector<Text>& files) {
    if (files.empty()) return L"文件列表";
    Text firstName = Path(files.front()).filename().wstring();
    if (firstName.empty()) firstName = files.front();
    if (files.size() == 1) {
        return buildPreview(L"[文件] " + firstName);
    }
    return buildPreview(L"[" + std::to_wstring(files.size()) + L" 个文件] " + firstName);
}

void ClipboardHistory::load(const Path& directory,
                            unsigned maxItems,
                            unsigned maxItemBytes,
                            bool excludeSensitive,
                            const std::vector<Text>& ignoredProcesses,
                            bool autoPaste) {
    maxEntries = clampMaxItems(maxItems);
    maxBytes = clampMaxItemBytes(maxItemBytes);
    excludeSensitiveFormats = excludeSensitive;
    autoPasteFlag = autoPaste;
    customIgnoredProcessesUtf8.clear();
    for (const auto& p : ignoredProcesses) {
        if (customIgnoredProcessesUtf8.size() >= clipboard_core::kMaxIgnoredProcesses) break;
        std::string norm = clipboard_core::normalizeProcessName(wideToUtf8(p));
        if (!norm.empty()) customIgnoredProcessesUtf8.push_back(std::move(norm));
    }
    entries.clear();
    storeError.clear();
    storagePath = directory.empty() ? Path{} : (directory / L"clipboard_history.json");
    imageCacheDir = directory.empty() ? Path{} : (directory / L"clipboard_images");
    if (storagePath.empty() || !std::filesystem::exists(storagePath)) {
        return;
    }
    try {
        auto parsed = Array::Parse(readJson(storagePath));
        require(parsed.Size() <= 512, L"剪贴板历史记录过多");
        std::set<Text> seenIds;
        std::set<Text> seenFingerprints;
        for (auto item : parsed) {
            auto obj = item.GetObject();
            Text id = field(obj, L"id");
            require(!id.empty() && validId(id) && seenIds.insert(id).second, L"剪贴板记录 ID 无效");

            Text kind = field(obj, L"kind", L"text");
            auto parsedKind = clipboard_core::parseClipboardKind(wideToUtf8(kind));
            const auto kindEnum = parsedKind.value_or(clipboard_core::ClipboardKind::Text);
            kind = utf8ToWide(clipboard_core::kindToString(kindEnum));

            ClipboardEntry entry;
            entry.id = id;
            entry.kind = kind;
            entry.sourceApp = field(obj, L"sourceApp");
            entry.imagePath = clipboard_core::sanitizeClipboardImagePathWide(field(obj, L"imagePath"));
            entry.pinned = obj.GetNamedBoolean(L"pinned", false);
            entry.truncated = obj.GetNamedBoolean(L"truncated", false);
            entry.copiedAtEpoch = static_cast<int64_t>(std::max(0.0, obj.GetNamedNumber(L"copiedAt", 0.0)));

            if (kindEnum == clipboard_core::ClipboardKind::Image) {
                entry.imageHash = field(obj, L"imageHash");
                entry.imageWidth = static_cast<unsigned>(std::max(0.0, obj.GetNamedNumber(L"imageWidth", 0.0)));
                entry.imageHeight = static_cast<unsigned>(std::max(0.0, obj.GetNamedNumber(L"imageHeight", 0.0)));
                entry.byteLength = static_cast<size_t>(std::max(0.0, obj.GetNamedNumber(L"byteLength", 0.0)));
                entry.preview = field(obj, L"preview");
                if (entry.preview.empty()) {
                    entry.preview = L"[图片] " + std::to_wstring(entry.imageWidth) + L"×" + std::to_wstring(entry.imageHeight);
                }
                if (entry.imageHash.empty() || entry.imagePath.empty()) continue;
                if (!seenFingerprints.insert(L"img:" + entry.imageHash).second) continue;
            } else if (kindEnum == clipboard_core::ClipboardKind::Files) {
                std::vector<std::string> rawUtf8;
                if (auto fv = obj.TryLookup(L"files"); fv && fv.ValueType() == JsonValueType::Array) {
                    for (const auto& fitem : fv.GetArray()) {
                        if (fitem.ValueType() == JsonValueType::String) {
                            rawUtf8.push_back(wideToUtf8(Text(fitem.GetString())));
                        }
                    }
                }
                auto cleaned = clipboard_core::sanitizeFileList(rawUtf8);
                if (cleaned.empty()) continue;
                const Text fp = L"files:" + utf8ToWide(clipboard_core::computeFilesFingerprint(cleaned));
                if (!seenFingerprints.insert(fp).second) continue;
                entry.files.reserve(cleaned.size());
                size_t totalBytes = 0;
                for (const auto& cf : cleaned) {
                    Text w = utf8ToWide(cf);
                    totalBytes += w.size() * sizeof(wchar_t);
                    entry.files.push_back(std::move(w));
                }
                entry.byteLength = totalBytes;
                entry.preview = buildFilesPreview(entry.files);
            } else {
                Text text = field(obj, L"text");
                if (text.empty() || isWhitespaceOnly(text)) continue;
                if (!seenFingerprints.insert(L"txt:" + text).second) continue;

                const size_t maxWchars = std::max<size_t>(1, maxBytes / sizeof(wchar_t));
                if (text.size() > maxWchars) {
                    text.resize(maxWchars);
                    entry.truncated = true;
                }
                entry.text = std::move(text);
                entry.preview = buildPreview(entry.text);
                entry.byteLength = entry.text.size() * sizeof(wchar_t);
            }
            entries.push_back(std::move(entry));
        }
        enforceLimit();
    } catch (...) {
        entries.clear();
        storeError = L"clipboard_history.json 读取失败，原文件已保留";
    }
}

void ClipboardHistory::configure(unsigned maxItems,
                                 unsigned maxItemBytes,
                                 bool excludeSensitive,
                                 const std::vector<Text>& ignoredProcesses,
                                 bool autoPaste) {
    maxEntries = clampMaxItems(maxItems);
    maxBytes = clampMaxItemBytes(maxItemBytes);
    excludeSensitiveFormats = excludeSensitive;
    autoPasteFlag = autoPaste;
    customIgnoredProcessesUtf8.clear();
    for (const auto& p : ignoredProcesses) {
        if (customIgnoredProcessesUtf8.size() >= clipboard_core::kMaxIgnoredProcesses) break;
        std::string norm = clipboard_core::normalizeProcessName(wideToUtf8(p));
        if (!norm.empty()) customIgnoredProcessesUtf8.push_back(std::move(norm));
    }
    const size_t prevCount = entries.size();
    enforceLimit();
    if (entries.size() != prevCount && storeError.empty()) {
        try { persist(); } catch (...) {}
    }
}

ClipboardCaptureResult ClipboardHistory::recordText(View rawText, bool sensitiveHint, View sourceApp) {
    if (!storeError.empty()) {
        return {false, false, false, {}, L"text", storeError};
    }
    if (excludeSensitiveFormats && (sensitiveHint || isProcessIgnored(sourceApp))) {
        ++privacySkipped;
        return {false, true, false, {}, L"text", L"已忽略隐私或密码管理器剪贴板内容"};
    }
    if (rawText.empty() || isWhitespaceOnly(rawText)) {
        return {false, false, false, {}, L"text", L"忽略空白剪贴板内容"};
    }

    const size_t maxWchars = std::max<size_t>(1, maxBytes / sizeof(wchar_t));
    Text content;
    bool truncated = false;
    if (rawText.size() > maxWchars) {
        content.assign(rawText.substr(0, maxWchars));
        truncated = true;
    } else {
        content.assign(rawText);
    }

    const Text normSource = sourceApp.empty() ? Text{} : utf8ToWide(clipboard_core::normalizeProcessName(wideToUtf8(sourceApp)));

    // Deduplicate: promote existing identical entry to top (or top of pinned group)
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->kind == L"text" && it->text == content) {
            ClipboardEntry existing = std::move(*it);
            entries.erase(it);
            existing.copiedAtEpoch = nowEpoch();
            existing.truncated = existing.truncated || truncated;
            if (!normSource.empty()) existing.sourceApp = normSource;
            Text id = existing.id;
            if (existing.pinned) {
                entries.insert(entries.begin(), std::move(existing));
            } else {
                auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
                entries.insert(insertPos, std::move(existing));
            }
            persist();
            return {true, false, true, id, L"text", {}};
        }
    }

    ClipboardEntry entry;
    entry.id = uniqueId(L"cb-");
    entry.kind = L"text";
    entry.text = std::move(content);
    entry.preview = buildPreview(entry.text);
    entry.sourceApp = normSource;
    entry.pinned = false;
    entry.truncated = truncated;
    entry.byteLength = entry.text.size() * sizeof(wchar_t);
    entry.copiedAtEpoch = nowEpoch();

    auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    entries.insert(insertPos, entry);
    enforceLimit();
    persist();
    return {true, false, false, entry.id, L"text", {}};
}

ClipboardCaptureResult ClipboardHistory::recordImage(const uint8_t* dibData, size_t dibSize, View sourceApp, bool sensitiveHint) {
    if (!storeError.empty()) {
        return {false, false, false, {}, L"image", storeError};
    }
    if (excludeSensitiveFormats && (sensitiveHint || isProcessIgnored(sourceApp))) {
        ++privacySkipped;
        return {false, true, false, {}, L"image", L"已忽略隐私或密码管理器剪贴板图片"};
    }
    std::vector<uint8_t> bmpBytes;
    clipboard_core::DibInfo info{};
    if (!clipboard_core::buildBmpFromDib(dibData, dibSize, bmpBytes, &info)) {
        return {false, false, false, {}, L"image", utf8ToWide(info.error.empty() ? "无效的剪贴板图片数据" : info.error)};
    }

    const Text hashW = utf8ToWide(info.hash);
    const Text normSource = sourceApp.empty() ? Text{} : utf8ToWide(clipboard_core::normalizeProcessName(wideToUtf8(sourceApp)));

    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->kind == L"image" && it->imageHash == hashW) {
            ClipboardEntry existing = std::move(*it);
            entries.erase(it);
            existing.copiedAtEpoch = nowEpoch();
            if (!normSource.empty()) existing.sourceApp = normSource;
            Text id = existing.id;
            if (existing.pinned) {
                entries.insert(entries.begin(), std::move(existing));
            } else {
                auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
                entries.insert(insertPos, std::move(existing));
            }
            persist();
            return {true, false, true, id, L"image", {}};
        }
    }

    Text savedPath;
    if (!imageCacheDir.empty()) {
        const Text fileName = L"cbimg-" + hashW + L".bmp";
        Path imgFile = imageCacheDir / fileName;
        if (!writeBinaryFileAtomic(imgFile, bmpBytes)) {
            return {false, false, false, {}, L"image", L"无法写入剪贴板图片缓存"};
        }
        savedPath = clipboard_core::sanitizeClipboardImagePathWide(L"clipboard_images/" + fileName);
    }

    ClipboardEntry entry;
    entry.id = uniqueId(L"cb-");
    entry.kind = L"image";
    entry.imagePath = std::move(savedPath);
    entry.imageHash = hashW;
    entry.imageWidth = info.width;
    entry.imageHeight = info.height;
    entry.preview = L"[图片] " + std::to_wstring(info.width) + L"×" + std::to_wstring(info.height);
    entry.sourceApp = normSource;
    entry.pinned = false;
    entry.truncated = false;
    entry.byteLength = bmpBytes.size();
    entry.copiedAtEpoch = nowEpoch();

    auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    entries.insert(insertPos, entry);
    enforceLimit();
    enforceImageCacheQuota();
    persist();
    return {true, false, false, entry.id, L"image", {}};
}

ClipboardCaptureResult ClipboardHistory::recordFiles(const std::vector<Text>& rawPaths, View sourceApp, bool sensitiveHint) {
    if (!storeError.empty()) {
        return {false, false, false, {}, L"files", storeError};
    }
    if (excludeSensitiveFormats && (sensitiveHint || isProcessIgnored(sourceApp))) {
        ++privacySkipped;
        return {false, true, false, {}, L"files", L"已忽略隐私或密码管理器剪贴板文件"};
    }
    std::vector<std::string> utf8Raw;
    utf8Raw.reserve(rawPaths.size());
    for (const auto& p : rawPaths) {
        utf8Raw.push_back(wideToUtf8(p));
    }
    auto cleanedUtf8 = clipboard_core::sanitizeFileList(utf8Raw);
    if (cleanedUtf8.empty()) {
        return {false, false, false, {}, L"files", L"剪贴板不包含有效文件路径"};
    }
    const std::string fpUtf8 = clipboard_core::computeFilesFingerprint(cleanedUtf8);
    std::vector<Text> cleanedWide;
    cleanedWide.reserve(cleanedUtf8.size());
    size_t totalBytes = 0;
    for (const auto& s : cleanedUtf8) {
        Text w = utf8ToWide(s);
        totalBytes += w.size() * sizeof(wchar_t);
        cleanedWide.push_back(std::move(w));
    }
    const Text normSource = sourceApp.empty() ? Text{} : utf8ToWide(clipboard_core::normalizeProcessName(wideToUtf8(sourceApp)));

    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->kind == L"files") {
            std::vector<std::string> existingUtf8;
            existingUtf8.reserve(it->files.size());
            for (const auto& ef : it->files) existingUtf8.push_back(wideToUtf8(ef));
            if (clipboard_core::computeFilesFingerprint(existingUtf8) == fpUtf8) {
                ClipboardEntry existing = std::move(*it);
                entries.erase(it);
                existing.copiedAtEpoch = nowEpoch();
                if (!normSource.empty()) existing.sourceApp = normSource;
                Text id = existing.id;
                if (existing.pinned) {
                    entries.insert(entries.begin(), std::move(existing));
                } else {
                    auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
                    entries.insert(insertPos, std::move(existing));
                }
                persist();
                return {true, false, true, id, L"files", {}};
            }
        }
    }

    ClipboardEntry entry;
    entry.id = uniqueId(L"cb-");
    entry.kind = L"files";
    entry.files = std::move(cleanedWide);
    entry.preview = buildFilesPreview(entry.files);
    entry.sourceApp = normSource;
    entry.pinned = false;
    entry.truncated = false;
    entry.byteLength = totalBytes;
    entry.copiedAtEpoch = nowEpoch();

    auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    entries.insert(insertPos, entry);
    enforceLimit();
    persist();
    return {true, false, false, entry.id, L"files", {}};
}

ClipboardCaptureResult ClipboardHistory::captureFromSystemClipboard(HWND owner) {
    struct ScopedClipboard {
        bool open = false;
        explicit ScopedClipboard(HWND hwnd) {
            for (int i = 0; i < 3 && !open; ++i) {
                open = OpenClipboard(hwnd) != FALSE;
                if (!open) Sleep(10);
            }
        }
        ~ScopedClipboard() { if (open) CloseClipboard(); }
    };
    struct ScopedGlobalLock {
        HANDLE h = nullptr;
        const void* ptr = nullptr;
        explicit ScopedGlobalLock(HANDLE handle) : h(handle) {
            if (h) ptr = GlobalLock(h);
        }
        ~ScopedGlobalLock() { if (h && ptr) GlobalUnlock(h); }
    };

    const Text ownerProcess = queryCurrentClipboardOwnerProcess();
    if (excludeSensitiveFormats && isProcessIgnored(ownerProcess)) {
        ++privacySkipped;
        return {false, true, false, {}, {}, L"已拦截黑名单来源进程的剪贴板内容"};
    }

    bool sensitive = false;
    Text capturedText;
    std::vector<Text> capturedFiles;
    std::vector<uint8_t> capturedDib;
    {
        ScopedClipboard clip(owner);
        if (!clip.open) {
            return {false, false, false, {}, {}, L"无法打开系统剪贴板"};
        }
        sensitive = excludeSensitiveFormats && isCurrentClipboardSensitive();
        if (!sensitive) {
            if (IsClipboardFormatAvailable(CF_HDROP)) {
                HANDLE hData = GetClipboardData(CF_HDROP);
                auto hDrop = static_cast<HDROP>(hData);
                if (hDrop) {
                    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
                    const UINT capped = std::min<UINT>(count, static_cast<UINT>(clipboard_core::kMaxClipboardFiles));
                    for (UINT i = 0; i < capped; ++i) {
                        const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                        if (len == 0 || len > 32000) continue;
                        Text buf(len + 1, L'\0');
                        if (DragQueryFileW(hDrop, i, buf.data(), len + 1) > 0) {
                            buf.resize(len);
                            capturedFiles.push_back(std::move(buf));
                        }
                    }
                }
            }
            if (capturedFiles.empty() && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                ScopedGlobalLock locked(hData);
                if (locked.ptr) {
                    const auto* wptr = static_cast<const wchar_t*>(locked.ptr);
                    const size_t maxScan = (GlobalSize(hData) / sizeof(wchar_t));
                    size_t len = 0;
                    const size_t cap = std::min<size_t>(maxScan, static_cast<size_t>(maxBytes / sizeof(wchar_t)) + 16);
                    while (len < cap && wptr[len] != L'\0') ++len;
                    capturedText.assign(wptr, len);
                }
            }
            if (capturedFiles.empty() && capturedText.empty()) {
                UINT dibFmt = 0;
                if (IsClipboardFormatAvailable(CF_DIBV5)) dibFmt = CF_DIBV5;
                else if (IsClipboardFormatAvailable(CF_DIB)) dibFmt = CF_DIB;
                if (dibFmt != 0) {
                    HANDLE hData = GetClipboardData(dibFmt);
                    ScopedGlobalLock locked(hData);
                    if (locked.ptr) {
                        const size_t sz = GlobalSize(hData);
                        if (sz >= 40u && sz <= clipboard_core::kMaxSingleImageBytes) {
                            const auto* bytes = static_cast<const uint8_t*>(locked.ptr);
                            capturedDib.assign(bytes, bytes + sz);
                        }
                    }
                }
            }
        }
    }

    if (sensitive) {
        ++privacySkipped;
        return {false, true, false, {}, {}, L"已拦截敏感剪贴板内容"};
    }

    const ULONGLONG now = GetTickCount64();
    if (!capturedFiles.empty()) {
        std::vector<std::string> utf8Files;
        for (const auto& f : capturedFiles) utf8Files.push_back(wideToUtf8(f));
        const Text fp = L"files:" + utf8ToWide(clipboard_core::computeFilesFingerprint(clipboard_core::sanitizeFileList(utf8Files)));
        if (!lastSelfWrittenFingerprint.empty() && now - lastSelfWrittenAt < 1500 && fp == lastSelfWrittenFingerprint) {
            return {false, false, true, {}, L"files", L"已忽略自身回写事件"};
        }
        return recordFiles(capturedFiles, ownerProcess, false);
    }
    if (!capturedText.empty()) {
        const Text fp = L"txt:" + capturedText;
        if (!lastSelfWrittenFingerprint.empty() && now - lastSelfWrittenAt < 1500 && fp == lastSelfWrittenFingerprint) {
            return {false, false, true, {}, L"text", L"已忽略自身回写事件"};
        }
        return recordText(capturedText, false, ownerProcess);
    }
    if (!capturedDib.empty()) {
        const auto info = clipboard_core::parseDibBuffer(capturedDib.data(), capturedDib.size());
        if (info.valid) {
            const Text fp = L"img:" + utf8ToWide(info.hash);
            if (!lastSelfWrittenFingerprint.empty() && now - lastSelfWrittenAt < 1500 && fp == lastSelfWrittenFingerprint) {
                return {false, false, true, {}, L"image", L"已忽略自身回写事件"};
            }
        }
        return recordImage(capturedDib.data(), capturedDib.size(), ownerProcess, false);
    }
    return {false, false, false, {}, {}, L"剪贴板不包含受支持的文本、图片或文件"};
}

bool ClipboardHistory::copyBackToSystemClipboard(View id, HWND owner) {
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end()) return false;

    UINT format = CF_UNICODETEXT;
    HGLOBAL hMem = nullptr;
    Text selfFingerprint;

    if (it->kind == L"files") {
        if (it->files.empty()) return false;
        hMem = buildClipboardHDrop(it->files);
        if (!hMem) return false;
        format = CF_HDROP;
        std::vector<std::string> utf8Files;
        for (const auto& f : it->files) utf8Files.push_back(wideToUtf8(f));
        selfFingerprint = L"files:" + utf8ToWide(clipboard_core::computeFilesFingerprint(utf8Files));
    } else if (it->kind == L"image") {
        const Text safeRel = clipboard_core::sanitizeClipboardImagePathWide(it->imagePath);
        if (safeRel.empty() || storagePath.empty()) return false;
        const Path resolvedImg = storagePath.parent_path() / Path(safeRel);
        std::vector<uint8_t> bmpBytes;
        std::vector<uint8_t> dibBytes;
        if (!readBinaryFileBounded(resolvedImg, clipboard_core::kMaxSingleImageBytes + 14u, bmpBytes) ||
            !clipboard_core::extractDibFromBmp(bmpBytes.data(), bmpBytes.size(), dibBytes)) {
            return false;
        }
        hMem = GlobalAlloc(GMEM_MOVEABLE, dibBytes.size());
        if (!hMem) return false;
        auto* dst = GlobalLock(hMem);
        if (!dst) {
            GlobalFree(hMem);
            return false;
        }
        std::memcpy(dst, dibBytes.data(), dibBytes.size());
        GlobalUnlock(hMem);
        format = CF_DIB;
        selfFingerprint = L"img:" + it->imageHash;
    } else {
        const size_t bytes = (it->text.size() + 1) * sizeof(wchar_t);
        hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!hMem) return false;
        auto* dst = static_cast<wchar_t*>(GlobalLock(hMem));
        if (!dst) {
            GlobalFree(hMem);
            return false;
        }
        std::memcpy(dst, it->text.c_str(), bytes);
        GlobalUnlock(hMem);
        format = CF_UNICODETEXT;
        selfFingerprint = L"txt:" + it->text;
    }

    // Win32 EmptyClipboard() requires a non-null clipboard owner HWND; otherwise SetClipboardData() fails.
    HWND tempOwner = nullptr;
    HWND effectiveOwner = owner;
    if (!effectiveOwner) {
        tempOwner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        effectiveOwner = tempOwner;
    }
    struct ScopedTempOwner {
        HWND hwnd = nullptr;
        ~ScopedTempOwner() { if (hwnd) DestroyWindow(hwnd); }
    } tempGuard{tempOwner};

    bool opened = false;
    for (int i = 0; i < 3 && !opened; ++i) {
        opened = OpenClipboard(effectiveOwner) != FALSE;
        if (!opened) Sleep(10);
    }
    if (!opened) {
        GlobalFree(hMem);
        return false;
    }
    // 写入前记录自身回写指纹，防止 CloseClipboard 后立即触发 WM_CLIPBOARDUPDATE 竞态
    lastSelfWrittenFingerprint = std::move(selfFingerprint);
    lastSelfWrittenAt = GetTickCount64();
    EmptyClipboard();
    if (!SetClipboardData(format, hMem)) {
        CloseClipboard();
        GlobalFree(hMem);
        return false;
    }
    CloseClipboard();
    return true;
}

std::vector<Text> ClipboardHistory::collectDraggablePaths(View id) const {
    std::vector<Text> result;
    if (id.empty()) return result;
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end() || it->kind != L"files" || it->files.empty()) {
        return result;
    }
    for (const auto& raw : it->files) {
        if (!clipboard_core::isSafeLocalDragPath(wideToUtf8(raw))) continue;
        Path normalized = Path(raw).lexically_normal();
        Text canonical = normalized.wstring();
        std::replace(canonical.begin(), canonical.end(), L'/', L'\\');
        while (canonical.size() > 3 && canonical.back() == L'\\') {
            canonical.pop_back();
        }
        if (!clipboard_core::isSafeLocalDragPath(wideToUtf8(canonical))) continue;
        std::error_code ec;
        if (std::filesystem::exists(canonical, ec) && !ec) {
            result.push_back(std::move(canonical));
        }
    }
    return result;
}

namespace {

clipboard_core::ModifierKeyState queryPhysicalModifierState() noexcept {
    clipboard_core::ModifierKeyState mods{};
    mods.shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    mods.altDown = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    mods.winDown = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
    mods.ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    return mods;
}

clipboard_core::PasteTargetCandidate buildPasteTargetCandidate(
    HWND targetHwnd,
    uint32_t expectedPid,
    HWND selfWindow) {
    clipboard_core::PasteTargetCandidate cand{};
    cand.hwnd = reinterpret_cast<uint64_t>(targetHwnd);
    cand.expectedPid = expectedPid;
    cand.exists = (targetHwnd != nullptr && IsWindow(targetHwnd) != FALSE);
    if (cand.exists) {
        DWORD pid = 0;
        GetWindowThreadProcessId(targetHwnd, &pid);
        cand.ownerPid = static_cast<uint32_t>(pid);
        cand.visible = (IsWindowVisible(targetHwnd) != FALSE);
        cand.minimized = (IsIconic(targetHwnd) != FALSE);
        cand.isSelfWindow = (selfWindow != nullptr && targetHwnd == selfWindow);
        wchar_t clsBuf[128]{};
        const int clsLen = GetClassNameW(targetHwnd, clsBuf, ARRAYSIZE(clsBuf));
        if (clsLen > 0) {
            cand.isShellWindow = clipboard_core::isShellWindowClassName(
                wideToUtf8(View(clsBuf, static_cast<size_t>(clsLen))));
        }
    }
    return cand;
}

} // namespace

bool ClipboardHistory::isTargetWindowSafeForAutoPaste(HWND targetHwnd, uint32_t expectedPid, HWND selfWindow) {
    const uint32_t selfPid = static_cast<uint32_t>(GetCurrentProcessId());
    const auto cand = buildPasteTargetCandidate(targetHwnd, expectedPid, selfWindow);
    const auto decision = clipboard_core::evaluateAutoPaste(true, true, cand, selfPid);
    if (!decision.shouldPaste) {
        return false;
    }
    return !clipboard_core::hasConflictingModifierHeld(queryPhysicalModifierState());
}

bool ClipboardHistory::pasteToWindow(HWND targetHwnd, uint32_t expectedPid, HWND selfWindow) {
    const uint32_t selfPid = static_cast<uint32_t>(GetCurrentProcessId());
    const auto cand = buildPasteTargetCandidate(targetHwnd, expectedPid, selfWindow);
    const auto decision = clipboard_core::evaluateAutoPaste(true, true, cand, selfPid);
    if (!decision.shouldPaste) {
        return false;
    }

    const auto mods = queryPhysicalModifierState();
    if (clipboard_core::hasConflictingModifierHeld(mods)) {
        return false;
    }

    if (GetForegroundWindow() != targetHwnd) {
        SetForegroundWindow(targetHwnd);
    }
    // Re-verify foreground window and PID before injecting Ctrl+V: never paste into our own process
    // or into a reused HWND now owned by a different process.
    HWND activeFg = GetForegroundWindow();
    if (!activeFg || activeFg == selfWindow || activeFg != targetHwnd) {
        return false;
    }
    DWORD activePid = 0;
    GetWindowThreadProcessId(activeFg, &activePid);
    if (activePid == 0 || static_cast<uint32_t>(activePid) == selfPid) {
        return false;
    }
    if (expectedPid != 0 && static_cast<uint32_t>(activePid) != expectedPid) {
        return false;
    }

    // Re-check physical modifier state immediately before SendInput.
    const auto preSendMods = queryPhysicalModifierState();
    if (clipboard_core::hasConflictingModifierHeld(preSendMods)) {
        return false;
    }

    if (preSendMods.ctrlDown) {
        // User is already physically holding Ctrl: inject only 'V' press/release so we never
        // release the user's held Ctrl key or leave 'V' stuck on partial SendInput failure.
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = 'V';
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = 'V';
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        const UINT sent = SendInput(2, inputs, sizeof(INPUT));
        if (sent < 2u) {
            if (sent >= 1u) {
                INPUT vUp{};
                vUp.type = INPUT_KEYBOARD;
                vUp.ki.wVk = 'V';
                vUp.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &vUp, sizeof(INPUT));
            }
            return false;
        }
        return true;
    }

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
    const UINT sent = SendInput(4, inputs, sizeof(INPUT));
    if (sent < 4u) {
        // Force-release any key whose key-down was already injected to prevent stuck modifiers.
        if (sent >= 2u && sent < 3u) {
            INPUT vUp{};
            vUp.type = INPUT_KEYBOARD;
            vUp.ki.wVk = 'V';
            vUp.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(1, &vUp, sizeof(INPUT));
        }
        if (sent >= 1u) {
            INPUT ctrlUp{};
            ctrlUp.type = INPUT_KEYBOARD;
            ctrlUp.ki.wVk = VK_CONTROL;
            ctrlUp.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(1, &ctrlUp, sizeof(INPUT));
        }
        return false;
    }
    return true;
}

Object ClipboardHistory::search(View keyword, View kind, bool pinnedOnly, unsigned limit, unsigned offset) const {
    clipboard_core::SearchQuery q;
    q.keyword = wideToUtf8(keyword);
    q.kind = wideToUtf8(kind);
    q.pinnedOnly = pinnedOnly;
    q.limit = std::clamp<size_t>(limit == 0 ? 50u : limit, 1u, kMaxItems);
    q.offset = offset;

    Array matched;
    size_t totalMatched = 0;
    for (const auto& item : entries) {
        clipboard_core::SearchableEntry se;
        se.kind = wideToUtf8(item.kind);
        se.text = wideToUtf8(item.text);
        se.preview = wideToUtf8(item.preview);
        se.imageHash = wideToUtf8(item.imageHash);
        se.sourceApp = wideToUtf8(item.sourceApp);
        se.pinned = item.pinned;
        for (const auto& f : item.files) {
            se.files.push_back(wideToUtf8(f));
        }
        if (!clipboard_core::matchesSearchQuery(se, q)) continue;
        if (totalMatched >= q.offset && matched.Size() < q.limit) {
            matched.Append(entryToJson(item));
        }
        ++totalMatched;
    }

    Object out;
    out.SetNamedValue(L"items", matched);
    out.SetNamedValue(L"totalMatched", num(static_cast<double>(totalMatched)));
    out.SetNamedValue(L"count", num(static_cast<double>(matched.Size())));
    out.SetNamedValue(L"limit", num(static_cast<double>(q.limit)));
    out.SetNamedValue(L"offset", num(static_cast<double>(q.offset)));
    out.SetNamedValue(L"query", str(Text(keyword)));
    out.SetNamedValue(L"kind", str(kind.empty() ? Text(L"all") : Text(kind)));
    return out;
}

bool ClipboardHistory::setPinned(View id, bool pinned) {
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end()) return false;
    ClipboardEntry item = std::move(*it);
    entries.erase(it);
    item.pinned = pinned;
    if (pinned) {
        entries.insert(entries.begin(), std::move(item));
    } else {
        auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
        entries.insert(insertPos, std::move(item));
    }
    persist();
    return true;
}

bool ClipboardHistory::togglePin(View id) {
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end()) return false;
    return setPinned(id, !it->pinned);
}

bool ClipboardHistory::remove(View id) {
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end()) return false;
    Text removedImgPath = it->imagePath;
    entries.erase(it);
    cleanupOrphanedImageFile(removedImgPath);
    persist();
    return true;
}

void ClipboardHistory::clear(bool includePinned) {
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    std::vector<Text> removedImages;
    if (includePinned) {
        for (const auto& e : entries) {
            if (!e.imagePath.empty()) removedImages.push_back(e.imagePath);
        }
        entries.clear();
    } else {
        for (const auto& e : entries) {
            if (!e.pinned && !e.imagePath.empty()) removedImages.push_back(e.imagePath);
        }
        std::erase_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    }
    for (const auto& imgPath : removedImages) {
        cleanupOrphanedImageFile(imgPath);
    }
    persist();
}

void ClipboardHistory::cleanupOrphanedImageFile(const Text& path) const {
    const Text safeRel = clipboard_core::sanitizeClipboardImagePathWide(path);
    if (safeRel.empty() || storagePath.empty()) return;
    for (const auto& e : entries) {
        if (clipboard_core::sanitizeClipboardImagePathWide(e.imagePath) == safeRel) return;
    }
    std::error_code ec;
    std::filesystem::remove(storagePath.parent_path() / Path(safeRel), ec);
}

void ClipboardHistory::enforceImageCacheQuota() {
    if (imageCacheDir.empty()) return;
    size_t totalBytes = 0;
    for (const auto& e : entries) {
        if (e.kind == L"image") totalBytes += e.byteLength;
    }
    while (totalBytes > maxImageCacheBytes) {
        // Evict oldest unpinned image first
        auto victim = entries.end();
        for (auto rev = entries.rbegin(); rev != entries.rend(); ++rev) {
            if (rev->kind == L"image" && !rev->pinned) {
                victim = std::prev(rev.base());
                break;
            }
        }
        if (victim == entries.end()) {
            for (auto rev = entries.rbegin(); rev != entries.rend(); ++rev) {
                if (rev->kind == L"image") {
                    victim = std::prev(rev.base());
                    break;
                }
            }
        }
        if (victim == entries.end()) break;
        totalBytes = (totalBytes > victim->byteLength) ? (totalBytes - victim->byteLength) : 0;
        Text imgPath = victim->imagePath;
        entries.erase(victim);
        cleanupOrphanedImageFile(imgPath);
    }
}

void ClipboardHistory::enforceLimit() {
    while (entries.size() > maxEntries) {
        // Evict oldest unpinned item first; if all items are pinned, evict oldest pinned item.
        auto it = entries.end();
        for (auto rev = entries.rbegin(); rev != entries.rend(); ++rev) {
            if (!rev->pinned) {
                it = std::prev(rev.base());
                break;
            }
        }
        Text imgPath;
        if (it == entries.end()) {
            imgPath = entries.back().imagePath;
            entries.pop_back();
        } else {
            imgPath = it->imagePath;
            entries.erase(it);
        }
        cleanupOrphanedImageFile(imgPath);
    }
}

void ClipboardHistory::persist() {
    if (storagePath.empty()) return;
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    saveJson(storagePath, listJson());
}

Object ClipboardHistory::entryToJson(const ClipboardEntry& item) {
    Object obj;
    obj.SetNamedValue(L"id", str(item.id));
    obj.SetNamedValue(L"kind", str(item.kind.empty() ? Text(L"text") : item.kind));
    obj.SetNamedValue(L"text", str(item.text));
    obj.SetNamedValue(L"preview", str(item.preview));
    if (!item.imagePath.empty()) {
        if (auto safeImg = clipboard_core::sanitizeClipboardImagePathWide(item.imagePath); !safeImg.empty()) {
            obj.SetNamedValue(L"imagePath", str(safeImg));
        }
    }
    if (!item.imageHash.empty()) obj.SetNamedValue(L"imageHash", str(item.imageHash));
    if (item.imageWidth > 0) obj.SetNamedValue(L"imageWidth", num(static_cast<double>(item.imageWidth)));
    if (item.imageHeight > 0) obj.SetNamedValue(L"imageHeight", num(static_cast<double>(item.imageHeight)));
    if (!item.files.empty()) {
        Array farr;
        for (const auto& f : item.files) farr.Append(str(f));
        obj.SetNamedValue(L"files", farr);
    }
    if (!item.sourceApp.empty()) obj.SetNamedValue(L"sourceApp", str(item.sourceApp));
    obj.SetNamedValue(L"pinned", flag(item.pinned));
    obj.SetNamedValue(L"truncated", flag(item.truncated));
    obj.SetNamedValue(L"byteLength", num(static_cast<double>(item.byteLength)));
    obj.SetNamedValue(L"copiedAt", num(static_cast<double>(item.copiedAtEpoch)));
    return obj;
}

Array ClipboardHistory::listJson() const {
    Array arr;
    for (const auto& item : entries) {
        arr.Append(entryToJson(item));
    }
    return arr;
}

Object ClipboardHistory::snapshot() const {
    Object out;
    out.SetNamedValue(L"items", listJson());
    out.SetNamedValue(L"count", num(static_cast<double>(entries.size())));
    out.SetNamedValue(L"maxItems", num(static_cast<double>(maxEntries)));
    out.SetNamedValue(L"maxItemBytes", num(static_cast<double>(maxBytes)));
    out.SetNamedValue(L"excludeSensitive", flag(excludeSensitiveFormats));
    out.SetNamedValue(L"autoPaste", flag(autoPasteFlag));
    out.SetNamedValue(L"privacySkipped", num(static_cast<double>(privacySkipped)));
    Array ignoredArr;
    for (const auto& p : customIgnoredProcessesUtf8) {
        ignoredArr.Append(str(utf8ToWide(p)));
    }
    out.SetNamedValue(L"ignoredProcesses", ignoredArr);
    out.SetNamedValue(L"error", storeError.empty() ? nil() : str(storeError));
    return out;
}

bool ClipboardHistory::presentCard(Activity& card, bool enabled) const {
    if (!enabled || entries.empty()) return false;
    card.card = Card::extension;
    card.id = L"clipboard:main";
    card.title = L"剪贴板历史";
    card.value = std::to_wstring(entries.size()) + L" 条";
    card.blocks.clear();
    card.buttons.clear();

    const size_t shown = std::min<size_t>(entries.size(), 3);
    for (size_t i = 0; i < shown; ++i) {
        const auto& item = entries[i];
        ExtensionBlock block;
        block.kind = L"text";
        block.label = item.pinned ? L"置顶" : (L"#" + std::to_wstring(i + 1));
        block.text = item.preview;
        card.blocks.push_back(std::move(block));
    }
    const auto& top = entries.front();
    card.detail = top.preview;
    card.buttons.push_back({L"copy:" + top.id, L"回写复制", true});
    card.buttons.push_back({L"pin:" + top.id, top.pinned ? L"取消置顶" : L"置顶", true});
    card.buttons.push_back({L"remove:" + top.id, L"删除", true});
    card.buttons.push_back({L"clear", L"清空", true});
    return true;
}

} // namespace island
