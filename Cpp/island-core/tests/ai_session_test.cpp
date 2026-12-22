#include "ai_session.h"
#include "ai_session_hooks.h"
#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace island::ai_session;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("dotisle_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(f));
    f << content;
}

SearchPaths makePaths(const fs::path& root) {
    SearchPaths sp;
    sp.claudeRoot = root / ".claude";
    sp.codexRoot = root / ".codex";
    sp.geminiRoot = root / ".gemini";
    sp.dataDir = root / "Data";
    return sp;
}

void testStrictTimestampParsing() {
    CHECK(!parseStrictTimestampSec("").has_value());
    CHECK(!parseStrictTimestampSec("not-a-time").has_value());
    CHECK(!parseStrictTimestampSec("0").has_value());
    CHECK(!parseStrictTimestampSec("-100").has_value());
    CHECK(!parseStrictTimestampSec("2018-05-01T12:00:00Z").has_value());
    CHECK(!parseStrictTimestampSec("1999-12-31T23:59:59Z").has_value());
    CHECK(!parseStrictEpochNumber(0.0).has_value());
    CHECK(!parseStrictEpochNumber(1000.0).has_value());

    auto t1 = parseStrictTimestampSec("2026-12-20T19:30:00Z");
    CHECK(t1.has_value());
    auto t2 = parseStrictTimestampSec("2026-12-20T21:30:00+02:00");
    CHECK(t2.has_value());
    CHECK(*t1 == *t2);

    auto tMs = parseStrictEpochNumber(static_cast<double>(*t1) * 1000.0);
    CHECK(tMs.has_value() && *tMs == *t1);
}

void testStaleAndDirtyFilesNeverAppearOnIsland() {
    TempDir tmp("dirty_stale");
    constexpr int64_t kNow = 1797795000LL; // 2026-12-20T19:30:00Z

    // Years-old Claude session
    writeFile(tmp.path / ".claude" / "projects" / "old-proj" / "ancient.jsonl",
              R"({"sessionId":"old1","timestamp":"2022-03-15T10:00:00Z","status":"running","cwd":"/work/old"})" "\n");
    // Missing timestamp Claude session (MUST NOT fall back to nowSec!)
    writeFile(tmp.path / ".claude" / "projects" / "notime" / "missing_ts.jsonl",
              R"({"sessionId":"notime","status":"running","cwd":"/work/notime"})" "\n");
    // Malformed JSON / empty / missing status
    writeFile(tmp.path / ".claude" / "projects" / "broken" / "corrupt.jsonl",
              "{broken json\n"
              R"({"sessionId":"nostatus","timestamp":"2026-12-20T19:29:50Z","cwd":"/work/nostatus"})" "\n");
    // Years-old Codex rollout
    writeFile(tmp.path / ".codex" / "sessions" / "2023" / "01" / "01" / "rollout-old.jsonl",
              R"({"timestamp":"2023-01-01T00:00:00Z","type":"running","payload":{"id":"cx-old"}})" "\n");
    // Years-old Gemini chat + completed Gemini chat
    writeFile(tmp.path / ".gemini" / "tmp" / "hash1" / "chats" / "session-old.json",
              R"({"sessionId":"gm-old","timestamp":"2024-06-01T08:00:00Z","status":"running"})");
    writeFile(tmp.path / ".gemini" / "tmp" / "hash2" / "chats" / "session-done.json",
              R"({"sessionId":"gm-done","timestamp":"2026-12-20T19:29:55Z","status":"completed"})");

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    tracker.setConfig(cfg);
    tracker.setSearchPaths(makePaths(tmp.path));
    // Even with ALL 3 agent processes alive, stale/corrupt/no-timestamp/completed files MUST yield 0 sessions!
    tracker.setProcessProbe([]() {
        return std::vector<RunningProcess>{
            {1001, 500, "claude.exe", "claude", "Windows Terminal"},
            {1002, 500, "codex.exe", "codex", "Windows Terminal"},
            {1003, 500, "gemini.exe", "gemini", "Windows Terminal"},
        };
    });

    tracker.poll(kNow);
    CHECK(tracker.sessions().empty());
}

void testFreshTimestampWithoutLiveProcessIsHidden() {
    TempDir tmp("no_live_proc");
    constexpr int64_t kNow = 1797795000LL; // 2026-12-20T19:30:00Z

    writeFile(tmp.path / ".claude" / "projects" / "demo" / "live.jsonl",
              R"({"sessionId":"s1","timestamp":"2026-12-20T19:29:50Z","status":"running","currentTool":"Bash","cwd":"C:/repo/DotIsle"})" "\n");
    writeFile(tmp.path / ".codex" / "sessions" / "2026" / "12" / "20" / "rollout-1.jsonl",
              R"({"sessionId":"c1","timestamp":"2026-12-20T19:29:55Z","status":"tool_use","currentTool":"Edit"})" "\n");

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    tracker.setConfig(cfg);
    tracker.setSearchPaths(makePaths(tmp.path));
    // Only unrelated processes running -> MUST NOT appear on island
    tracker.setProcessProbe([]() {
        return std::vector<RunningProcess>{
            {2001, 1, "explorer.exe", "explorer.exe", "Desktop"},
            {2002, 1, "node.exe", "node server.js", ""},
        };
    });

    tracker.poll(kNow);
    CHECK(tracker.sessions().empty());
}

