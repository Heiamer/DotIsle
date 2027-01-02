#pragma once

#include "ai_session_dir_cache.h"
#include "ai_session_jsonl_tail.h"
#include "ai_session_poll_policy.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace island::ai_session {

enum class AgentKind {
    Claude,
    Codex,
    Gemini,
    Antigravity,
    Cursor,
};

enum class SessionStatus {
    Running,
    Thinking,
    ToolUse,
    WaitingApproval,
    Compacting,
    Stale,
};

enum class PromptKind {
    None,
    Permission,
    Question,
};

struct QuestionOption {
    std::string label;
    std::string description;

    bool operator==(const QuestionOption&) const = default;
};

struct AskQuestionItem {
    std::string header;
    std::string question;
    bool multiSelect = false;
    std::vector<QuestionOption> options;

    bool operator==(const AskQuestionItem&) const = default;
};

struct RunningProcess {
    uint32_t pid = 0;
    uint32_t parentPid = 0;
    std::string exeName;
    std::string commandLine;
    std::string windowTitle;
};

struct AiSession {
    std::string id;
    AgentKind agent = AgentKind::Claude;
    std::string agentId;       // "claude" | "codex" | "gemini" | "antigravity" | "cursor"
    std::string displayName;   // "Claude Code" | "Codex CLI" | "Gemini CLI" | "Antigravity" | "Cursor"
    std::string project;       // workspace/project folder name (if present)
    std::string gitBranch;     // git branch name (if present)
    SessionStatus status = SessionStatus::Running;
    std::string statusText;    // "running" | "thinking" | "tool_use" | "waiting_approval" | "compacting" | "stale"
    PromptKind promptKind = PromptKind::None;
    std::string currentTool;
    std::string approvalId;
    std::string approvalPrompt;
    std::string questionHeader;
    std::string questionText;
    std::vector<QuestionOption> options;
    std::vector<AskQuestionItem> questions;
    std::string rawToolInputJson;
    bool hookWaiting = false;
    std::string hookEventName;
    std::string pendingToken;
    size_t pendingCount = 0;
    std::filesystem::path sessionFile;
    std::filesystem::path responseFile;
    uint32_t pid = 0;
    uint32_t parentPid = 0;
    std::string windowTitle;
    int64_t lastActivitySec = 0;
    std::string lastFeedback;
    int64_t lastFeedbackAtSec = 0;
    bool approvalResolved = false;
    bool stale = false;
    int64_t pendingSinceSec = 0;

    bool operator==(const AiSession&) const = default;
};

struct Config {
    bool enabled = false;
    bool claude = true;
    bool codex = true;
    bool gemini = true;
    bool antigravity = false;
    bool cursor = false;
    int64_t activeWindowSec = 600;
    int64_t staleThresholdSec = 600;
    int64_t staleRetentionSec = 1800;
    int64_t approvalTimeoutSec = 300;
    bool allowApproval = true;
    bool jumpToWindow = true;

    bool operator==(const Config&) const = default;
};

struct SearchPaths {
    std::filesystem::path claudeRoot; // e.g. ~/.claude
    std::filesystem::path codexRoot;  // e.g. ~/.codex
    std::filesystem::path geminiRoot; // e.g. ~/.gemini
    std::filesystem::path dataDir;    // DotIsle Data dir for approval responses
};

struct ApprovalResult {
    bool ok = false;
    std::string sessionId;
    std::string action;
    std::string message;
    std::filesystem::path responseFile;
};

struct FocusResult {
    bool ok = false;
    std::string sessionId;
    uint32_t targetPid = 0;
    std::string message;
};

using ProcessProbe = std::function<std::vector<RunningProcess>()>;
using WindowFocusCallback = std::function<bool(uint32_t pid, uint32_t parentPid, const std::string& windowTitleHint)>;
using ApprovalCallback = std::function<bool(const AiSession& session, const std::string& action, const std::string& reply)>;

