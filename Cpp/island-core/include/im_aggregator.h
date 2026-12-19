#pragma once

#include "ai_session.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::im_aggregator {

/// 支持的 IM 消息来源（微信 / QQ / 钉钉 / 飞书 / Discord / Telegram）。
enum class ImSource {
    Unknown = 0,
    WeChat = 1,
    QQ = 2,
    Discord = 3,
    Telegram = 4,
    DingTalk = 5,
    Feishu = 6,
};

/// IM 消息聚合配置（无损持久化至 Data/settings.json 的 "ImAggregator" 字段）。
struct ImAggregatorConfig {
    bool enabled = true;
    bool wechat = true;
    bool qq = true;
    bool dingTalkEnabled = true;
    bool feishuEnabled = true;
    bool discord = true;
    bool telegram = true;
    int mergeWindowSeconds = 8; // 0..300，同会话防刷屏合并窗口（秒），0 表示禁用合并
    bool privacyMode = false;   // 隐私模式：胶囊/卡片隐藏正文仅显示来源与未读数
    bool uiaBodyCapture = true; // 轻量 UIA 正文抓取（覆盖微信 PC / 钉钉 / 飞书不发系统 Toast 场景）

    void clamp() noexcept;
    [[nodiscard]] bool isSourceEnabled(ImSource source) const noexcept;
    bool operator==(const ImAggregatorConfig&) const = default;
};

/// 单条输入通知/IM 消息事件（UTF-8，与平台及 UI 解耦）。
struct ImMessageInput {
    ImSource source = ImSource::Unknown; // Unknown 时按 appId/appName/processName 自动识别
    std::string appId;
    std::string appName;
    std::string processName;
    std::string conversation; // 发送者/群聊/频道名；为空时回退至 title 或来源显示名
    std::string title;        // 原始通知标题（可选）
    std::string body;         // 消息正文预览
    int64_t timestampSec = 0; // Unix 秒
    uint32_t pid = 0;
    uint64_t hwnd = 0;
};

/// 按「来源应用 + 会话/发送者」聚合后的会话条目。
struct ImConversation {
    std::string id; // 归一化主键：<source>:<conversation>
    ImSource source = ImSource::Unknown;
    std::string sourceKey;      // "wechat" | "qq" | "dingtalk" | "feishu" | "discord" | "telegram"
    std::string sourceLabel;    // "微信" | "QQ" | "钉钉" | "飞书" | "Discord" | "Telegram"
    std::string conversation;   // 会话/发送者显示名
    std::string latestPreview;  // 原始最新消息预览
    std::string displayPreview; // 结合隐私模式计算的展示文本
    uint32_t unreadCount = 0;
    uint32_t burstMergedCount = 0; // 当前合并窗口内合并的消息数
    int64_t latestTimestampSec = 0;
    int64_t lastPopupTimestampSec = 0;
    uint32_t pid = 0;
    uint64_t hwnd = 0;

    bool operator==(const ImConversation&) const = default;
};

/// 消息进入聚合器后的结果。
struct IngestResult {
    bool accepted = false;
    bool shouldPopup = false; // false 表示被防刷屏合并窗口抑制弹窗（但已累加未读与更新预览）
    bool mergedInBurst = false; // 是否落入同会话防刷屏合并窗口
    ImSource source = ImSource::Unknown;
    std::string conversationId;
    uint32_t conversationUnread = 0;
    uint32_t totalUnread = 0;
    std::string displayPreview; // 结合隐私模式后的通知展示正文
};

/// IM 聚合器实时快照（供灵动岛卡片、IPC 与控制中心消费）。
struct ImSnapshot {
    std::vector<ImConversation> conversations; // 未读优先，按最新时间倒序
    uint32_t totalUnread = 0;
    uint32_t unreadConversationCount = 0;
    uint32_t wechatUnread = 0;
    uint32_t qqUnread = 0;
    uint32_t dingTalkUnread = 0;
    uint32_t feishuUnread = 0;
    uint32_t discordUnread = 0;
    uint32_t telegramUnread = 0;
    bool privacyMode = false;
    ImAggregatorConfig config{};
};