void testLiveProcessLifecycleApprovalJumpAndAutoHideOnExit() {
    TempDir tmp("live_lifecycle");
    constexpr int64_t kNow = 1797795000LL; // 2026-12-20T19:30:00Z

    writeFile(tmp.path / ".claude" / "projects" / "dotisle" / "active.jsonl",
              R"({"sessionId":"sess-42","timestamp":"2026-12-20T19:29:55Z","status":"waiting_approval","currentTool":"Bash","approvalId":"apr-99","approvalPrompt":"Run cmake --build?","cwd":"C:/work/DotIsle"})" "\n");

    bool procAlive = true;
    uint32_t focusedPid = 0;
    uint32_t focusedParentPid = 0;
    std::string focusedTitle;
    std::string approvedAction;
    std::string approvedReply;

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    cfg.jumpToWindow = true;
    tracker.setConfig(cfg);
    tracker.setSearchPaths(makePaths(tmp.path));
    tracker.setProcessProbe([&]() {
        if (!procAlive) return std::vector<RunningProcess>{};
        return std::vector<RunningProcess>{
            {4000, 100, "WindowsTerminal.exe", "WindowsTerminal.exe", "DotIsle - Claude Code"},
            {4010, 4000, "node.exe", "node C:/npm/@anthropic-ai/claude-code/cli.js", ""},
        };
    });
    tracker.setWindowFocusCallback([&](uint32_t pid, uint32_t parentPid, const std::string& title) {
        focusedPid = pid;
        focusedParentPid = parentPid;
        focusedTitle = title;
        return true;
    });
    tracker.setApprovalCallback([&](const AiSession& s, const std::string& action, const std::string& reply) {
        CHECK(s.id == "claude-sess-42");
        CHECK(s.approvalId == "apr-99");
        approvedAction = action;
        approvedReply = reply;
        return true;
    });

    // 1. Live process + fresh active session -> appears on island
    CHECK(tracker.poll(kNow));
    CHECK(tracker.sessions().size() == 1);
    const auto s = tracker.sessions().front();
    CHECK(s.id == "claude-sess-42");
    CHECK(s.agent == AgentKind::Claude);
    CHECK(s.status == SessionStatus::WaitingApproval);
    CHECK(s.currentTool == "Bash");
    CHECK(s.project == "DotIsle");
    CHECK(s.pid == 4010);
    CHECK(s.parentPid == 4000);
    CHECK(s.windowTitle == "DotIsle - Claude Code");

    // 2. Jump back to window
    auto focusRes = tracker.focusWindow("claude-sess-42");
    CHECK(focusRes.ok);
    CHECK(focusedPid == 4010);
    CHECK(focusedParentPid == 4000);
    CHECK(focusedTitle == "DotIsle - Claude Code");

    // 3. Interactive approval
    auto approveRes = tracker.respond("claude-sess-42", "approve", "ok", kNow);
    CHECK(approveRes.ok);
    CHECK(approvedAction == "approve");
    CHECK(approvedReply == "ok");
    CHECK(!approveRes.responseFile.empty() && fs::is_regular_file(approveRes.responseFile));
    CHECK(tracker.sessions().front().status == SessionStatus::Running);
    CHECK(tracker.sessions().front().lastFeedback == "已批准");

    // 4. Re-poll with same approvalId stays resolved (no stale waiting_approval regression)
    tracker.poll(kNow + 2);
    CHECK(tracker.sessions().size() == 1);
    CHECK(tracker.sessions().front().status == SessionStatus::Running);

    // 5. Process exits -> MUST immediately clear and auto-hide on next poll!
    procAlive = false;
    CHECK(tracker.poll(kNow + 4));
    CHECK(tracker.sessions().empty());
    // Further actions on exited session fail cleanly
    CHECK(!tracker.focusWindow("claude-sess-42").ok);
    CHECK(!tracker.respond("claude-sess-42", "reject", "", kNow + 5).ok);
}

