#include "clipboard_history.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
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
        L"clipboard viewer ignore",
        L"clipboard viewer ignore format",
        L"org.nspasteboard.concealedtype",
        L"org.nspasteboard.transienttype",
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
        if (lower == L"canincludeinclipboardhistory") {
            HANDLE hData = GetClipboardData(fmt);
            if (hData) {
                const auto* flagPtr = static_cast<const DWORD*>(GlobalLock(hData));
                DWORD allowValue = 1;
                if (flagPtr) {
                    if (GlobalSize(hData) >= sizeof(DWORD)) {
                        allowValue = *flagPtr;
                    }
                    GlobalUnlock(hData);
                }
                if (allowValue == 0) return true;
            }
            continue;
        }
        // Any other privacy/password-manager format excludes the clipboard item unconditionally.
        return true;
    }
    return false;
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

void ClipboardHistory::load(const Path& directory, unsigned maxItems, unsigned maxItemBytes, bool excludeSensitive) {
    maxEntries = clampMaxItems(maxItems);
    maxBytes = clampMaxItemBytes(maxItemBytes);
    excludeSensitiveFormats = excludeSensitive;
    entries.clear();
    storeError.clear();
    storagePath = directory.empty() ? Path{} : (directory / L"clipboard_history.json");
    if (storagePath.empty() || !std::filesystem::exists(storagePath)) {
        return;
    }
    try {
        auto parsed = Array::Parse(readJson(storagePath));
        require(parsed.Size() <= 512, L"剪贴板历史记录过多");
        std::set<Text> seenIds;
        std::set<Text> seenTexts;
        for (auto item : parsed) {
            auto obj = item.GetObject();
            Text id = field(obj, L"id");
            Text text = field(obj, L"text");
            require(!id.empty() && validId(id) && seenIds.insert(id).second, L"剪贴板记录 ID 无效");
            if (text.empty() || isWhitespaceOnly(text)) continue;
            if (!seenTexts.insert(text).second) continue;

            const size_t maxWchars = std::max<size_t>(1, maxBytes / sizeof(wchar_t));
            bool truncated = obj.GetNamedBoolean(L"truncated", false);
            if (text.size() > maxWchars) {
                text.resize(maxWchars);
                truncated = true;
            }

            ClipboardEntry entry;
            entry.id = id;
            entry.text = std::move(text);
            entry.preview = buildPreview(entry.text);
            entry.pinned = obj.GetNamedBoolean(L"pinned", false);
            entry.truncated = truncated;
            entry.byteLength = entry.text.size() * sizeof(wchar_t);
            entry.copiedAtEpoch = static_cast<int64_t>(std::max(0.0, obj.GetNamedNumber(L"copiedAt", 0.0)));
            entries.push_back(std::move(entry));
        }
        enforceLimit();
    } catch (...) {
        entries.clear();
        storeError = L"clipboard_history.json 读取失败，原文件已保留";
    }
}

void ClipboardHistory::configure(unsigned maxItems, unsigned maxItemBytes, bool excludeSensitive) {
    maxEntries = clampMaxItems(maxItems);
    maxBytes = clampMaxItemBytes(maxItemBytes);
    excludeSensitiveFormats = excludeSensitive;
    const size_t prevCount = entries.size();
    enforceLimit();
    if (entries.size() != prevCount && storeError.empty()) {
        try { persist(); } catch (...) {}
    }
}

ClipboardCaptureResult ClipboardHistory::recordText(View rawText, bool sensitiveHint) {
    if (!storeError.empty()) {
        return {false, false, false, {}, storeError};
    }
    if (sensitiveHint && excludeSensitiveFormats) {
        ++privacySkipped;
        return {false, true, false, {}, L"已忽略隐私或密码管理器剪贴板内容"};
    }
    if (rawText.empty() || isWhitespaceOnly(rawText)) {
        return {false, false, false, {}, L"忽略空白剪贴板内容"};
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

    // Deduplicate: promote existing identical entry to top (or top of pinned group)
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->text == content) {
            ClipboardEntry existing = std::move(*it);
            entries.erase(it);
            existing.copiedAtEpoch = nowEpoch();
            existing.truncated = existing.truncated || truncated;
            Text id = existing.id;
            if (existing.pinned) {
                entries.insert(entries.begin(), std::move(existing));
            } else {
                auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
                entries.insert(insertPos, std::move(existing));
            }
            persist();
            return {true, false, true, id, {}};
        }
    }

    ClipboardEntry entry;
    entry.id = uniqueId(L"cb-");
    entry.text = std::move(content);
    entry.preview = buildPreview(entry.text);
    entry.pinned = false;
    entry.truncated = truncated;
    entry.byteLength = entry.text.size() * sizeof(wchar_t);
    entry.copiedAtEpoch = nowEpoch();

    auto insertPos = std::ranges::find_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    entries.insert(insertPos, entry);
    enforceLimit();
    persist();
    return {true, false, false, entry.id, {}};
}

