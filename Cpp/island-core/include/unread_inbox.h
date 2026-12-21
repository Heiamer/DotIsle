#pragma once

#include "im_aggregator.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::unread_inbox {

/// 未读收件箱来源分类（与平台和 UI 解耦）。
enum class InboxSource : uint8_t {
    All = 0,
    Im = 1,
    System = 2,
    Mail = 3,
    Plugin = 4,
};

/// 统一未读收件箱配置（无损持久化至 Data/settings.json 的 "UnreadInbox" 字段）。
struct UnreadInboxConfig {
    bool enabled = true;
    size_t maxItems = 100; // 10..500
    bool autoMarkReadOnClick = true;
    bool includeIm = true;
    bool includeSystem = true;
    bool includeMail = true;
    bool includePlugin = true;
    bool collectDuringDnd = true; // 免打扰期间静默收集，不弹窗
    std::vector<std::string> mutedSources{};

    static constexpr size_t kMinMaxItems = 10;
    static constexpr size_t kMaxMaxItems = 500;

    void clamp() noexcept;
    [[nodiscard]] bool isSourceEnabled(InboxSource source) const noexcept;
    [[nodiscard]] bool isAppMuted(std::string_view appOrSender) const noexcept;
    bool operator==(const UnreadInboxConfig&) const = default;
};

/// 单条输入收件箱事件（UTF-8）。
struct InboxItemInput {
    InboxSource source = InboxSource::System;
    std::string appName;
    std::string title;
    std::string body;
    std::string dedupeKey;        // 可选：相同 dedupeKey 将折叠更新而不是重复堆叠
    std::string imConversationId; // 可选：与 ImAggregator 联动的会话 ID
    int64_t timestampSec = 0;
    bool unread = true;
};

/// 收件箱条目。
struct InboxItem {
    std::string id;
    InboxSource source = InboxSource::System;
    std::string sourceKey; // "im" | "system" | "mail" | "plugin"
    std::string appName;
    std::string title;
    std::string body;
    std::string dedupeKey;
    std::string imConversationId;
    int64_t timestampSec = 0;
    uint32_t duplicateCount = 1;
    bool unread = true;
    bool collectedSilently = false;

    bool operator==(const InboxItem&) const = default;
};

/// 收件箱实时快照（按时间倒序排列，附带分来源未读计数）。
struct InboxSnapshot {
    std::vector<InboxItem> items;
    uint32_t totalUnread = 0;
    uint32_t imUnread = 0;
    uint32_t systemUnread = 0;
    uint32_t mailUnread = 0;
    uint32_t pluginUnread = 0;
    UnreadInboxConfig config{};
};

[[nodiscard]] std::string_view sourceToString(InboxSource source) noexcept;
[[nodiscard]] InboxSource sourceFromString(std::string_view text) noexcept;
[[nodiscard]] std::string_view sourceDisplayName(InboxSource source) noexcept;

/// 从 settings.json 中读取 "UnreadInbox" 配置（缺失字段保留默认值）。
[[nodiscard]] bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, UnreadInboxConfig& outConfig);

/// 将 "UnreadInbox" 配置无损合并写入 settings.json，保留所有其他未知字段与原子替换语义。
[[nodiscard]] bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath, const UnreadInboxConfig& config);

class UnreadInbox {
public:
    UnreadInbox() = default;

    void setConfig(const UnreadInboxConfig& config);
    [[nodiscard]] const UnreadInboxConfig& config() const noexcept { return config_; }
    [[nodiscard]] uint64_t revision() const noexcept { return revision_; }

    /// 接入单条多源通知/消息；返回写入/折叠后的条目 ID，若被开关/来源/静音/免打扰策略过滤则返回 std::nullopt。
    [[nodiscard]] std::optional<std::string> ingest(const InboxItemInput& input, bool dndActive = false);

    /// 将 ImAggregator 当前会话快照同步至未读收件箱（保持未读数与已读状态一致）。
    void syncFromImAggregator(const im_aggregator::ImAggregator& im);

    /// 单条标已读；若绑定了 IM 会话且传入 im，则同步标记对应 IM 会话已读。
    bool markRead(std::string_view id, im_aggregator::ImAggregator* im = nullptr);

    /// 按来源标已读（All 表示全部来源）；若含 Im 且传入 im，则同步调用 im->markAllRead()。
    size_t markSourceRead(InboxSource source, im_aggregator::ImAggregator* im = nullptr);

    /// 一键全部标已读（含 IM 联动）。
    size_t markAllRead(im_aggregator::ImAggregator* im = nullptr);

    /// 清除所有已读历史，返回清除条数。
    size_t clearRead();

    /// 清空收件箱全部条目（可选同步清空 IM 聚合器）。
    size_t clearAll(im_aggregator::ImAggregator* im = nullptr);

    /// 若条目关联 IM 会话，复用 ImAggregator 一键回跳至目标 IM 窗口。
    [[nodiscard]] ai_session::WindowFocusResult focusItem(std::string_view id,
                                                          const im_aggregator::ImAggregator& im) const;

    [[nodiscard]] InboxSnapshot buildSnapshot(InboxSource filter = InboxSource::All) const;
    [[nodiscard]] std::optional<InboxItem> find(std::string_view id) const;
    [[nodiscard]] uint32_t totalUnread() const noexcept;
    [[nodiscard]] uint32_t unreadCountFor(InboxSource source) const noexcept;
    [[nodiscard]] size_t totalCount() const noexcept { return items_.size(); }

private:
    UnreadInboxConfig config_{};
    std::vector<InboxItem> items_;
    uint64_t nextSeq_ = 1;
    uint64_t revision_ = 1;

    void sortReverseChronological();
    void enforceLimit();
};

} // namespace island::unread_inbox
