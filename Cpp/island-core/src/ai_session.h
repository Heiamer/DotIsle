#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_session {

enum class AgentKind {
    Claude,
    Codex,
    Gemini,
};

enum class SessionStatus {
    Running,
    Thinking,
    ToolUse,
    WaitingApproval,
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
    std::string agentId;       // "claude" | "codex" | "gemini"
    std::string displayName;   // "Claude Code" | "Codex CLI" | "Gemini CLI"
    std::string project;       // workspace/project folder name (if present)
    SessionStatus status = SessionStatus::Running;
    std::string statusText;    // "running" | "thinking" | "tool_use" | "waiting_approval"
    std::string currentTool;
    std::string approvalId;
    std::string approvalPrompt;
    std::filesystem::path sessionFile;
    std::filesystem::path responseFile;
    uint32_t pid = 0;
    uint32_t parentPid = 0;
    std::string windowTitle;
    int64_t lastActivitySec = 0;
    std::string lastFeedback;
    int64_t lastFeedbackAtSec = 0;
    bool approvalResolved = false;

    bool operator==(const AiSession&) const = default;
};

struct Config {
    bool enabled = false;
    bool claude = true;
    bool codex = true;
    bool gemini = true;
    int64_t activeWindowSec = 600;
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

class AiSessionTracker {
public:
    AiSessionTracker() = default;

    void setConfig(const Config& cfg);
    Config config() const { return config_; }

    void setSearchPaths(SearchPaths paths);
    void setProcessProbe(ProcessProbe probe);
    void setWindowFocusCallback(WindowFocusCallback cb);
    void setApprovalCallback(ApprovalCallback cb);

    /// Polls running processes and local agent session files with strict dual verification.
    /// Returns true if the active session list changed compared to the previous poll.
    bool poll(int64_t nowSec);

    const std::vector<AiSession>& sessions() const { return sessions_; }
    std::optional<AiSession> findSession(std::string_view sessionId) const;

    /// Executes an interactive approval action ("approve" | "reject" | "reply") for an active session.
    ApprovalResult respond(std::string_view sessionId, std::string_view action, std::string_view reply = {}, int64_t nowSec = 0);

    /// Brings the terminal/IDE window hosting the agent back to the foreground.
    FocusResult focusWindow(std::string_view sessionId);

private:
    Config config_{};
    SearchPaths paths_{};
    bool customPaths_ = false;
    ProcessProbe processProbe_;
    WindowFocusCallback focusCallback_;
    ApprovalCallback approvalCallback_;
    std::vector<AiSession> sessions_;
    std::vector<std::pair<std::string, std::string>> resolvedApprovals_; // (sessionId, approvalId)
    std::vector<std::tuple<std::string, std::string, int64_t>> feedbackCache_; // (sessionId, feedback, atSec)
};

} // namespace island::ai_session