/// Strictly parses an ISO-8601 timestamp or Unix epoch (sec/ms) >= 2020-01-01T00:00:00Z.
/// NEVER falls back to current time. Returns std::nullopt on missing/invalid values.
std::optional<int64_t> parseStrictTimestampSec(std::string_view raw);
std::optional<int64_t> parseStrictEpochNumber(double raw);

/// Matches a running process against a specific AI coding agent.
bool processMatchesAgent(const RunningProcess& proc, AgentKind agent);

/// Default OS process probe (Win32 CreateToolhelp32Snapshot + EnumWindows on Windows).
std::vector<RunningProcess> defaultProcessProbe();

/// Default OS window focus & restore (Win32 ShowWindow(SW_RESTORE) + SetForegroundWindow on Windows).
bool defaultFocusWindow(uint32_t pid, uint32_t parentPid, const std::string& windowTitleHint);

/// Default search paths derived from environment variables (or DOTISLE_AI_SESSION_ROOT override).
SearchPaths defaultSearchPaths(const std::filesystem::path& dataDir = {});

std::string agentIdString(AgentKind agent);
std::string agentDisplayName(AgentKind agent);
std::string statusString(SessionStatus status);
std::string promptKindString(PromptKind kind);

/// 将 AI Agent 工具调用名与原始参数（JSON 或命令文本）翻译为精炼可读的活动描述（如「编辑 renderer.cpp」「运行 git status」）。
std::string describeToolActivity(std::string_view toolName, std::string_view rawInputJsonOrText = {});

/// 按 DotIsle 原生 AI 会话钩子协议生成各 Agent 标准 Hook 决策回复 JSON（绝不返回空串，避免上游 JSON 解析失败）。
std::string buildHookDecisionJson(const AiSession& session, std::string_view action, std::string_view reply);

class AiSessionTracker {
public:
    AiSessionTracker() = default;
    ~AiSessionTracker();

    AiSessionTracker(const AiSessionTracker&) = delete;
    AiSessionTracker& operator=(const AiSessionTracker&) = delete;

    void setConfig(const Config& cfg);
    Config config() const;

    void setSearchPaths(SearchPaths paths);
    void setProcessProbe(ProcessProbe probe);
    void setWindowFocusCallback(WindowFocusCallback cb);
    void setApprovalCallback(ApprovalCallback cb);

    /// 启动独立后台轮询线程（避免主线程同步扫盘与进程枚举阻塞 UI），变更时触发 onChanged 回调。
    void startBackground(std::function<void()> onChanged);
    /// 停止后台轮询线程。
    void stopBackground();
    /// 同步系统待机/挂起态（锁屏、全屏抑制、手动隐藏或禁用时挂起后台轮询，零周期唤醒）。
    void setSuspended(bool suspended);
    [[nodiscard]] bool isSuspended() const noexcept { return bgSuspended_.load(std::memory_order_acquire); }
    /// 唤醒后台线程立即执行一次探测（非阻塞），并重置空扫退避。
    void triggerAsyncPoll();

    /// 返回后台轮询线程实际唤醒迭代次数（供单测验证禁用态/挂起态零无效唤醒）。
    uint64_t bgLoopIterationsForTesting() const noexcept { return bgIterations_.load(std::memory_order_acquire); }
    /// 返回最近一次后台轮询计算的等待间隔毫秒数（供单测验证退避与重置）。
    uint32_t bgLastWaitMsForTesting() const noexcept { return bgLastWaitMs_.load(std::memory_order_acquire); }

    /// 返回增量目录扫描统计信息（供单测验证冷却期命中与 mtime 变更即时重扫）。
    IncrementalDirScanStats dirScanStatsForTesting() const {
        std::lock_guard lock(pollStateMutex_);
        return dirScanner_.stats();
    }

