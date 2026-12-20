#include "cc/productivity_model.h"
#include "cc/i18n.h"

#include <algorithm>
#include <cstdio>

namespace dotisle::cc {
namespace {

std::string jsonStr(const JsonValue& obj, std::string_view key, std::string fallback = {}) {
    if (!obj.isObject()) return fallback;
    if (const auto* v = obj.find(key); v && v->isString()) return v->asString();
    return fallback;
}

bool jsonBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (!obj.isObject()) return fallback;
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

int jsonInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (!obj.isObject()) return fallback;
    if (const auto* v = obj.find(key); v && v->isNumber()) return static_cast<int>(v->asNumber());
    return fallback;
}

std::uint64_t jsonU64(const JsonValue& obj, std::string_view key, std::uint64_t fallback = 0) {
    if (!obj.isObject()) return fallback;
    if (const auto* v = obj.find(key); v && v->isNumber() && v->asNumber() >= 0.0) {
        return static_cast<std::uint64_t>(v->asNumber());
    }
    return fallback;
}

std::int64_t jsonI64(const JsonValue& obj, std::string_view key, std::int64_t fallback = 0) {
    if (!obj.isObject()) return fallback;
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<std::int64_t>(v->asNumber());
    }
    return fallback;
}

std::vector<std::string> jsonStringList(const JsonValue& obj, std::string_view key,
                                        const std::vector<std::string>& fallback) {
    if (!obj.isObject()) return fallback;
    const auto* v = obj.find(key);
    if (!v || !v->isArray()) return fallback;
    std::vector<std::string> out;
    for (const auto& item : v->asArray()) {
        if (item.isString() && !item.asString().empty()) {
            out.push_back(item.asString());
        }
    }
    return out;
}

} // namespace

// ---------- 1. ClipboardSettings / ClipboardLiveState ----------

void ClipboardSettings::clamp() {
    historyLimit = std::clamp(historyLimit, 10, 200);
}

JsonValue ClipboardSettings::toConfigPayload() const {
    ClipboardSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("paused", copy.paused);
    obj.set("autoPaste", copy.autoPaste);
    obj.set("ignoreSensitive", copy.ignoreSensitive);
    obj.set("historyLimit", copy.historyLimit);
    obj.set("hotkey", copy.hotkey);
    JsonValue arr = JsonValue::array();
    for (const auto& app : copy.excludedApps) {
        if (!app.empty()) arr.asArrayMut().push_back(JsonValue(app));
    }
    obj.set("excludedApps", std::move(arr));
    return obj;
}

ClipboardEntrySummary ClipboardEntrySummary::fromJson(const JsonValue& obj) {
    ClipboardEntrySummary item{};
    item.id = jsonStr(obj, "id");
    item.kind = jsonStr(obj, "kind", "text");
    item.preview = jsonStr(obj, "preview");
    item.sourceApp = jsonStr(obj, "sourceApp");
    item.timeLabel = jsonStr(obj, "timeLabel");
    item.byteSize = jsonU64(obj, "byteSize", 0);
    item.timestampMs = jsonU64(obj, "timestampMs", 0);
    item.pinned = jsonBool(obj, "pinned", false);
    item.truncated = jsonBool(obj, "truncated", false);
    return item;
}

ClipboardLiveState ClipboardLiveState::fromJson(const JsonValue& obj) {
    ClipboardLiveState st{};
    st.totalCount = std::max(0, jsonInt(obj, "totalCount", 0));
    st.pinnedCount = std::max(0, jsonInt(obj, "pinnedCount", 0));
    st.unpinnedCount = std::max(0, jsonInt(obj, "unpinnedCount", std::max(0, st.totalCount - st.pinnedCount)));
    st.paused = jsonBool(obj, "paused", false);
    if (obj.isObject()) {
        if (const auto* items = obj.find("items"); items && items->isArray()) {
            for (const auto& raw : items->asArray()) {
                if (raw.isObject()) st.recentItems.push_back(ClipboardEntrySummary::fromJson(raw));
            }
        }
    }
    return st;
}

// ---------- 2. FileShelfSettings / FileShelfLiveState ----------

void FileShelfSettings::clamp() {
    if (mode != "move" && mode != "copy") mode = "copy";
    maxItems = std::clamp(maxItems, 1, 100);
    ttlMinutes = std::clamp(ttlMinutes, 0, 1440);
}

JsonValue FileShelfSettings::toJson() const {
    FileShelfSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("autoExpandOnDrag", copy.autoExpandOnDrag);
    obj.set("mode", copy.mode);
    obj.set("maxItems", copy.maxItems);
    obj.set("ttlMinutes", copy.ttlMinutes);
    obj.set("clearOnExit", copy.clearOnExit);
    obj.set("persist", !copy.clearOnExit);
    return obj;
}