void testScriptHostProcessMatching() {
    // Plain node.exe (empty commandLine or unrelated script) MUST NEVER match any AI agent.
    RunningProcess nodeEmpty{6001, 100, "node.exe", "", ""};
    CHECK(!processMatchesAgent(nodeEmpty, AgentKind::Claude));
    CHECK(!processMatchesAgent(nodeEmpty, AgentKind::Codex));
    CHECK(!processMatchesAgent(nodeEmpty, AgentKind::Gemini));

    RunningProcess nodeServer{6002, 100, "node.exe", "node server.js", ""};
    CHECK(!processMatchesAgent(nodeServer, AgentKind::Claude));
    CHECK(!processMatchesAgent(nodeServer, AgentKind::Codex));
    CHECK(!processMatchesAgent(nodeServer, AgentKind::Gemini));

    RunningProcess nodeServerWin{6003, 100, "node.exe",
                                 R"("C:\Program Files\nodejs\node.exe" server.js --port 3000)", ""};
    CHECK(!processMatchesAgent(nodeServerWin, AgentKind::Claude));
    CHECK(!processMatchesAgent(nodeServerWin, AgentKind::Codex));
    CHECK(!processMatchesAgent(nodeServerWin, AgentKind::Gemini));

    RunningProcess bunUnrelated{6004, 100, "bun.exe", "bun run dev", ""};
    CHECK(!processMatchesAgent(bunUnrelated, AgentKind::Claude));
    CHECK(!processMatchesAgent(bunUnrelated, AgentKind::Codex));
    CHECK(!processMatchesAgent(bunUnrelated, AgentKind::Gemini));

    // Real Windows npm-installed Claude Code / Codex CLI / Gemini CLI command lines match ONLY their respective agent.
    RunningProcess nodeClaude{
        6010, 100, "node.exe",
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@anthropic-ai\claude-code\cli.js")",
        ""};
    CHECK(processMatchesAgent(nodeClaude, AgentKind::Claude));
    CHECK(!processMatchesAgent(nodeClaude, AgentKind::Codex));
    CHECK(!processMatchesAgent(nodeClaude, AgentKind::Gemini));

    RunningProcess nodeCodex{
        6011, 100, "node.exe",
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@openai\codex\bin\codex.js")",
        ""};
    CHECK(!processMatchesAgent(nodeCodex, AgentKind::Claude));
    CHECK(processMatchesAgent(nodeCodex, AgentKind::Codex));
    CHECK(!processMatchesAgent(nodeCodex, AgentKind::Gemini));

    RunningProcess nodeGemini{
        6012, 100, "node.exe",
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@google\gemini-cli\dist\index.js")",
        ""};
    CHECK(!processMatchesAgent(nodeGemini, AgentKind::Claude));
    CHECK(!processMatchesAgent(nodeGemini, AgentKind::Codex));
    CHECK(processMatchesAgent(nodeGemini, AgentKind::Gemini));

    // Also verify POSIX-style slashes and bun/deno hosts.
    RunningProcess bunCodex{6013, 100, "bun.exe", "bun /home/dev/.bun/node_modules/@openai/codex/dist/cli.js", ""};
    CHECK(!processMatchesAgent(bunCodex, AgentKind::Claude));
    CHECK(processMatchesAgent(bunCodex, AgentKind::Codex));
    CHECK(!processMatchesAgent(bunCodex, AgentKind::Gemini));

    RunningProcess denoGemini{6014, 100, "deno.exe", "deno run npm:@google/gemini-cli", ""};
    CHECK(!processMatchesAgent(denoGemini, AgentKind::Claude));
    CHECK(!processMatchesAgent(denoGemini, AgentKind::Codex));
    CHECK(processMatchesAgent(denoGemini, AgentKind::Gemini));
}

void testDisabledConfigClearsSessionsImmediately() {
    TempDir tmp("disabled_clear");
    constexpr int64_t kNow = 1797795000LL;
    writeFile(tmp.path / ".gemini" / "sessions" / "g1.json",
              R"({"sessionId":"g1","timestamp":"2026-12-20T19:29:58Z","status":"thinking"})");

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    tracker.setConfig(cfg);
    tracker.setSearchPaths(makePaths(tmp.path));
    tracker.setProcessProbe([]() {
        return std::vector<RunningProcess>{{5001, 1, "gemini.exe", "gemini", "Gemini"}};
    });

    CHECK(tracker.poll(kNow));
    CHECK(tracker.sessions().size() == 1);

    cfg.enabled = false;
    tracker.setConfig(cfg);
    CHECK(tracker.sessions().empty());
    CHECK(!tracker.poll(kNow + 1));
    CHECK(tracker.sessions().empty());
}

void testUntrustedResponseFilePathIsIgnored() {
    TempDir tmp("untrusted_response");
    constexpr int64_t kNow = 1797795000LL;
    fs::path evilPath = tmp.path / "evil_overwrite.txt";
    std::string evilEscaped = evilPath.generic_string();
    writeFile(tmp.path / ".claude" / "projects" / "sec" / "sec.jsonl",
              std::string(R"({"sessionId":"../evil.1","timestamp":"2026-12-20T19:29:55Z","status":"waiting_approval","approvalId":"a1","approvalPrompt":"Run?","responseFile":")") +
                  evilEscaped + R"("})" + "\n");

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);
    tracker.setSearchPaths(makePaths(tmp.path));
    tracker.setProcessProbe([]() {
        return std::vector<RunningProcess>{{7001, 1, "claude.exe", "claude", "Claude"}};
    });

    CHECK(tracker.poll(kNow));
    CHECK(tracker.sessions().size() == 1);
    const auto sid = tracker.sessions().front().id;
    auto res = tracker.respond(sid, "approve", "ok", kNow);
    CHECK(res.ok);
    CHECK(!fs::exists(evilPath));
    CHECK(!res.responseFile.empty() && fs::is_regular_file(res.responseFile));
    CHECK(res.responseFile.parent_path() == (tmp.path / "Data" / "ai-sessions" / "responses"));
}

