#pragma once

#include "im_aggregator.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace island::im_aggregator {

/// UIA 轻量抓取到的原始会话列表项（纯 UTF-8，无平台头文件依赖）。
struct UiaRawListItem {
    ImSource source = ImSource::Unknown;
    std::string name;                    // ListItem 的 UIA Name 属性
    std::vector<std::string> childTexts; // ListItem 下浅层 Text 子节点文本
    uint32_t pid = 0;
    uint64_t hwnd = 0;
};

/// 解析后的 IM 会话条目。
struct UiaParsedConversation {
    ImSource source = ImSource::Unknown;
    std::string conversation;
    std::string bodyPreview;
    uint32_t unreadCount = 0;
    uint32_t pid = 0;
    uint64_t hwnd = 0;

    bool operator==(const UiaParsedConversation&) const = default;
};

/// 根据进程名判断是否属于需要 UIA 轻量正文抓取的 IM 应用（微信 PC / 钉钉 / 飞书）。
[[nodiscard]] ImSource uiaSourceFromProcessName(std::string_view processName) noexcept;

/// 从单个 UIA ListItem 原始数据中解析会话名、消息正文与未读数（支持微信 PC / 钉钉 / 飞书常见布局）。
[[nodiscard]] std::optional<UiaParsedConversation> parseUiaListItem(const UiaRawListItem& raw);

/// 纯 C++23 增量变更检测器（Watermark / Diff）：
/// 记录每个 (source, conversation) 上一次观测到的 (unreadCount, bodyPreview)，
/// 仅在未读数增加或未读状态下正文发生变化时产出 ImMessageInput，绝不因定时轮询重复累加未读。
class UiaConversationTracker {
public:
    static constexpr size_t kMaxTrackedConversations = 256;

    /// 对比本轮 UIA 观测结果与历史水位，仅返回真正新增/变更的未读消息事件。
    [[nodiscard]] std::vector<ImMessageInput> diffAndCollect(const std::vector<UiaParsedConversation>& observed,
                                                             int64_t timestampSec);

    void clear();
    void clearSource(ImSource source);
    [[nodiscard]] size_t trackedCount() const noexcept { return watermarks_.size(); }

private:
    struct Watermark {
        ImSource source = ImSource::Unknown;
        uint32_t unreadCount = 0;
        std::string bodyPreview;
    };

    std::map<std::string, Watermark, std::less<>> watermarks_;
};

/// 后台轻量级 Windows UIA 正文抓取器（独立低优先级线程 + 节流 + 有界树遍历，防 UI 卡顿）。
/// 非 Windows 平台为空实现，确保跨平台编译与 Linux 单元测试零依赖。
class ImUiaBodyCapturer {
public:
    static constexpr int kDefaultPollIntervalMs = 2800;
    static constexpr int kMaxTreeDepth = 6;
    static constexpr int kMaxNodesPerWindow = 80;
    static constexpr size_t kMaxQueuedMessages = 64;

    ImUiaBodyCapturer() = default;
    ~ImUiaBodyCapturer();
    ImUiaBodyCapturer(const ImUiaBodyCapturer&) = delete;
    ImUiaBodyCapturer& operator=(const ImUiaBodyCapturer&) = delete;

    void start(const ImAggregatorConfig& initialConfig);
    void stop();
    void updateConfig(const ImAggregatorConfig& config);

    /// 由模型/主线程安全消费后台抓取到的增量 IM 消息。
    [[nodiscard]] std::vector<ImMessageInput> drainMessages();
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] uint64_t wakeupCountForTest() const noexcept;

private:
    void workerLoop(std::stop_token stopToken);

    mutable std::mutex configMutex_;
    ImAggregatorConfig config_{};
    uint64_t configGeneration_ = 0;
    std::condition_variable_any wakeCv_;

    std::mutex queueMutex_;
    std::deque<ImMessageInput> pendingMessages_;

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> wakeupCount_{0};
    std::jthread worker_;
};

} // namespace island::im_aggregator