FileShelfSettings FileShelfSettings::fromJson(const JsonValue& obj, const FileShelfSettings& fallback) {
    FileShelfSettings cfg = fallback;
    if (!obj.isObject()) {
        cfg.clamp();
        return cfg;
    }
    cfg.enabled = jsonBool(obj, "enabled", cfg.enabled);
    cfg.autoExpandOnDrag = jsonBool(obj, "autoExpandOnDrag", cfg.autoExpandOnDrag);
    cfg.mode = jsonStr(obj, "mode", cfg.mode);
    cfg.maxItems = jsonInt(obj, "maxItems", cfg.maxItems);
    cfg.ttlMinutes = jsonInt(obj, "ttlMinutes", cfg.ttlMinutes);
    if (const auto* clr = obj.find("clearOnExit"); clr && clr->isBool()) {
        cfg.clearOnExit = clr->asBool();
    } else if (const auto* pers = obj.find("persist"); pers && pers->isBool()) {
        cfg.clearOnExit = !pers->asBool();
    }
    cfg.clamp();
    return cfg;
}

ShelfFileSummary ShelfFileSummary::fromJson(const JsonValue& obj) {
    ShelfFileSummary item{};
    item.id = jsonStr(obj, "id");
    item.path = jsonStr(obj, "path");
    item.name = jsonStr(obj, "name");
    item.fileType = jsonStr(obj, "fileType");
    item.sizeBytes = jsonU64(obj, "size", 0);
    item.sizeText = jsonStr(obj, "sizeText", formatByteSizeUtf8(item.sizeBytes));
    item.stagedAtSec = jsonU64(obj, "stagedAtSec", 0);
    item.isDirectory = jsonBool(obj, "isDirectory", false);
    item.missing = jsonBool(obj, "missing", false);
    item.oversized = jsonBool(obj, "oversized", false);
    return item;
}

FileShelfLiveState FileShelfLiveState::fromJson(const JsonValue& obj) {
    FileShelfLiveState st{};
    st.count = std::max(0, jsonInt(obj, "count", 0));
    st.totalSizeBytes = jsonU64(obj, "totalSizeBytes", 0);
    st.totalSizeText = jsonStr(obj, "totalSizeText", formatByteSizeUtf8(st.totalSizeBytes));
    st.oversizedWarning = jsonBool(obj, "oversizedWarning", false);
    st.busy = jsonBool(obj, "busy", false);
    st.status = jsonStr(obj, "status");
    if (obj.isObject()) {
        if (const auto* items = obj.find("items"); items && items->isArray()) {
            std::uint64_t computedBytes = 0;
            for (const auto& raw : items->asArray()) {
                if (raw.isObject()) {
                    auto parsed = ShelfFileSummary::fromJson(raw);
                    computedBytes += parsed.sizeBytes;
                    st.items.push_back(std::move(parsed));
                }
            }
            if (st.totalSizeBytes == 0 && computedBytes > 0) {
                st.totalSizeBytes = computedBytes;
                st.totalSizeText = formatByteSizeUtf8(computedBytes);
            }
            if (st.count == 0 && !st.items.empty()) {
                st.count = static_cast<int>(st.items.size());
            }
        }
    }
    return st;
}

// ---------- 3. UnreadInboxSettings / UnreadInboxLiveState ----------

void UnreadInboxSettings::clamp() {
    maxItems = std::clamp(maxItems, 10, 500);
}

JsonValue UnreadInboxSettings::toJson() const {
    UnreadInboxSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("maxItems", copy.maxItems);
    obj.set("includeIm", copy.includeIm);
    obj.set("includeSystem", copy.includeSystem);
    obj.set("includeMail", copy.includeMail);
    obj.set("includePlugin", copy.includePlugin);
    obj.set("collectDuringDnd", copy.collectDuringDnd);
    JsonValue arr = JsonValue::array();
    for (const auto& s : copy.mutedSources) {
        if (!s.empty()) arr.asArrayMut().push_back(JsonValue(s));
    }
    obj.set("mutedSources", std::move(arr));
    return obj;
}

UnreadInboxSettings UnreadInboxSettings::fromJson(const JsonValue& obj, const UnreadInboxSettings& fallback) {
    UnreadInboxSettings cfg = fallback;
    if (!obj.isObject()) {
        cfg.clamp();
        return cfg;
    }
    cfg.enabled = jsonBool(obj, "enabled", cfg.enabled);
    cfg.maxItems = jsonInt(obj, "maxItems", cfg.maxItems);
    cfg.includeIm = jsonBool(obj, "includeIm", cfg.includeIm);
    cfg.includeSystem = jsonBool(obj, "includeSystem", cfg.includeSystem);
    cfg.includeMail = jsonBool(obj, "includeMail", cfg.includeMail);
    cfg.includePlugin = jsonBool(obj, "includePlugin", cfg.includePlugin);
    cfg.collectDuringDnd = jsonBool(obj, "collectDuringDnd", cfg.collectDuringDnd);
    cfg.mutedSources = jsonStringList(obj, "mutedSources", cfg.mutedSources);
    cfg.clamp();
    return cfg;
}