    /// 启动 Windows 命名管道实时阻塞 Hook 服务（默认 \\.\pipe\DotIsle.AgentHook），支持 Claude / Codex / Gemini / Antigravity 双向问答与审批。
    void startHookServer(std::wstring pipeName, std::function<void()> onChanged);
    /// 启动本机环回 127.0.0.1 HTTP Hook 服务（兼容 Claude Code 原生 type:"http" Hook，port=0 表示由系统分配临时端口）。
    bool startHttpHookServer(uint16_t port = 19876, std::string bearerToken = {});
    /// 注册本机 HTTP Hook 额度推送回调（处理 POST /quota 与 POST /hook/quota）。
    void setQuotaIngestHandler(std::function<size_t(std::string_view, int64_t)> handler) {
        std::lock_guard lock(mutex_);
        quotaIngestHandler_ = std::move(handler);
    }
    /// 停止本机 HTTP Hook 服务。
    void stopHttpHookServer();
    /// 返回当前实际监听的本机 HTTP Hook 端口（未启动时返回 0）。
    uint16_t httpHookPort() const noexcept { return httpHookPort_.load(std::memory_order_acquire); }
    /// 返回当前 HTTP Hook 鉴权 Bearer Token（未初始化时为空）。
    std::string httpHookToken() const;
    /// 返回当前 HTTP Hook 对应的 curl -K 认证配置文件路径（无数据目录时为空）。
    std::filesystem::path httpHookCurlConfigPath() const;
    /// 停止命名管道与 HTTP Hook 服务并向所有挂起连接优雅返回 "{}"。
    void stopHookServer();

    /// 跨平台可测钩子事件注入接口：解析原始钩子 JSON 并更新会话与挂起审批状态。
    /// 若事件为阻塞式审批/提问，返回非空 pending token；否则返回 std::nullopt 并将立即回复写入 immediateReply（默认为 "{}"）。
    std::optional<std::string> ingestHookPayload(std::string_view rawJson, int64_t nowSec, std::string* immediateReply = nullptr);

    /// 客户端断开或异常退出时按 token 安全回收挂起审批，返回是否确实清理了挂起状态。
    bool disconnectPendingHook(std::string_view sessionId, std::string_view token, int64_t nowSec);

    /// Polls running processes and local agent session files with strict dual verification.
    /// Returns true if the active session list changed compared to the previous poll.
    bool poll(int64_t nowSec);

    std::vector<AiSession> sessions() const;
    std::optional<AiSession> findSession(std::string_view sessionId) const;

    /// Executes an interactive approval action ("approve" | "reject" | "reply" | "handoff" | "cancel") for an active session.
    /// When expectedToken is provided (or captured from the active hook request), only the matching pending request is consumed.
    ApprovalResult respond(std::string_view sessionId,
                           std::string_view action,
                           std::string_view reply = {},
                           int64_t nowSec = 0,
                           std::string_view expectedToken = {});

    /// Brings the terminal/IDE window hosting the agent back to the foreground.
    FocusResult focusWindow(std::string_view sessionId);

    struct HttpHookClientSlot {
        static constexpr uintptr_t kInvalidSocket = ~static_cast<uintptr_t>(0);
        uint64_t id = 0;
        uint64_t generation = 0;
        std::mutex sockMtx;
        uintptr_t sock = kInvalidSocket;
        std::chrono::steady_clock::time_point acceptedAt{};
        std::atomic<bool> done{false};
        std::thread thread;

        template <typename ShutdownFn>
        bool shutdownSocket(ShutdownFn&& fn) {
            std::lock_guard lk(sockMtx);
            if (sock == kInvalidSocket) return false;
            fn(sock);
            return true;
        }

        template <typename CloseFn>
        bool closeSocket(CloseFn&& fn) {
            std::lock_guard lk(sockMtx);
            if (sock == kInvalidSocket) return false;
            const uintptr_t s = sock;
            sock = kInvalidSocket;
            fn(s);
            return true;
        }
    };

private:
    struct CachedParsedState {
        bool recognized = false;
        bool terminal = false;
        bool isSubagent = false;
        SessionStatus status = SessionStatus::Running;
        std::string currentTool;
        std::string approvalId;
        std::string approvalPrompt;
        std::string project;
        std::string gitBranch;
        std::string sessionId;
        int64_t timestampSec = 0;
    };