// ---------- 来源识别与辅助函数 ----------

[[nodiscard]] std::string_view sourceToString(ImSource source) noexcept;
[[nodiscard]] ImSource sourceFromString(std::string_view text) noexcept;
[[nodiscard]] std::string_view sourceDisplayName(ImSource source) noexcept;
[[nodiscard]] std::vector<std::string> sourceProcessHints(ImSource source);
[[nodiscard]] std::vector<std::string> sourceTitleHints(ImSource source);

/// 自动识别微信 / QQ / 钉钉 / 飞书 / Discord / Telegram（兼容 Win32/UWP AppUserModelId、进程名、显示名）。
[[nodiscard]] ImSource identifySource(std::string_view appId, std::string_view appName = {},
                                      std::string_view processName = {}) noexcept;

/// 从常见通知文案（如 "张三 · 晚上一起吃饭吗"）中拆分会话名与消息正文。
[[nodiscard]] std::pair<std::string, std::string> splitConversationAndBody(std::string_view rawTitle,
                                                                           std::string_view rawBody, ImSource source);

/// 根据隐私模式格式化展示预览文本。
[[nodiscard]] std::string formatDisplayPreview(const ImConversation& conv, bool privacyMode);

// ---------- 无损配置持久化（Data/settings.json） ----------

/// 从 settings.json 中读取 "ImAggregator" 配置（缺失字段保留默认值，不修改文件）。
[[nodiscard]] bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, ImAggregatorConfig& outConfig);

/// 将 "ImAggregator" 配置无损合并写入 settings.json，保留文件中所有其他未知字段与原子替换语义。
[[nodiscard]] bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath,
                                            const ImAggregatorConfig& config);

// ---------- 核心 IM 消息聚合引擎 ----------

class ImAggregator {
public:
    static constexpr size_t kMaxConversations = 64;

    ImAggregator() = default;

    void setConfig(const ImAggregatorConfig& config);
    [[nodiscard]] const ImAggregatorConfig& config() const noexcept { return config_; }

    /// 注入平台窗口聚焦适配器（Windows 宿主复用 ai_session::createWin32WindowFocusAdapter，单测可注入 mock）。
    void setWindowFocusAdapter(std::shared_ptr<ai_session::IWindowFocusAdapter> adapter);

    /// 接入一条 IM 通知消息：自动识别来源、校验开关、按会话聚合、执行防刷屏合并窗口策略。
    [[nodiscard]] IngestResult ingest(const ImMessageInput& input);

    /// 单会话标记已读。返回是否产生状态变化。
    bool markConversationRead(std::string_view conversationId);

    /// 全部会话标记已读。返回是否产生状态变化。
    bool markAllRead();

    /// 移除单个会话。
    bool removeConversation(std::string_view conversationId);

    /// 清理所有已读会话。返回清理的条目数。
    size_t clearRead();

    /// 清空全部会话。
    bool clearAll();

    /// 按会话 ID 一键回跳至对应 IM 窗口（复用 IWindowFocusAdapter）。
    [[nodiscard]] ai_session::WindowFocusResult focusConversation(std::string_view conversationId) const;

    /// 按 IM 来源一键回跳至对应 IM 窗口。
    [[nodiscard]] ai_session::WindowFocusResult focusSource(ImSource source,
                                                            std::string_view conversationHint = {}) const;

    /// 构建只读快照（未读优先，最新时间倒序，按当前隐私模式生成 displayPreview）。
    [[nodiscard]] ImSnapshot buildSnapshot() const;

    [[nodiscard]] std::optional<ImConversation> findConversation(std::string_view conversationId) const;
    [[nodiscard]] uint32_t totalUnread() const noexcept;
    [[nodiscard]] size_t conversationCount() const noexcept { return conversations_.size(); }
    [[nodiscard]] uint64_t revision() const noexcept { return revision_; }

private:
    ImAggregatorConfig config_{};
    std::shared_ptr<ai_session::IWindowFocusAdapter> windowFocusAdapter_;
    std::map<std::string, ImConversation, std::less<>> conversations_;
    uint64_t revision_ = 1;

    void pruneIfNeeded();
};

} // namespace island::im_aggregator