UnreadInboxItemSummary UnreadInboxItemSummary::fromJson(const JsonValue& obj) {
    UnreadInboxItemSummary item{};
    item.id = jsonStr(obj, "id");
    item.source = jsonStr(obj, "source", "system");
    item.appName = jsonStr(obj, "appName");
    item.title = jsonStr(obj, "title");
    item.body = jsonStr(obj, "body");
    item.imConversationId = jsonStr(obj, "imConversationId");
    item.timestampSec = jsonI64(obj, "timestampSec", 0);
    item.duplicateCount = std::max(1, jsonInt(obj, "duplicateCount", 1));
    item.unread = jsonBool(obj, "unread", true);
    item.collectedSilently = jsonBool(obj, "collectedSilently", false);
    return item;
}

UnreadInboxLiveState UnreadInboxLiveState::fromJson(const JsonValue& obj) {
    UnreadInboxLiveState st{};
    st.totalUnread = std::max(0, jsonInt(obj, "totalUnread", 0));
    st.imUnread = std::max(0, jsonInt(obj, "imUnread", 0));
    st.systemUnread = std::max(0, jsonInt(obj, "systemUnread", 0));
    st.mailUnread = std::max(0, jsonInt(obj, "mailUnread", 0));
    st.pluginUnread = std::max(0, jsonInt(obj, "pluginUnread", 0));
    if (obj.isObject()) {
        if (const auto* items = obj.find("items"); items && items->isArray()) {
            for (const auto& raw : items->asArray()) {
                if (raw.isObject()) st.items.push_back(UnreadInboxItemSummary::fromJson(raw));
            }
        }
    }
    return st;
}

// ---------- Formatting Helpers ----------

std::string formatByteSizeUtf8(std::uint64_t bytes) {
    char buf[64]{};
    if (bytes < 1024u) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024u * 1024u) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ull * 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return std::string(buf);
}

std::string formatClipboardSummary(const ClipboardLiveState& live, const ClipboardSettings& cfg) {
    std::string out = i18n::tr("cc.clipboard.recorded_prefix", "已记录 ") + std::to_string(live.totalCount) + " / " +
                      std::to_string(cfg.historyLimit) + i18n::tr("cc.clipboard.items_pinned_mid", " 条 · 置顶 ") +
                      std::to_string(live.pinnedCount) + i18n::tr("cc.clipboard.items_unit", " 条");
    if (!cfg.hotkey.empty()) {
        out += i18n::tr("cc.clipboard.hotkey_sep", " · 快捷键 ") + cfg.hotkey;
    }
    return out;
}

std::string formatFileShelfSummary(const FileShelfLiveState& live, const FileShelfSettings& cfg) {
    const std::string sizeText =
        live.totalSizeText.empty() ? formatByteSizeUtf8(live.totalSizeBytes) : live.totalSizeText;
    std::string out = i18n::tr("cc.fileshelf.staged_prefix", "当前暂存 ") + std::to_string(live.count) + " / " +
                      std::to_string(cfg.maxItems) + i18n::tr("cc.fileshelf.items_total_mid", " 项 · 共 ") + sizeText;
    if (cfg.ttlMinutes > 0) {
        out += " · " + std::to_string(cfg.ttlMinutes) + i18n::tr("cc.fileshelf.ttl_suffix", " 分钟过期");
    }
    return out;
}

std::string formatUnreadInboxSummary(const UnreadInboxLiveState& live, const UnreadInboxSettings& cfg) {
    if (!cfg.enabled) return i18n::tr("cc.inbox.paused", "未读收件箱已暂停");
    return i18n::tr("cc.inbox.summary_unread", "未读 ") + std::to_string(live.totalUnread) +
           i18n::tr("cc.inbox.summary_im", " 条（IM ") + std::to_string(live.imUnread) +
           i18n::tr("cc.inbox.summary_sys", " · 系统 ") + std::to_string(live.systemUnread) +
           i18n::tr("cc.inbox.summary_mail", " · 邮件 ") + std::to_string(live.mailUnread) +
           i18n::tr("cc.inbox.summary_plugin", " · 插件 ") + std::to_string(live.pluginUnread) +
           i18n::tr("cc.inbox.summary_end", "）");
}

} // namespace dotisle::cc