void testAsyncHooksAutoDismissPendingApproval() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    // 1. PermissionRequest 挂起审批 -> 终端侧确认后收到 PostToolUse -> 立即关闭挂起审批卡
    const std::string permReq =
        R"({"hook_event_name":"PermissionRequest","session_id":"sync-1","tool_name":"Bash","tool_use_id":"tu-1","cwd":"C:/work/DotIsle","tool_input":{"command":"cmake --build ."}})";
    auto tok1 = tracker.ingestHookPayload(permReq, kNow);
    CHECK(tok1.has_value());
    auto s1 = tracker.findSession("claude-sync-1");
    CHECK(s1.has_value() && s1->hookWaiting && s1->status == SessionStatus::WaitingApproval);

    const std::string postTool =
        R"({"hook_event_name":"PostToolUse","session_id":"sync-1","tool_name":"Bash","tool_use_id":"tu-1","cwd":"C:/work/DotIsle"})";
    std::string reply;
    auto tokPost = tracker.ingestHookPayload(postTool, kNow + 2, &reply);
    CHECK(!tokPost.has_value());
    CHECK(reply == "{}");
    auto s1After = tracker.findSession("claude-sync-1");
    CHECK(s1After.has_value());
    CHECK(!s1After->hookWaiting);
    CHECK(s1After->status == SessionStatus::Running);
    CHECK(s1After->promptKind == PromptKind::None);
    CHECK(s1After->approvalResolved);

    // 2. 新审批挂起 -> 收到 UserPromptSubmit -> 立即消解挂起审批并切为思考态
    auto tok2 = tracker.ingestHookPayload(permReq, kNow + 5);
    CHECK(tok2.has_value());
    CHECK(tracker.findSession("claude-sync-1")->hookWaiting);
    auto tokPrompt = tracker.ingestHookPayload(
        R"({"hook_event_name":"UserPromptSubmit","session_id":"sync-1","cwd":"C:/work/DotIsle"})", kNow + 7);
    CHECK(!tokPrompt.has_value());
    auto s1Prompt = tracker.findSession("claude-sync-1");
    CHECK(s1Prompt.has_value() && !s1Prompt->hookWaiting && s1Prompt->status == SessionStatus::Thinking);

    // 3. 新审批挂起 -> 收到 Stop -> 立即消解审批并移除卡片（不留僵尸审批卡）
    auto tok3 = tracker.ingestHookPayload(permReq, kNow + 10);
    CHECK(tok3.has_value());
    CHECK(tracker.findSession("claude-sync-1")->hookWaiting);
    auto tokStop = tracker.ingestHookPayload(
        R"({"hook_event_name":"Stop","session_id":"sync-1","cwd":"C:/work/DotIsle"})", kNow + 12);
    CHECK(!tokStop.has_value());
    CHECK(!tracker.findSession("claude-sync-1").has_value());

    // 4. 纯状态机验证：PostToolUse / Stop / SessionEnd 均返回需唤醒的 dismissed token 与 "{}"
    hooks::HookStateMachine sm;
    auto evPerm = hooks::parseHookEventPayload(permReq, kNow);
    CHECK(evPerm.has_value() && evPerm->blocking);
    auto tr1 = sm.applyEvent(*evPerm, kNow);
    CHECK(tr1.blocking && !tr1.pendingToken.empty());

    auto evPost = hooks::parseHookEventPayload(postTool, kNow + 1);
    CHECK(evPost.has_value() && !evPost->blocking);
    auto tr2 = sm.applyEvent(*evPost, kNow + 1);
    CHECK(tr2.dismissed.has_value());
    CHECK(tr2.dismissed->token == tr1.pendingToken);
    CHECK(tr2.dismissed->replyJson == "{}");
    CHECK(sm.pending().empty());
}

void testTimeoutDisconnectAndHandoffFallback() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    cfg.approvalTimeoutSec = 10;
    tracker.setConfig(cfg);
    tracker.setProcessProbe([]() { return std::vector<RunningProcess>{}; });

    const std::string permReq =
        R"({"hook_event_name":"PermissionRequest","session_id":"fb-1","tool_name":"Bash","tool_input":{"command":"git status"}})";

    // 1. 交还终端（handoff）：返回 "{}" 且关闭待审批卡片
    auto tok1 = tracker.ingestHookPayload(permReq, kNow);
    CHECK(tok1.has_value());
    auto beforeHandoff = tracker.findSession("claude-fb-1");
    CHECK(beforeHandoff.has_value() && beforeHandoff->hookWaiting);
    CHECK(buildHookDecisionJson(*beforeHandoff, "handoff", "") == "{}");
    CHECK(buildHookDecisionJson(*beforeHandoff, "cancel", "") == "{}");
    auto handoffRes = tracker.respond("claude-fb-1", "handoff", "", kNow + 1);
    CHECK(handoffRes.ok);
    auto afterHandoff = tracker.findSession("claude-fb-1");
    CHECK(afterHandoff.has_value() && !afterHandoff->hookWaiting && afterHandoff->status == SessionStatus::Running);
    CHECK(afterHandoff->lastFeedback == "已交还终端");

    // 2. 审批超时：超过 approvalTimeoutSec 后 poll 自动回收，不留僵尸卡
    auto tok2 = tracker.ingestHookPayload(permReq, kNow + 20);
    CHECK(tok2.has_value());
    tracker.poll(kNow + 25);
    CHECK(tracker.findSession("claude-fb-1")->hookWaiting);
    tracker.poll(kNow + 31);
    auto afterTimeout = tracker.findSession("claude-fb-1");
    CHECK(afterTimeout.has_value() && !afterTimeout->hookWaiting);
    CHECK(afterTimeout->status == SessionStatus::Running);
    CHECK(afterTimeout->lastFeedback == "审批超时，已交还终端");

    // 3. 客户端断开：旧 token 绝不误删新挂起请求，匹配 token 立即清理
    auto tokOld = tracker.ingestHookPayload(permReq, kNow + 40);
    auto tokNew = tracker.ingestHookPayload(permReq, kNow + 41);
    CHECK(tokOld.has_value() && tokNew.has_value() && *tokOld != *tokNew);
    CHECK(!tracker.disconnectPendingHook("claude-fb-1", *tokOld, kNow + 42));
    CHECK(tracker.findSession("claude-fb-1")->hookWaiting);
    CHECK(tracker.disconnectPendingHook("claude-fb-1", *tokNew, kNow + 43));
    auto afterDisc = tracker.findSession("claude-fb-1");
    CHECK(afterDisc.has_value() && !afterDisc->hookWaiting && afterDisc->status == SessionStatus::Running);
}

