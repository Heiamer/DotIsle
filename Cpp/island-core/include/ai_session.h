#pragma once

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace island::ai_session {

enum class SessionStatus {
    Running = 0,
    AwaitingApproval = 1,
    Completed = 2,
    Failed = 3,
    Idle = 4,
};

enum class SessionOrigin {
    Ipc = 0,
    WatchFile = 1,
    ClaudeCode = 2,
    Codex = 3,
    GeminiCli = 4,
};

/// 预留给 2B（交互式审批回写与一键回跳终端/IDE）的元数据。
struct ApprovalMeta {
    uint32_t pid = 0;
    uint64_t hwnd = 0;
    std::string approvalId;
    std::string prompt;
    std::string command;
    std::string workingDir;

    bool operator==(const ApprovalMeta&) const = default;
};

/// 与 AiQuotaMonitor 联动的额度摘要。
struct LinkedQuota {
    bool available = false;
    std::string provider;
    std::string displayName;
    double remainingPct = -1.0; // 0..100, -1 表示未知
    double fiveHourPct = -1.0;
    double weeklyPct = -1.0;
    std::string detail;

    bool operator==(const LinkedQuota&) const = default;
};

/// 统一实时 AI 会话数据模型（UTF-8，与 UI 完全解耦）。
struct Session {
    std::string id;
    std::string source;    // 如 "claude-code", "codex", "gemini-cli", "cursor", "custom"
    std::string provider;  // 归一化额度提供方键，如 "claude", "codex", "antigravity", "deepseek"
    std::string model;     // 如 "claude-sonnet-4-5", "gpt-5-codex", "gemini-2.5-pro"
    std::string workspace; // 工作区或项目名
    std::string title;     // 当前任务标题
    std::string stage;     // 当前执行阶段
    SessionStatus status = SessionStatus::Running;
    SessionOrigin origin = SessionOrigin::Ipc;
    int64_t startedAt = 0;   // Unix 秒
    int64_t updatedAt = 0;   // Unix 秒
    int64_t completedAt = 0; // 进入 Completed/Failed 的 Unix 秒
    int64_t elapsedSec = 0;  // 已耗时秒数
    double progress = -1.0;  // 0..100, <0 表示不定进度
    uint64_t inputTokens = 0;
    uint64_t outputTokens = 0;
    ApprovalMeta approval{};
    LinkedQuota quota{};
    bool acknowledged = false;
    bool dismissed = false;
    std::string originKey; // 文件来源路径或适配器键，用于自动回收

    bool operator==(const Session&) const = default;
};

struct MonitorConfig {
    bool enabled = true;
    std::string watchPath; // 空表示默认 <Data>/ai-sessions
    bool watchDirectoryEnabled = true;
    bool claudeCode = true;
    bool codex = true;
    bool geminiCli = true;
    bool notifyAwaitingApproval = true;
    bool notifyCompleted = true;
    bool notifyFailed = true;
    int autoHideCompletedSeconds = 300; // 0..3600, 0 表示不自动隐藏

    void clamp();
    bool operator==(const MonitorConfig&) const = default;
};

/// 状态变更提醒事件（由状态机产生，供灵动岛提醒与外部订阅者消费）。
struct StatusTransitionEvent {
    std::string sessionId;
    std::string source;
    std::string title;
    std::string stage;
    SessionStatus previousStatus = SessionStatus::Idle;
    SessionStatus currentStatus = SessionStatus::Running;
    int64_t timestamp = 0;
    ApprovalMeta approval{};
};

/// 从 AiQuotaMonitor 传入的轻量额度读数（解耦 WinRT/Win32）。
struct QuotaSummaryInput {
    std::string id;
    std::string provider;
    std::string name;
    std::string status;
    std::string detail;
    double fiveHourPct = -1.0;
    double weeklyPct = -1.0;
    double remainingPct = -1.0;
};

/// 按 provider 聚合的 Token 用量与额度联动摘要。
struct ProviderUsageSummary {
    std::string provider;
    std::string displayName;
    uint32_t activeSessions = 0;
    uint32_t totalSessions = 0;
    uint64_t inputTokens = 0;
    uint64_t outputTokens = 0;
    LinkedQuota quota{};
};

/// 审批决策记录（用于回写落盘与快照展示）。
struct ApprovalRecord {
    std::string sessionId;
    std::string approvalId;
    std::string decision; // "approve" | "reject"
    std::string reason;
    int64_t decidedAtMs = 0;
    std::string decisionFilePath;

    bool operator==(const ApprovalRecord&) const = default;
};

/// 审批决策提交结果。
struct ApprovalDecisionResult {
    bool success = false;
    std::string error;
    std::string decisionFilePath;
    ApprovalRecord record{};
};

/// 窗口回跳匹配策略。
enum class WindowFocusMatch {
    None = 0,
    Hwnd = 1,
    Pid = 2,
    ParentPid = 3,
    Title = 4,
    ProcessName = 5,
};

/// 窗口回跳请求（解耦平台 HWND/PID 实现）。
struct WindowFocusRequest {
    std::string sessionId;
    uint32_t pid = 0;
    uint64_t hwnd = 0;
    std::string workingDir;
    std::string workspace;
    std::string title;
    std::string source;
    std::vector<std::string> processNames;
};

/// 窗口回跳结构化结果。
struct WindowFocusResult {
    bool success = false;
    WindowFocusMatch matchedBy = WindowFocusMatch::None;
    uint64_t focusedHwnd = 0;
    uint32_t focusedPid = 0;
    std::string matchedTitle;
    std::string error;
};

/// 纯虚窗口回跳适配器接口（供 Windows Win32 宿主实现与跨平台单测 mock）。
class IWindowFocusAdapter {
public:
    virtual ~IWindowFocusAdapter() = default;
    [[nodiscard]] virtual WindowFocusResult focusWindow(const WindowFocusRequest& request) = 0;
};

/// 本机 AI Agent 进程存活探针接口（供 Windows Win32 宿主实现与跨平台单测注入）。
class IProcessLivenessProbe {
public:
    virtual ~IProcessLivenessProbe() = default;
    /// 检查指定 CLI 来源对应的本机 Agent 进程是否正在运行。
    [[nodiscard]] virtual bool isAgentRunning(SessionOrigin origin) const = 0;
    /// 检查指定 PID 进程是否存活。
    [[nodiscard]] virtual bool isPidRunning(uint32_t pid) const = 0;
};

/// 返回当前平台的默认系统进程存活探针（Windows 使用 Toolhelp32/OpenProcess，Linux 使用 /proc）。
[[nodiscard]] const IProcessLivenessProbe& defaultProcessLivenessProbe() noexcept;

/// 供多级回溯聚焦适配器消费的系统窗口探针接口（便于跨平台单测完整验证回溯顺序）。
struct WindowCandidateInfo {
    uint64_t hwnd = 0;
    uint32_t pid = 0;
    bool visible = false;
    bool minimized = false;
    std::string title;
    std::string processName;
};

class IWindowSystemProbe {
public:
    virtual ~IWindowSystemProbe() = default;
    [[nodiscard]] virtual std::optional<WindowCandidateInfo> inspectHwnd(uint64_t hwnd) const = 0;
    [[nodiscard]] virtual std::vector<WindowCandidateInfo> enumerateTopLevelWindows() const = 0;
    [[nodiscard]] virtual uint32_t queryParentPid(uint32_t pid) const = 0;
    [[nodiscard]] virtual bool activateWindow(uint64_t hwnd, bool restoreIfMinimized, std::string& outError) = 0;
};

/// 多级精准匹配窗口聚焦适配器（hwnd -> pid -> parent_pid 链 -> workingDir/title 标题匹配）。
class CascadingWindowFocusAdapter final : public IWindowFocusAdapter {
public:
    explicit CascadingWindowFocusAdapter(std::shared_ptr<IWindowSystemProbe> probe);
    [[nodiscard]] WindowFocusResult focusWindow(const WindowFocusRequest& request) override;

private:
    std::shared_ptr<IWindowSystemProbe> probe_;
};

/// 统一的 AI 会话 + 额度联动快照。
struct UnifiedSnapshot {
    std::vector<Session> sessions; // 已按优先级排序的可见会话
    uint32_t activeCount = 0;      // running + awaiting_approval
    uint32_t awaitingApprovalCount = 0;
    uint32_t unreadCount = 0;
    uint64_t totalInputTokens = 0;
    uint64_t totalOutputTokens = 0;
    std::vector<ProviderUsageSummary> providerUsage;
    std::vector<ApprovalRecord> recentApprovals;
};

/// 多源本地目录扫描路径（由宿主层注入，避免核心引擎直接依赖环境变量）。
struct ScanPaths {
    std::filesystem::path watchDir;
    std::filesystem::path claudeDir; // 如 %USERPROFILE%/.claude
    std::filesystem::path codexDir;  // 如 %CODEX_HOME% 或 %USERPROFILE%/.codex
    std::filesystem::path geminiDir; // 如 %USERPROFILE%/.gemini
};

/// 2B 事件与交互回调接口。
struct SessionCallbacks {
    std::function<void(const StatusTransitionEvent&)> onTransition;
    std::function<bool(std::string_view sessionId, std::string_view approvalId, bool approved, std::string_view note)>
        onApprovalDecision;
    std::function<bool(std::string_view sessionId, uint32_t pid, uint64_t hwnd, std::string_view workspace)>
        onFocusWindowRequested;
};

// ---------- 状态与格式工具 ----------

[[nodiscard]] std::string_view statusToString(SessionStatus status) noexcept;
[[nodiscard]] SessionStatus statusFromString(std::string_view text) noexcept;
[[nodiscard]] std::string_view statusLabelZh(SessionStatus status) noexcept;
[[nodiscard]] std::string_view originToString(SessionOrigin origin) noexcept;
[[nodiscard]] std::string_view windowFocusMatchToString(WindowFocusMatch match) noexcept;
[[nodiscard]] std::string sanitizeApprovalId(std::string_view approvalId);
[[nodiscard]] std::string formatApprovalDecisionJson(const ApprovalRecord& record);
[[nodiscard]] std::string inferProvider(std::string_view source, std::string_view model);
[[nodiscard]] std::string formatDurationShort(int64_t seconds);
[[nodiscard]] std::string formatTokenCount(uint64_t inputTokens, uint64_t outputTokens);
[[nodiscard]] int statusPriority(SessionStatus status, bool acknowledged) noexcept;
[[nodiscard]] bool canSessionFocusWindow(const Session& session) noexcept;
[[nodiscard]] bool matchesAgentProcessName(SessionOrigin origin, std::string_view processName) noexcept;
[[nodiscard]] bool matchesAgentCommandLine(SessionOrigin origin, std::string_view commandLine) noexcept;
[[nodiscard]] bool shouldShowOnIsland(const UnifiedSnapshot& snapshot) noexcept;

// ---------- 多源解析器（纯函数，可直接单元测试） ----------

/// 解析通用 JSON 状态文件内容（支持单个对象或 {"sessions":[...]} 数组）。
[[nodiscard]] std::vector<Session> parseGenericSessionJson(std::string_view jsonText,
                                                           SessionOrigin origin = SessionOrigin::WatchFile,
                                                           int64_t fallbackTimestampSec = 0);

/// 解析 Claude Code 本地会话文件（JSON 或 JSONL transcript）。
/// 严禁使用 nowSec 伪造缺失时间戳：缺少内容时间戳时仅回退到 fileMtimeSec（>0 时）。
[[nodiscard]] std::optional<Session> parseClaudeCodeSessionContent(std::string_view content,
                                                                   std::string_view fallbackId, int64_t nowSec = 0,
                                                                   int64_t fileMtimeSec = 0);

/// 解析 Codex 本地 rollout JSONL 文件。
/// 严禁使用 nowSec 伪造缺失时间戳：缺少内容时间戳时仅回退到 fileMtimeSec（>0 时）。
[[nodiscard]] std::optional<Session> parseCodexRolloutContent(std::string_view content, std::string_view fallbackId,
                                                              int64_t nowSec = 0, int64_t fileMtimeSec = 0);

/// 解析 Gemini CLI 本地会话 JSON 文件。
/// 严禁使用 nowSec 伪造缺失时间戳：缺少内容时间戳时仅回退到 fileMtimeSec（>0 时）。
[[nodiscard]] std::optional<Session> parseGeminiSessionContent(std::string_view content, std::string_view fallbackId,
                                                               int64_t nowSec = 0, int64_t fileMtimeSec = 0);

// ---------- 无共享状态后台扫描批次与工作线程 ----------

struct FileStamp {
    std::filesystem::file_time_type writeTime{};
    uintmax_t size = 0;
    bool operator==(const FileStamp&) const = default;
};

struct ScanBatch {
    int64_t scannedAtSec = 0;
    std::map<std::string, std::vector<Session>, std::less<>> updatedOrigins;
    std::set<std::string, std::less<>> seenKeys;
    bool valid = false;
};

/// 无共享状态的目录扫描与解析阶段（供后台线程调用，使用调用方私有 fileStamps 缓存）。
/// processProbe 为空时默认使用当前平台系统进程存活探针。
[[nodiscard]] ScanBatch collectScanBatch(const MonitorConfig& cfg, const ScanPaths& paths, int64_t nowSec,
                                         std::map<std::string, FileStamp, std::less<>>& fileStamps,
                                         const IProcessLivenessProbe* processProbe = nullptr);

class SessionScanWorker {
public:
    using ReadyCallback = std::function<void()>;
    using ScanHook = std::function<ScanBatch(const MonitorConfig&, const ScanPaths&, int64_t,
                                             std::map<std::string, FileStamp, std::less<>>&)>;

    SessionScanWorker() = default;
    ~SessionScanWorker();
    SessionScanWorker(const SessionScanWorker&) = delete;
    SessionScanWorker& operator=(const SessionScanWorker&) = delete;

    void start(MonitorConfig initialConfig, ScanPaths initialPaths, ReadyCallback onBatchReady = {},
               uint32_t intervalMs = 1500, ScanHook customScanner = {});
    void stop();
    void updateConfig(MonitorConfig nextConfig, ScanPaths nextPaths);
    void setProcessLivenessProbe(std::shared_ptr<IProcessLivenessProbe> probe);
    void requestRefresh();
    [[nodiscard]] std::optional<ScanBatch> takePendingBatch();
    [[nodiscard]] bool running() const noexcept { return thread_.joinable(); }

private:
    void run(uint32_t intervalMs, ReadyCallback onBatchReady, ScanHook customScanner);

    std::mutex controlLock_;
    std::condition_variable cv_;
    bool stopFlag_ = false;
    bool refreshRequested_ = false;
    bool configDirty_ = false;
    MonitorConfig config_{};
    ScanPaths paths_{};
    std::shared_ptr<IProcessLivenessProbe> processProbe_;

    std::mutex mailboxLock_;
    std::optional<ScanBatch> pendingBatch_;

    std::jthread thread_;
};

// ---------- 统一实时 AI 会话追踪引擎 ----------

class SessionTracker {
public:
    SessionTracker() = default;

    void setConfig(const MonitorConfig& cfg);
    [[nodiscard]] const MonitorConfig& config() const noexcept { return config_; }

    void setCallbacks(SessionCallbacks callbacks);

    /// 设置审批决策原子落盘目录（如 <Data>/ai-sessions/decisions）。
    void setDecisionDirectory(std::filesystem::path dir);
    [[nodiscard]] const std::filesystem::path& decisionDirectory() const noexcept { return decisionDir_; }

    /// 注入平台窗口聚焦适配器（Windows 宿主页使用 Win32 实现，单测可注入 mock）。
    void setWindowFocusAdapter(std::shared_ptr<IWindowFocusAdapter> adapter);

    /// 注入本机进程存活探针（默认使用当前平台系统探针，单测可注入 mock）。
    void setProcessLivenessProbe(std::shared_ptr<IProcessLivenessProbe> probe);

    /// 插入或更新会话（用于 IPC 上报与各源采集）。返回是否产生实质变化。
    bool upsert(Session session, int64_t nowSec);

    /// 移除指定会话。
    bool remove(std::string_view sessionId);

    /// 标记单个会话已读。
    bool acknowledge(std::string_view sessionId);

    /// 标记所有会话已读。
    bool acknowledgeAll();

    /// 忽略/隐藏指定会话（不再在岛体展示，直到该会话重新变为 Running/AwaitingApproval）。
    bool dismiss(std::string_view sessionId);

    /// 清理已超过 autoHideCompletedSeconds 的已完成/失败会话。返回是否有清理。
    bool pruneExpired(int64_t nowSec);

    /// 增量扫描本地状态目录与已启用的 CLI 适配器目录。返回是否有变化。
    bool scanSources(const ScanPaths& paths, int64_t nowSec);

    /// 在 IPC 线程纯内存合并后台采集完成的扫描批次，回收已删除文件会话并清理过期条目。
    bool applyScanBatch(ScanBatch batch);

    /// 取出并清空待发送的状态变更提醒事件。
    [[nodiscard]] std::vector<StatusTransitionEvent> drainTransitions();

    /// 2B：提交审批决策（校验状态/防重放、原子写入决策文件、触发回调并更新会话状态）。
    [[nodiscard]] ApprovalDecisionResult submitApprovalDecisionDetailed(std::string_view sessionId,
                                                                        std::string_view approvalId, bool approved,
                                                                        std::string_view reason = {},
                                                                        int64_t nowMs = 0);

    /// 2B 兼容简写：提交审批决策。
    bool submitApprovalDecision(std::string_view sessionId, bool approved, std::string_view note = {});

    /// 2B：请求回跳至会话所属终端/IDE 窗口，返回结构化命中策略与错误原因。
    [[nodiscard]] WindowFocusResult requestFocusWindowDetailed(std::string_view sessionId) const;

    /// 2B 兼容简写：请求回跳至会话所属终端/IDE 窗口。
    bool requestFocusWindow(std::string_view sessionId) const;

    /// 最近审批记录（按时间倒序，最多保留 20 条）。
    [[nodiscard]] const std::vector<ApprovalRecord>& recentApprovals() const noexcept { return recentApprovals_; }

    /// 构建融合 AI 额度与 Token 用量的统一快照。
    [[nodiscard]] UnifiedSnapshot buildUnifiedSnapshot(const std::vector<QuotaSummaryInput>& quotaInputs,
                                                       int64_t nowSec) const;

    [[nodiscard]] std::optional<Session> find(std::string_view sessionId) const;
    [[nodiscard]] size_t totalCount() const noexcept { return sessions_.size(); }
    [[nodiscard]] uint64_t revision() const noexcept { return revision_; }

private:
    MonitorConfig config_{};
    SessionCallbacks callbacks_{};
    std::filesystem::path decisionDir_;
    std::shared_ptr<IWindowFocusAdapter> windowFocusAdapter_;
    std::shared_ptr<IProcessLivenessProbe> processLivenessProbe_;
    std::map<std::string, Session, std::less<>> sessions_;
    std::vector<StatusTransitionEvent> pendingTransitions_;
    std::vector<ApprovalRecord> recentApprovals_;
    std::set<std::string, std::less<>> consumedApprovalIds_;
    std::map<std::string, FileStamp, std::less<>> fileStamps_;
    std::map<std::string, std::vector<std::string>, std::less<>> fileSessionIds_;
    uint64_t revision_ = 1;

    bool shouldNotify(SessionStatus status) const noexcept;
    void syncOriginFileSessions(const std::string& originKey, std::vector<Session> parsed, int64_t nowSec,
                                bool& changed);
};

} // namespace island::ai_session