    struct CachedFileEntry {
        bool isJsonl = false;
        std::filesystem::file_time_type mtime{};
        uintmax_t fileSize = 0;
        JsonlTailCursor<CachedParsedState> jsonlCursor{};
        std::optional<AiSession> cachedTemplate;
    };

    mutable std::mutex mutex_;
    Config config_{};
    SearchPaths paths_{};
    bool customPaths_ = false;
    ProcessProbe processProbe_;
    WindowFocusCallback focusCallback_;
    ApprovalCallback approvalCallback_;
    std::function<size_t(std::string_view, int64_t)> quotaIngestHandler_;
    std::vector<AiSession> sessions_;
    std::vector<std::pair<std::string, std::string>> resolvedApprovals_; // (sessionId, approvalKey)
    std::vector<std::tuple<std::string, std::string, int64_t>> feedbackCache_; // (sessionId, feedback, atSec)

    mutable std::mutex pollStateMutex_;
    std::atomic<uint64_t> searchPathsEpoch_{0};
    uint64_t appliedSearchPathsEpoch_ = 0;
    std::unordered_map<std::wstring, CachedFileEntry> fileCache_;
    IncrementalDirScanner dirScanner_{};

    struct PendingHookRequest {
        std::string token;
        std::string sessionId;
        std::string toolUseId;
        std::string toolName;
        std::string inputSummary;
        AiSession session;
        int64_t createdAtSec = 0;
        bool decided = false;
        std::string responseJson;
        std::condition_variable cv;
        std::mutex mtx;
    };

    struct HookClientSlot {
        uint64_t id = 0;
        uint64_t generation = 0;
        void* pipe = nullptr;
        std::atomic<bool> done{false};
        std::thread thread;
    };

    void handleHookClient(HookClientSlot* slot);
    void handleHttpHookClient(HttpHookClientSlot* slot);
    void reapFinishedHttpClientsLocked();
    std::string allocateHookTokenLocked();
    void syncSessionFromPendingQueueLocked(AiSession& sess, const std::string& sid);
    void wakePendingRequests(std::vector<std::shared_ptr<PendingHookRequest>>& reqs, std::string_view responseJson = "{}");
    void reapFinishedHookClientsLocked();

    std::mutex bgMutex_;
    std::condition_variable_any bgCv_;
    uint64_t bgWakeEpoch_ = 0;
    std::atomic<bool> bgSuspended_{false};
    std::atomic<bool> bgHookEventPending_{false};
    std::atomic<bool> lastPollHadMatchedProcess_{false};
    std::atomic<uint32_t> bgLastWaitMs_{0};
    std::atomic<uint64_t> bgIterations_{0};
    std::jthread bgWorker_;

    std::wstring hookPipeName_;
    std::function<void()> hookOnChanged_;
    std::atomic<bool> hookStop_{false};
    std::atomic<uint64_t> hookGeneration_{0};
    void* hookStopEvent_ = nullptr;
    uint64_t nextHookToken_ = 0;
    uint64_t nextHookClientId_ = 0;
    std::thread hookAcceptThread_;
    std::mutex hookClientsMtx_;
    std::vector<std::unique_ptr<HookClientSlot>> hookClients_;

    std::atomic<bool> httpHookStop_{true};
    std::atomic<uint64_t> httpHookGeneration_{0};
    std::atomic<uint16_t> httpHookPort_{0};
    std::atomic<uintptr_t> httpListenSocket_{~static_cast<uintptr_t>(0)};
    uint64_t nextHttpClientId_ = 0;
    std::thread httpAcceptThread_;
    std::mutex httpClientsMtx_;
    std::vector<std::unique_ptr<HttpHookClientSlot>> httpClients_;
    mutable std::mutex httpAuthMtx_;
    std::string httpHookToken_;
    std::filesystem::path httpHookCurlConfigPath_;

    std::unordered_map<std::string, std::vector<std::shared_ptr<PendingHookRequest>>> pendingHooks_;
    std::unordered_map<std::string, AiSession> hookSessions_;
};

} // namespace island::ai_session