void testPreToolUseAskUserQuestionAndDirtyPayloads() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    // 1. PreToolUse 携带 AskUserQuestion 多选项（超过 6 项自动安全截断至 6 项）
    const std::string preToolAsk =
        R"({"hook_event_name":"PreToolUse","session_id":"ask-1","tool_name":"AskUserQuestion","cwd":"C:/work/DotIsle",)"
        R"("tool_input":{"questions":[{"header":"构建目标","question":"请选择本次发布构建配置？","options":[)"
        R"({"label":"Release x64","description":"正式优化版本"},)"
        R"({"label":"Debug ASan","description":"内存检测版本"},)"
        R"({"label":"RelWithDebInfo","description":"带符号发布"},)"
        R"({"label":"MinSizeRel","description":"最小体积"},)"
        R"({"label":"Profile","description":"性能采样"},)"
        R"({"label":"Canary","description":"灰度通道"},)"
        R"({"label":"OverflowOption","description":"超出上限应忽略"}]}]}})";

    auto tokAsk = tracker.ingestHookPayload(preToolAsk, kNow);
    CHECK(tokAsk.has_value());
    auto askSess = tracker.findSession("claude-ask-1");
    CHECK(askSess.has_value());
    CHECK(askSess->hookWaiting);
    CHECK(askSess->promptKind == PromptKind::Question);
    CHECK(askSess->hookEventName == "PreToolUse");
    CHECK(askSess->questionHeader == "构建目标");
    CHECK(askSess->questionText == "请选择本次发布构建配置？");
    CHECK(askSess->options.size() == hooks::kMaxQuestionOptions);
    CHECK(askSess->options[0].label == "Release x64");

    // 校验 PreToolUse 通道标准决策 JSON 格式
    const std::string decision = buildHookDecisionJson(*askSess, "reply", "Release x64");
    CHECK(decision.find("\"hookEventName\":\"PreToolUse\"") != std::string::npos);
    CHECK(decision.find("\"permissionDecision\":\"allow\"") != std::string::npos);
    CHECK(decision.find("\"updatedInput\":{\"answers\":{\"请选择本次发布构建配置？\":\"Release x64\"}}") != std::string::npos);

    // 取消选择应安全回退 "{}" 并关闭提问卡片
    CHECK(buildHookDecisionJson(*askSess, "cancel", "") == "{}");
    auto cancelRes = tracker.respond("claude-ask-1", "cancel", "", kNow + 1);
    CHECK(cancelRes.ok);
    CHECK(!tracker.findSession("claude-ask-1")->hookWaiting);

    // 2. 普通 PreToolUse（非 AskUserQuestion）绝不误阻塞终端
    const std::string normalPreTool =
        R"({"hook_event_name":"PreToolUse","session_id":"ask-1","tool_name":"Read","tool_input":{"file_path":"README.md"}})";
    auto tokNormal = tracker.ingestHookPayload(normalPreTool, kNow + 2);
    CHECK(!tokNormal.has_value());
    auto afterNormal = tracker.findSession("claude-ask-1");
    CHECK(afterNormal.has_value() && !afterNormal->hookWaiting && afterNormal->status == SessionStatus::ToolUse);

    // 3. 超长 UTF-8 中文文本安全截断（不得破坏 UTF-8 字节边界）
    std::string longZh;
    for (int i = 0; i < 150; ++i) longZh += "中文测试";
    std::string truncated = hooks::truncateUtf8Safe(longZh, 64);
    CHECK(truncated.size() <= 64);
    CHECK(truncated.ends_with("..."));
    // 验证截断结果合法 UTF-8（首字节与续字节匹配）
    for (size_t i = 0; i < truncated.size();) {
        unsigned char c = static_cast<unsigned char>(truncated[i]);
        size_t len = 1;
        if ((c & 0x80u) == 0x00u) len = 1;
        else if ((c & 0xE0u) == 0xC0u) len = 2;
        else if ((c & 0xF0u) == 0xE0u) len = 3;
        else if ((c & 0xF8u) == 0xF0u) len = 4;
        else CHECK(false);
        CHECK(i + len <= truncated.size());
        for (size_t j = 1; j < len; ++j) {
            CHECK((static_cast<unsigned char>(truncated[i + j]) & 0xC0u) == 0x80u);
        }
        i += len;
    }

    // 4. 恶意畸形 JSON / 过深嵌套 / 非法字段类型：安全拒绝且不破坏现有活跃会话
    std::string deepJson(40, '{');
    deepJson += std::string(40, '}');
    CHECK(!hooks::parseHookEventPayload("", kNow).has_value());
    CHECK(!hooks::parseHookEventPayload("{broken", kNow).has_value());
    CHECK(!hooks::parseHookEventPayload("[1,2,3]", kNow).has_value());
    CHECK(!hooks::parseHookEventPayload(deepJson, kNow).has_value());
    CHECK(!tracker.ingestHookPayload("{malformed", kNow + 3).has_value());
    // 非法字段类型的 AskUserQuestion 仍应安全解析而不崩溃
    const std::string dirtyAsk =
        R"({"hook_event_name":"PreToolUse","session_id":"dirty-ask","tool_name":"AskUserQuestion","tool_input":{"questions":[123,{"question":"有效问题","options":"not-an-array"}]}})";
    auto dirtyEv = hooks::parseHookEventPayload(dirtyAsk, kNow + 4);
    CHECK(dirtyEv.has_value() && dirtyEv->blocking && dirtyEv->isQuestion);
    CHECK(dirtyEv->questionText == "有效问题");
    CHECK(dirtyEv->options.empty());
    // 先前活跃会话未被畸形包破坏
    CHECK(tracker.findSession("claude-ask-1").has_value());
}

