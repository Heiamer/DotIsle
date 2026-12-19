#pragma once

#include "cc/json.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

// ---------- 1. 剪贴板历史模型 ----------

struct ClipboardSettings {
    bool enabled = true;
    bool paused = false;
    bool autoPaste = false;
    bool ignoreSensitive = true;
    int historyLimit = 30; // 10..200
    std::string hotkey = "Ctrl+Shift+V";
    std::vector<std::string> excludedApps{"KeePass.exe", "KeePassXC.exe", "1Password.exe", "Bitwarden.exe"};

    void clamp();
    [[nodiscard]] JsonValue toConfigPayload() const;
    bool operator==(const ClipboardSettings&) const = default;
};

struct ClipboardEntrySummary {
    std::string id;
    std::string kind = "text"; // "text" | "image" | "files"
    std::string preview;
    std::string sourceApp;
    std::string timeLabel;
    std::uint64_t byteSize = 0;
    std::uint64_t timestampMs = 0;
    bool pinned = false;
    bool truncated = false;

    static ClipboardEntrySummary fromJson(const JsonValue& obj);
    bool operator==(const ClipboardEntrySummary&) const = default;
};

struct ClipboardLiveState {
    int totalCount = 0;
    int pinnedCount = 0;
    int unpinnedCount = 0;
    bool paused = false;
    std::vector<ClipboardEntrySummary> recentItems{};

    static ClipboardLiveState fromJson(const JsonValue& obj);
    bool operator==(const ClipboardLiveState&) const = default;
};

// ---------- 2. 拖放文件中转架模型 ----------

struct FileShelfSettings {
    bool enabled = true;
    bool autoExpandOnDrag = true;
    std::string mode = "copy"; // "copy" | "move"
    int maxItems = 20;         // 1..100
    int ttlMinutes = 0;        // 0..1440 (0 = 不按时间自动清理)
    bool clearOnExit = true;   // 退出时清空（与 persist = !clearOnExit 互为镜像）

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static FileShelfSettings fromJson(const JsonValue& obj, const FileShelfSettings& fallback);
    static FileShelfSettings fromJson(const JsonValue& obj) { return fromJson(obj, FileShelfSettings{}); }
    bool operator==(const FileShelfSettings&) const = default;
};

struct ShelfFileSummary {
    std::string id;
    std::string path;
    std::string name;
    std::string fileType;
    std::uint64_t sizeBytes = 0;
    std::string sizeText;
    std::uint64_t stagedAtSec = 0;
    bool isDirectory = false;
    bool missing = false;
    bool oversized = false;

    static ShelfFileSummary fromJson(const JsonValue& obj);
    bool operator==(const ShelfFileSummary&) const = default;
};

struct FileShelfLiveState {
    int count = 0;
    std::uint64_t totalSizeBytes = 0;
    std::string totalSizeText = "0 B";
    bool oversizedWarning = false;
    bool busy = false;
    std::string status;
    std::vector<ShelfFileSummary> items{};

    static FileShelfLiveState fromJson(const JsonValue& obj);
    bool operator==(const FileShelfLiveState&) const = default;
};

// ---------- 3. 统一未读收件箱模型 ----------

struct UnreadInboxSettings {
    bool enabled = true;
    int maxItems = 100; // 10..500
    bool includeIm = true;
    bool includeSystem = true;
    bool includeMail = true;
    bool includePlugin = true;
    bool collectDuringDnd = true;
    std::vector<std::string> mutedSources{};

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static UnreadInboxSettings fromJson(const JsonValue& obj, const UnreadInboxSettings& fallback);
    static UnreadInboxSettings fromJson(const JsonValue& obj) { return fromJson(obj, UnreadInboxSettings{}); }
    bool operator==(const UnreadInboxSettings&) const = default;
};

struct UnreadInboxItemSummary {
    std::string id;
    std::string source = "system"; // "im" | "system" | "mail" | "plugin"
    std::string appName;
    std::string title;
    std::string body;
    std::string imConversationId;
    std::int64_t timestampSec = 0;
    int duplicateCount = 1;
    bool unread = true;
    bool collectedSilently = false;

    static UnreadInboxItemSummary fromJson(const JsonValue& obj);
    bool operator==(const UnreadInboxItemSummary&) const = default;
};

struct UnreadInboxLiveState {
    int totalUnread = 0;
    int imUnread = 0;
    int systemUnread = 0;
    int mailUnread = 0;
    int pluginUnread = 0;
    std::vector<UnreadInboxItemSummary> items{};

    static UnreadInboxLiveState fromJson(const JsonValue& obj);
    bool operator==(const UnreadInboxLiveState&) const = default;
};

// ---------- UI 摘要格式化辅助函数 ----------

[[nodiscard]] std::string formatByteSizeUtf8(std::uint64_t bytes);
[[nodiscard]] std::string formatClipboardSummary(const ClipboardLiveState& live, const ClipboardSettings& cfg);
[[nodiscard]] std::string formatFileShelfSummary(const FileShelfLiveState& live, const FileShelfSettings& cfg);
[[nodiscard]] std::string formatUnreadInboxSummary(const UnreadInboxLiveState& live, const UnreadInboxSettings& cfg);

} // namespace dotisle::cc