ClipboardCaptureResult ClipboardHistory::captureFromSystemClipboard(HWND owner) {
    if (!OpenClipboard(owner)) {
        return {false, false, false, {}, L"无法打开系统剪贴板"};
    }
    bool sensitive = excludeSensitiveFormats && isCurrentClipboardSensitive();
    Text captured;
    bool hasText = false;
    if (!sensitive && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hData));
            if (ptr) {
                const size_t maxScan = (GlobalSize(hData) / sizeof(wchar_t));
                size_t len = 0;
                const size_t cap = std::min<size_t>(maxScan, static_cast<size_t>(maxBytes / sizeof(wchar_t)) + 16);
                while (len < cap && ptr[len] != L'\0') ++len;
                captured.assign(ptr, len);
                hasText = !captured.empty();
                GlobalUnlock(hData);
            }
        }
    }
    CloseClipboard();

    if (sensitive) {
        ++privacySkipped;
        return {false, true, false, {}, L"已拦截敏感剪贴板内容"};
    }
    if (!hasText) {
        return {false, false, false, {}, L"剪贴板不包含文本内容"};
    }
    const ULONGLONG now = GetTickCount64();
    if (!lastSelfWrittenText.empty() && now - lastSelfWrittenAt < 1500 && captured == lastSelfWrittenText) {
        return {false, false, true, {}, L"已忽略自身回写事件"};
    }
    return recordText(captured, false);
}

bool ClipboardHistory::copyBackToSystemClipboard(View id, HWND owner) {
    auto it = std::ranges::find_if(entries, [&](const ClipboardEntry& e) { return e.id == id; });
    if (it == entries.end()) return false;

    const size_t bytes = (it->text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) return false;
    auto* dst = static_cast<wchar_t*>(GlobalLock(hMem));
    if (!dst) {
        GlobalFree(hMem);
        return false;
    }
    std::memcpy(dst, it->text.c_str(), bytes);
    GlobalUnlock(hMem);

    if (!OpenClipboard(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        CloseClipboard();
        GlobalFree(hMem);
        return false;
    }
    CloseClipboard();
    lastSelfWrittenText = it->text;
    lastSelfWrittenAt = GetTickCount64();
    return true;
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
    entries.erase(it);
    persist();
    return true;
}

void ClipboardHistory::clear(bool includePinned) {
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    if (includePinned) {
        entries.clear();
    } else {
        std::erase_if(entries, [](const ClipboardEntry& e) { return !e.pinned; });
    }
    persist();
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
        if (it == entries.end()) {
            entries.pop_back();
        } else {
            entries.erase(it);
        }
    }
}

void ClipboardHistory::persist() {
    if (storagePath.empty()) return;
    require(storeError.empty(), L"剪贴板历史数据异常，原文件已保留");
    saveJson(storagePath, listJson());
}

Array ClipboardHistory::listJson() const {
    Array arr;
    for (const auto& item : entries) {
        Object obj;
        obj.SetNamedValue(L"id", str(item.id));
        obj.SetNamedValue(L"text", str(item.text));
        obj.SetNamedValue(L"preview", str(item.preview));
        obj.SetNamedValue(L"pinned", flag(item.pinned));
        obj.SetNamedValue(L"truncated", flag(item.truncated));
        obj.SetNamedValue(L"byteLength", num(static_cast<double>(item.byteLength)));
        obj.SetNamedValue(L"copiedAt", num(static_cast<double>(item.copiedAtEpoch)));
        arr.Append(obj);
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
    out.SetNamedValue(L"privacySkipped", num(static_cast<double>(privacySkipped)));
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