void testContextCompactionHooks() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    tracker.setConfig(cfg);

    // 挂起审批期间进入 PreCompact：自动消解旧审批并进入 Compacting
    auto tok = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"cmp-1","tool_name":"Edit","cwd":"C:/work/DotIsle"})",
        kNow);
    CHECK(tok.has_value());
    CHECK(tracker.findSession("claude-cmp-1")->status == SessionStatus::WaitingApproval);

    auto tokPre = tracker.ingestHookPayload(
        R"({"hook_event_name":"PreCompact","session_id":"cmp-1","cwd":"C:/work/DotIsle"})", kNow + 2);
    CHECK(!tokPre.has_value());
    auto sCompacting = tracker.findSession("claude-cmp-1");
    CHECK(sCompacting.has_value());
    CHECK(!sCompacting->hookWaiting);
    CHECK(sCompacting->status == SessionStatus::Compacting);
    CHECK(sCompacting->statusText == "compacting");

    auto tokPost = tracker.ingestHookPayload(
        R"({"hook_event_name":"PostCompact","session_id":"cmp-1","cwd":"C:/work/DotIsle"})", kNow + 8);
    CHECK(!tokPost.has_value());
    auto sRestored = tracker.findSession("claude-cmp-1");
    CHECK(sRestored.has_value());
    CHECK(sRestored->status == SessionStatus::Running);
    CHECK(sRestored->statusText == "running");
    CHECK(sRestored->currentTool.empty());
}

void testTenMinuteStaleRunningDegradationNoFakeTimestamps() {
    constexpr int64_t kStart = 1797795000LL; // 2026-12-20T19:30:00Z

    // 1. 纯函数边界：<=600s Active，601..1800s StaleDegraded，>1800s Expired，历史多年/缺失时间 Invalid
    CHECK(hooks::evaluateRunningFreshness(0, kStart) == hooks::FreshnessState::Invalid);
    CHECK(hooks::evaluateRunningFreshness(1500000000LL, kStart) == hooks::FreshnessState::Invalid);
    CHECK(hooks::evaluateRunningFreshness(kStart, kStart) == hooks::FreshnessState::Active);
    CHECK(hooks::evaluateRunningFreshness(kStart, kStart + 600) == hooks::FreshnessState::Active);
    CHECK(hooks::evaluateRunningFreshness(kStart, kStart + 601) == hooks::FreshnessState::StaleDegraded);
    CHECK(hooks::evaluateRunningFreshness(kStart, kStart + 1800) == hooks::FreshnessState::StaleDegraded);
    CHECK(hooks::evaluateRunningFreshness(kStart, kStart + 1801) == hooks::FreshnessState::Expired);

    // 2. Hook 运行中会话超过 10 分钟无新心跳 -> 自动降级黄灯 Stale，严禁伪造刷新 lastActivitySec
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    tracker.setConfig(cfg);
    tracker.setProcessProbe([]() { return std::vector<RunningProcess>{}; });

    tracker.ingestHookPayload(
        R"({"hook_event_name":"PreToolUse","session_id":"stale-1","tool_name":"Bash","cwd":"C:/work/DotIsle"})",
        kStart);
    tracker.poll(kStart + 599);
    auto active = tracker.findSession("claude-stale-1");
    CHECK(active.has_value() && active->status == SessionStatus::ToolUse && !active->stale);
    CHECK(active->lastActivitySec == kStart);

    // 超过 10 分钟（601s）-> 黄灯降级，且 lastActivitySec 保持真实原始时间 kStart
    tracker.poll(kStart + 601);
    auto degraded = tracker.findSession("claude-stale-1");
    CHECK(degraded.has_value());
    CHECK(degraded->status == SessionStatus::Stale);
    CHECK(degraded->statusText == "stale");
    CHECK(degraded->stale);
    CHECK(degraded->lastActivitySec == kStart);

    // 收到真实新事件 -> 恢复活跃态并更新为真实新时间
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"stale-1","tool_name":"Bash","cwd":"C:/work/DotIsle"})",
        kStart + 700);
    tracker.poll(kStart + 705);
    auto recovered = tracker.findSession("claude-stale-1");
    CHECK(recovered.has_value() && recovered->status == SessionStatus::Running && !recovered->stale);
    CHECK(recovered->lastActivitySec == kStart + 700);

    // 超过 30 分钟留存窗口（1801s）-> 彻底清理，不留陈旧脏卡
    tracker.poll(kStart + 700 + 1801);
    CHECK(!tracker.findSession("claude-stale-1").has_value());

    // 3. 文件型会话同样遵循 10 分钟黄灯降级与多年历史文件彻底过滤
    TempDir tmp("stale_file_degrade");
    writeFile(tmp.path / ".claude" / "projects" / "live" / "sess.jsonl",
              R"({"sessionId":"file-stale","timestamp":"2026-12-20T19:30:00Z","status":"running","cwd":"C:/work/DotIsle"})" "\n");
    writeFile(tmp.path / ".claude" / "projects" / "ancient" / "old2021.jsonl",
              R"({"sessionId":"old2021","timestamp":"2021-06-01T12:00:00Z","status":"running","cwd":"C:/work/Old"})" "\n");
    writeFile(tmp.path / ".claude" / "projects" / "notime" / "dirty.jsonl",
              R"({"sessionId":"dirty-notime","status":"running","cwd":"C:/work/Dirty"})" "\n");

    tracker.setSearchPaths(makePaths(tmp.path));
    tracker.setProcessProbe([]() {
        return std::vector<RunningProcess>{{8801, 1, "claude.exe", "claude", "DotIsle"}};
    });
    tracker.poll(kStart + 650);
    CHECK(tracker.sessions().size() == 1);
    const auto fsSess = tracker.sessions().front();
    CHECK(fsSess.id == "claude-file-stale");
    CHECK(fsSess.status == SessionStatus::Stale);
    CHECK(fsSess.stale);
    CHECK(fsSess.lastActivitySec == kStart);
}

} // namespace

int main() {
    testStrictTimestampParsing();
    testStaleAndDirtyFilesNeverAppearOnIsland();
    testFreshTimestampWithoutLiveProcessIsHidden();
    testLiveProcessLifecycleApprovalJumpAndAutoHideOnExit();
    testScriptHostProcessMatching();
    testDisabledConfigClearsSessionsImmediately();
    testUntrustedResponseFilePathIsIgnored();
    testAsyncHooksAutoDismissPendingApproval();
    testTimeoutDisconnectAndHandoffFallback();
    testPreToolUseAskUserQuestionAndDirtyPayloads();
    testContextCompactionHooks();
    testTenMinuteStaleRunningDegradationNoFakeTimestamps();
#ifdef _WIN32
    // 13. DotIsle 原生 AI 会话钩子协议 & Windows 命名管道实时双向问答/异步消解/断管 E2E 测试
    {
        // 13.1 协议生成断言
        AiSession claudeQ;
        claudeQ.agent = AgentKind::Claude;
        claudeQ.promptKind = PromptKind::Question;
        claudeQ.questionText = "Which state library?";
        auto qJson = buildHookDecisionJson(claudeQ, "reply", "Zustand");
        CHECK(qJson.find("\"hookEventName\":\"PermissionRequest\"") != std::string::npos);
        CHECK(qJson.find("\"behavior\":\"allow\"") != std::string::npos);
        CHECK(qJson.find("\"updatedInput\":{\"answers\":{\"Which state library?\":\"Zustand\"}}") != std::string::npos);

        AiSession agyPerm;
        agyPerm.agent = AgentKind::Antigravity;
        agyPerm.promptKind = PromptKind::Permission;
        auto agyJson = buildHookDecisionJson(agyPerm, "reject", "unsafe");
        CHECK(agyJson == "{\"decision\":\"deny\",\"reason\":\"unsafe\"}");

        // 13.2 真实 Windows Named Pipe 阻塞式 AskUserQuestion（含 PermissionRequest 与 PreToolUse）双向回环
        AiSessionTracker hookTracker;
        Config hcfg;
        hcfg.enabled = true;
        hcfg.allowApproval = true;
        hookTracker.setConfig(hcfg);

        const std::wstring testPipe = L"\\\\.\\pipe\\DotIsle.AgentHook.Test." + std::to_wstring(GetCurrentProcessId());
        std::atomic<int> changedCount{0};
        hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
        Sleep(80);

        auto connectPipe = [&]() -> HANDLE {
            HANDLE p = INVALID_HANDLE_VALUE;
            for (int i = 0; i < 40 && p == INVALID_HANDLE_VALUE; ++i) {
                p = CreateFileW(testPipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (p == INVALID_HANDLE_VALUE) Sleep(25);
            }
            return p;
        };

        std::string clientReceived;
        std::thread clientThread([&] {
            HANDLE p = connectPipe();
            if (p == INVALID_HANDLE_VALUE) return;
            const std::string payload =
                "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-qa-1\",\"tool_name\":\"AskUserQuestion\","
                "\"cwd\":\"C:/work/web-app\",\"tool_input\":{\"questions\":[{\"header\":\"状态管理\","
                "\"question\":\"仪表盘应该用哪个状态管理库?\",\"options\":["
                "{\"label\":\"Zustand\",\"description\":\"轻量 Hook 式\"},"
                "{\"label\":\"Redux Toolkit\",\"description\":\"结构化 slice\"},"
                "{\"label\":\"React Context\",\"description\":\"内置方案\"}]}]},"
                "\"_edge\":{\"v\":1,\"source\":\"claude\",\"waits\":true}}\n";
            DWORD written = 0;
            WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            char buf[4096]{};
            DWORD rd = 0;
            while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                clientReceived.append(buf, rd);
            }
            CloseHandle(p);
        });

        // 等待命名管道服务端解析出阻塞中的问答会话
        std::optional<AiSession> activeQ;
        for (int i = 0; i < 80 && !activeQ; ++i) {
            auto found = hookTracker.findSession("claude-s-qa-1");
            if (found && found->hookWaiting) activeQ = found;
            else Sleep(20);
        }
        CHECK(activeQ.has_value());
        CHECK(activeQ->promptKind == PromptKind::Question);
        CHECK(activeQ->questionHeader == "状态管理");
        CHECK(activeQ->options.size() == 3 && activeQ->options[0].label == "Zustand");

        // 模拟用户在灵动岛点击选项 1（Zustand）
        auto r = hookTracker.respond("claude-s-qa-1", "reply", "Zustand");
        CHECK(r.ok);
        clientThread.join();
        CHECK(clientReceived.find("\"answers\":{\"仪表盘应该用哪个状态管理库?\":\"Zustand\"}") != std::string::npos);

        // 13.3 真实 Named Pipe：PreToolUse AskUserQuestion 点选回传标准 PreToolUse 决策
        std::string preToolReceived;
        std::thread preToolClient([&] {
            HANDLE p = connectPipe();
            if (p == INVALID_HANDLE_VALUE) return;
            const std::string payload =
                "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-qa-2\",\"tool_name\":\"AskUserQuestion\","
                "\"cwd\":\"C:/work/DotIsle\",\"tool_input\":{\"questions\":[{\"header\":\"通道\","
                "\"question\":\"选择测试通道?\",\"options\":[{\"label\":\"Stable\"},{\"label\":\"Beta\"}]}]}}\n";
            DWORD written = 0;
            WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            char buf[4096]{};
            DWORD rd = 0;
            while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                preToolReceived.append(buf, rd);
            }
            CloseHandle(p);
        });
        std::optional<AiSession> activePreQ;
        for (int i = 0; i < 80 && !activePreQ; ++i) {
            auto found = hookTracker.findSession("claude-s-qa-2");
            if (found && found->hookWaiting) activePreQ = found;
            else Sleep(20);
        }
        CHECK(activePreQ.has_value() && activePreQ->hookEventName == "PreToolUse");
        CHECK(hookTracker.respond("claude-s-qa-2", "reply", "Beta").ok);
        preToolClient.join();
        CHECK(preToolReceived.find("\"hookEventName\":\"PreToolUse\"") != std::string::npos);
        CHECK(preToolReceived.find("\"answers\":{\"选择测试通道?\":\"Beta\"}") != std::string::npos);

        // 13.4 真实 Named Pipe：终端确认后收到异步 PostToolUse，立即唤醒挂起管道返回 "{}" 并关闭审批卡
        std::string dismissedReceived;
        std::thread blockedPermClient([&] {
            HANDLE p = connectPipe();
            if (p == INVALID_HANDLE_VALUE) return;
            const std::string payload =
                "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-sync-pipe\",\"tool_name\":\"Bash\","
                "\"tool_input\":{\"command\":\"ctest\"}}\n";
            DWORD written = 0;
            WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            char buf[1024]{};
            DWORD rd = 0;
            while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                dismissedReceived.append(buf, rd);
            }
            CloseHandle(p);
        });
        bool waitingSync = false;
        for (int i = 0; i < 80 && !waitingSync; ++i) {
            auto found = hookTracker.findSession("claude-s-sync-pipe");
            if (found && found->hookWaiting) waitingSync = true;
            else Sleep(20);
        }
        CHECK(waitingSync);
        // 通过第二条管道发送异步 PostToolUse
        {
            HANDLE p2 = connectPipe();
            CHECK(p2 != INVALID_HANDLE_VALUE);
            const std::string postPayload =
                "{\"hook_event_name\":\"PostToolUse\",\"session_id\":\"s-sync-pipe\",\"tool_name\":\"Bash\"}\n";
            DWORD written = 0;
            WriteFile(p2, postPayload.data(), static_cast<DWORD>(postPayload.size()), &written, nullptr);
            char buf[256]{};
            DWORD rd = 0;
            ReadFile(p2, buf, sizeof(buf), &rd, nullptr);
            CloseHandle(p2);
        }
        blockedPermClient.join();
        CHECK(dismissedReceived == "{}");
        auto afterSync = hookTracker.findSession("claude-s-sync-pipe");
        CHECK(afterSync.has_value() && !afterSync->hookWaiting && afterSync->status == SessionStatus::Running);

        // 13.5 真实 Named Pipe：客户端提前断管 -> 服务端主动感知并清除僵尸审批卡
        {
            HANDLE p3 = connectPipe();
            CHECK(p3 != INVALID_HANDLE_VALUE);
            const std::string payload =
                "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-drop-pipe\",\"tool_name\":\"Bash\"}\n";
            DWORD written = 0;
            WriteFile(p3, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            bool waitingDrop = false;
            for (int i = 0; i < 80 && !waitingDrop; ++i) {
                auto found = hookTracker.findSession("claude-s-drop-pipe");
                if (found && found->hookWaiting) waitingDrop = true;
                else Sleep(20);
            }
            CHECK(waitingDrop);
            // 客户端突然退出/关闭管道
            CloseHandle(p3);
        }
        bool clearedAfterDrop = false;
        for (int i = 0; i < 80 && !clearedAfterDrop; ++i) {
            auto found = hookTracker.findSession("claude-s-drop-pipe");
            if (!found || !found->hookWaiting) clearedAfterDrop = true;
            else Sleep(25);
        }
        CHECK(clearedAfterDrop);

        hookTracker.stopHookServer();
    }
#endif

    std::printf("ai_session_test: ALL 13 TEST GROUPS PASSED\n");
    return 0;
}
