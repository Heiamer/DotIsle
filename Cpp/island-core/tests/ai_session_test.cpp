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

    // 3. 新审批挂起 -> 收到 Stop -> 消解审批并保留空闲会话；仅 SessionEnd 才删除会话
    auto tok3 = tracker.ingestHookPayload(permReq, kNow + 10);
    CHECK(tok3.has_value());
    CHECK(tracker.findSession("claude-sync-1")->hookWaiting);
    auto tokStop = tracker.ingestHookPayload(
        R"({"hook_event_name":"Stop","session_id":"sync-1","cwd":"C:/work/DotIsle"})", kNow + 12);
    CHECK(!tokStop.has_value());
    auto afterStop = tracker.findSession("claude-sync-1");
    CHECK(afterStop.has_value());
    CHECK(!afterStop->hookWaiting);
    CHECK(afterStop->status == SessionStatus::Running);
    auto tokEnd = tracker.ingestHookPayload(
        R"({"hook_event_name":"SessionEnd","session_id":"sync-1","cwd":"C:/work/DotIsle"})", kNow + 13);
    CHECK(!tokEnd.has_value());
    CHECK(!tracker.findSession("claude-sync-1").has_value());

    // 4. 纯状态机验证：PostToolUse（匹配 tool_use_id）/ SessionEnd 返回需唤醒的 dismissed token 与 "{}"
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

    // 3. 客户端断开：并行挂起队列按 token 精确清理，断开首个后自动推进第二个，不误伤其他请求
    auto tokFirst = tracker.ingestHookPayload(permReq, kNow + 40);
    auto tokSecond = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"fb-1","tool_name":"Read","tool_input":{"file_path":"a.txt"}})",
        kNow + 41);
    CHECK(tokFirst.has_value() && tokSecond.has_value() && *tokFirst != *tokSecond);
    CHECK(tracker.findSession("claude-fb-1")->pendingCount == 2);
    CHECK(!tracker.disconnectPendingHook("claude-fb-1", "hook-req-nonexistent", kNow + 42));
    CHECK(tracker.disconnectPendingHook("claude-fb-1", *tokFirst, kNow + 42));
    auto afterFirstDisc = tracker.findSession("claude-fb-1");
    CHECK(afterFirstDisc.has_value() && afterFirstDisc->hookWaiting && afterFirstDisc->pendingToken == *tokSecond);
    CHECK(afterFirstDisc->currentTool == "Read");
    CHECK(tracker.disconnectPendingHook("claude-fb-1", *tokSecond, kNow + 43));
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

    // 1. PreToolUse 携带 AskUserQuestion 多选项（wire 层完整保留全部 7 项原文与原始 tool_input）
    const std::string preToolAsk =
        R"({"hook_event_name":"PreToolUse","session_id":"ask-1","tool_name":"AskUserQuestion","cwd":"C:/work/DotIsle",)"
        R"("tool_input":{"questions":[{"header":"构建目标","question":"请选择本次发布构建配置？","multiSelect":false,"options":[)"
        R"({"label":"Release x64","description":"正式优化版本"},)"
        R"({"label":"Debug ASan","description":"内存检测版本"},)"
        R"({"label":"RelWithDebInfo","description":"带符号发布"},)"
        R"({"label":"MinSizeRel","description":"最小体积"},)"
        R"({"label":"Profile","description":"性能采样"},)"
        R"({"label":"Canary","description":"灰度通道"},)"
        R"({"label":"Nightly","description":"每日构建"}]}]}})";

    auto tokAsk = tracker.ingestHookPayload(preToolAsk, kNow);
    CHECK(tokAsk.has_value());
    auto askSess = tracker.findSession("claude-ask-1");
    CHECK(askSess.has_value());
    CHECK(askSess->hookWaiting);
    CHECK(askSess->promptKind == PromptKind::Question);
    CHECK(askSess->hookEventName == "PreToolUse");
    CHECK(askSess->questionHeader == "构建目标");
    CHECK(askSess->questionText == "请选择本次发布构建配置？");
    CHECK(askSess->options.size() == 7);
    CHECK(askSess->options[0].label == "Release x64");
    CHECK(askSess->options[6].label == "Nightly");

    // 校验 PreToolUse 通道标准决策 JSON：updatedInput 必须同时保留原始 questions 与 answers
    const std::string decision = buildHookDecisionJson(*askSess, "reply", "Release x64");
    auto parsedDec = hooks::parseJson(decision);
    CHECK(parsedDec.has_value());
    const auto* hso = parsedDec->get("hookSpecificOutput");
    CHECK(hso != nullptr);
    CHECK(hso->str("hookEventName") == std::optional<std::string>("PreToolUse"));
    CHECK(hso->str("permissionDecision") == std::optional<std::string>("allow"));
    const auto* upd = hso->get("updatedInput");
    CHECK(upd != nullptr);
    const auto* updQuestions = upd->get("questions");
    CHECK(updQuestions != nullptr && updQuestions->type == hooks::JsonNode::Type::Array && updQuestions->arrVal.size() == 1);
    const auto* updAnswers = upd->get("answers");
    CHECK(updAnswers != nullptr && updAnswers->str("请选择本次发布构建配置？") == std::optional<std::string>("Release x64"));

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

    // 3. 超长 UTF-8 中文文本安全截断（不得破坏 UTF-8 字节边界，且过滤非法原始字节）
    std::string longZh;
    for (int i = 0; i < 150; ++i) longZh += "中文测试";
    std::string truncated = hooks::truncateUtf8Safe(longZh, 64);
    CHECK(truncated.size() <= 64);
    CHECK(truncated.ends_with("..."));
    CHECK(hooks::isValidUtf8(truncated));
    std::string withInvalidRaw = std::string("ok") + std::string("\xff\xfe", 2) + "end";
    std::string cleaned = hooks::truncateUtf8Safe(withInvalidRaw, 64);
    CHECK(cleaned == "okend");
    CHECK(hooks::isValidUtf8(cleaned));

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

void testAskUserQuestionFullPayloadMultiQuestionMultiSelectAndLongText() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    // 1. 300 字符长问题 + 100 字节长选项标签 + emoji 代理对：wire 层绝不截断且 answers 键值完全等于原文
    std::string longQuestion = "Deploy target ";
    for (int i = 0; i < 30; ++i) longQuestion += "0123456789"; // > 300 chars
    std::string longLabel = "Option_";
    for (int i = 0; i < 12; ++i) longLabel += "abcdefghij"; // > 120 bytes
    std::string longPayload =
        std::string(R"({"hook_event_name":"PreToolUse","session_id":"long-q","tool_name":"AskUserQuestion","tool_input":{"questions":[{"header":"H","question":")") +
        longQuestion + " \\ud83d\\ude00\",\"multiSelect\":false,\"options\":[{\"label\":\"" + longLabel + R"("},{"label":"Short"}]}],"extraField":"keep-me"}})";

    auto tokLong = tracker.ingestHookPayload(longPayload, kNow);
    CHECK(tokLong.has_value());
    auto sLong = tracker.findSession("claude-long-q");
    CHECK(sLong.has_value() && sLong->promptKind == PromptKind::Question);
    const std::string expectedEmojiUtf8 = "\xf0\x9f\x98\x80";
    const std::string expectedQuestion = longQuestion + " " + expectedEmojiUtf8;
    CHECK(sLong->questionText == expectedQuestion);
    CHECK(sLong->options.size() == 2);
    CHECK(sLong->options[0].label == longLabel);

    const std::string longDec = buildHookDecisionJson(*sLong, "reply", longLabel);
    auto parsedLongDec = hooks::parseJson(longDec);
    CHECK(parsedLongDec.has_value());
    const auto* upd = parsedLongDec->get("hookSpecificOutput")->get("updatedInput");
    CHECK(upd != nullptr);
    CHECK(upd->str("extraField") == std::optional<std::string>("keep-me"));
    CHECK(upd->get("questions") != nullptr && upd->get("questions")->arrVal.size() == 1);
    CHECK(upd->get("answers")->str(expectedQuestion) == std::optional<std::string>(longLabel));

    // 2. 多题 + multiSelect：单字符串半答案绝不 allow（必须返回 "{}" 交还终端）；完整 JSON 映射才 allow 且保留全部 questions
    const std::string multiQPayload =
        R"({"hook_event_name":"PreToolUse","session_id":"multi-q","tool_name":"AskUserQuestion","tool_input":{"questions":[)"
        R"({"header":"Q1","question":"Pick targets?","multiSelect":true,"options":[{"label":"Win64"},{"label":"Linux"}]},)"
        R"({"header":"Q2","question":"Run tests?","multiSelect":false,"options":[{"label":"Yes"},{"label":"No"}]}]}})";
    auto tokMulti = tracker.ingestHookPayload(multiQPayload, kNow + 1);
    CHECK(tokMulti.has_value());
    auto sMulti = tracker.findSession("claude-multi-q");
    CHECK(sMulti.has_value() && sMulti->questions.size() == 2);
    CHECK(sMulti->questions[0].multiSelect);
    CHECK(!sMulti->questions[1].multiSelect);

    // 单字符串或缺少第二题 -> 安全交还 "{}"
    CHECK(buildHookDecisionJson(*sMulti, "reply", "Win64") == "{}");
    CHECK(buildHookDecisionJson(*sMulti, "reply", R"({"Pick targets?":"Win64, Linux"})") == "{}");

    // 提供全部两题答案映射 -> allow 且 updatedInput 包含全部 2 道原问题与完整 answers
    const std::string fullMultiDec =
        buildHookDecisionJson(*sMulti, "reply", R"({"Pick targets?":"Win64, Linux","Run tests?":"Yes"})");
    auto parsedMulti = hooks::parseJson(fullMultiDec);
    CHECK(parsedMulti.has_value());
    const auto* mhso = parsedMulti->get("hookSpecificOutput");
    CHECK(mhso->str("permissionDecision") == std::optional<std::string>("allow"));
    const auto* mupd = mhso->get("updatedInput");
    CHECK(mupd->get("questions")->arrVal.size() == 2);
    CHECK(mupd->get("answers")->str("Pick targets?") == std::optional<std::string>("Win64, Linux"));
    CHECK(mupd->get("answers")->str("Run tests?") == std::optional<std::string>("Yes"));

    // 3. 原文保留（首尾空格、制表符、Unicode 空白绝不被 trim，answers 键与选项值 100% 匹配原文）
    const std::string wsQuestion = "  \tPick target?\t  ";
    const std::string wsOption = "  \tAlpha\t  ";
    const std::string uniQuestion = "\xc2\xa0\xe3\x80\x80Unicode Question?\xe3\x80\x80\xc2\xa0";
    const std::string uniOption = "\xe3\x80\x80Option\xc2\xa0One\xe3\x80\x80";
    const std::string wsPayload =
        "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"ws-orig\",\"tool_name\":\"AskUserQuestion\","
        "\"tool_input\":{\"questions\":[{\"header\":\"  Hdr  \",\"question\":\"  \\tPick target?\\t  \","
        "\"multiSelect\":false,\"options\":[{\"label\":\"  \\tAlpha\\t  \",\"description\":\"  desc  \"}]}]}}";
    auto tokWs = tracker.ingestHookPayload(wsPayload, kNow + 2);
    CHECK(tokWs.has_value());
    auto sWs = tracker.findSession("claude-ws-orig");
    CHECK(sWs.has_value() && sWs->questionText == wsQuestion);
    CHECK(sWs->questionHeader == "  Hdr  ");
    CHECK(sWs->options.size() == 1 && sWs->options[0].label == wsOption);
    CHECK(sWs->options[0].description == "  desc  ");
    auto parsedWsDec = hooks::parseJson(buildHookDecisionJson(*sWs, "reply", wsOption));
    CHECK(parsedWsDec.has_value());
    const auto* wsUpd = parsedWsDec->get("hookSpecificOutput")->get("updatedInput");
    CHECK(wsUpd != nullptr && wsUpd->get("answers")->str(wsQuestion) == std::optional<std::string>(wsOption));
    CHECK(!wsUpd->get("answers")->str("Pick target?").has_value());

    const std::string uniPayload =
        std::string("{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"uni-orig\",\"tool_name\":\"AskUserQuestion\",") +
        "\"tool_input\":{\"questions\":[{\"question\":\"" + uniQuestion +
        "\",\"multiSelect\":false,\"options\":[{\"label\":\"" + uniOption + "\"}]}]}}";
    auto tokUni = tracker.ingestHookPayload(uniPayload, kNow + 3);
    CHECK(tokUni.has_value());
    auto sUni = tracker.findSession("claude-uni-orig");
    CHECK(sUni.has_value() && sUni->questionText == uniQuestion);
    CHECK(sUni->options.size() == 1 && sUni->options[0].label == uniOption);
    auto parsedUniDec = hooks::parseJson(buildHookDecisionJson(*sUni, "reply", uniOption));
    CHECK(parsedUniDec.has_value());
    const auto* uniUpd = parsedUniDec->get("hookSpecificOutput")->get("updatedInput");
    CHECK(uniUpd != nullptr && uniUpd->get("answers")->str(uniQuestion) == std::optional<std::string>(uniOption));

    // 4. 题数上限边界：32 题允许且全量 32 项一一对应；33 题明确拒绝返回 "{}"，绝不静默截断成部分映射
    auto makeMultiQPayload = [](const std::string& sid, size_t count) {
        std::string out = "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                          "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[";
        for (size_t i = 0; i < count; ++i) {
            if (i > 0) out += ",";
            out += "{\"question\":\"Q" + std::to_string(i + 1) +
                   "?\",\"multiSelect\":false,\"options\":[{\"label\":\"Yes\"}]}";
        }
        out += "]}}";
        return out;
    };
    std::string reply32 = "{";
    for (size_t i = 0; i < 32; ++i) {
        if (i > 0) reply32 += ",";
        reply32 += "\"Q" + std::to_string(i + 1) + "?\":\"Yes\"";
    }
    reply32 += "}";

    std::string imm32;
    auto tok32 = tracker.ingestHookPayload(makeMultiQPayload("q-32", 32), kNow + 4, &imm32);
    CHECK(tok32.has_value());
    auto s32 = tracker.findSession("claude-q-32");
    CHECK(s32.has_value() && s32->questions.size() == 32);
    auto parsed32 = hooks::parseJson(buildHookDecisionJson(*s32, "reply", reply32));
    CHECK(parsed32.has_value());
    const auto* upd32 = parsed32->get("hookSpecificOutput")->get("updatedInput");
    CHECK(upd32 != nullptr && upd32->get("questions")->arrVal.size() == 32);
    CHECK(upd32->get("answers")->objVal.size() == 32);

    std::string imm33;
    auto tok33 = tracker.ingestHookPayload(makeMultiQPayload("q-33", 33), kNow + 5, &imm33);
    CHECK(!tok33.has_value());
    CHECK(imm33 == "{}");
    CHECK(!tracker.findSession("claude-q-33").has_value());
    // 直接构造超限 33 题会话调用 buildHookDecisionJson 也必须安全拒绝返回 "{}"
    AiSession overQ = *s32;
    overQ.questions.push_back(AskQuestionItem{"", "Q33?", false, {{"Yes", ""}}});
    CHECK(buildHookDecisionJson(overQ, "reply", reply32) == "{}");

    // 5. 选项数上限边界：64 项允许；65 项明确拒绝返回 "{}"，绝不静默截断
    auto makeMultiOptPayload = [](const std::string& sid, size_t optCount) {
        std::string out = "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                          "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"question\":\"Pick?\",\"multiSelect\":false,\"options\":[";
        for (size_t i = 0; i < optCount; ++i) {
            if (i > 0) out += ",";
            out += "{\"label\":\"Opt" + std::to_string(i + 1) + "\"}";
        }
        out += "]}]}}";
        return out;
    };
    std::string imm64;
    auto tok64 = tracker.ingestHookPayload(makeMultiOptPayload("opt-64", 64), kNow + 6, &imm64);
    CHECK(tok64.has_value());
    auto s64 = tracker.findSession("claude-opt-64");
    CHECK(s64.has_value() && s64->options.size() == 64);
    auto parsed64 = hooks::parseJson(buildHookDecisionJson(*s64, "reply", "Opt64"));
    CHECK(parsed64.has_value());
    CHECK(parsed64->get("hookSpecificOutput")->get("updatedInput")->get("answers")->str("Pick?") ==
          std::optional<std::string>("Opt64"));

    std::string imm65;
    auto tok65 = tracker.ingestHookPayload(makeMultiOptPayload("opt-65", 65), kNow + 7, &imm65);
    CHECK(!tok65.has_value());
    CHECK(imm65 == "{}");
    CHECK(!tracker.findSession("claude-opt-65").has_value());
    AiSession overOpt = *s64;
    overOpt.questions[0].options.push_back({"Opt65", ""});
    CHECK(buildHookDecisionJson(overOpt, "reply", "Opt1") == "{}");
}

void testUnrelatedEventsSubagentIsolationAndParallelPendingQueue() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    // 1. 挂起 Bash(tu-bash-1) 审批
    auto tokBash = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"iso-1","tool_name":"Bash","tool_use_id":"tu-bash-1","tool_input":{"command":"ctest"}})",
        kNow);
    CHECK(tokBash.has_value());

    // 2. 收到无关工具 Read(tu-unrelated) 的 PostToolUse -> 绝不消解 Bash 审批
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"iso-1","tool_name":"Read","tool_use_id":"tu-unrelated"})",
        kNow + 1);
    auto sAfterUnrelated = tracker.findSession("claude-iso-1");
    CHECK(sAfterUnrelated.has_value() && sAfterUnrelated->hookWaiting);
    CHECK(sAfterUnrelated->pendingToken == *tokBash);
    CHECK(sAfterUnrelated->currentTool == "Bash");

    // 3. 收到带 agent_id 的子代理 PostToolUse / SubagentStop -> 绝不消解主会话挂起审批
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"iso-1","agent_id":"subagent-42","tool_name":"Bash","tool_use_id":"tu-bash-1"})",
        kNow + 2);
    tracker.ingestHookPayload(
        R"({"hook_event_name":"SubagentStop","session_id":"iso-1","agent_id":"subagent-42"})",
        kNow + 3);
    auto sAfterSub = tracker.findSession("claude-iso-1");
    CHECK(sAfterSub.has_value() && sAfterSub->hookWaiting);
    CHECK(sAfterSub->pendingToken == *tokBash);

    // 4. 并行工具调用：同一会话挂起第二个 Read(tu-read-2) -> 两者均保留在队列中不覆盖丢失
    auto tokRead = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"iso-1","tool_name":"Read","tool_use_id":"tu-read-2","tool_input":{"file_path":"foo.txt"}})",
        kNow + 4);
    CHECK(tokRead.has_value() && *tokRead != *tokBash);
    auto sDual = tracker.findSession("claude-iso-1");
    CHECK(sDual.has_value() && sDual->hookWaiting && sDual->pendingCount == 2);
    CHECK(sDual->pendingToken == *tokBash);

    // 批准第一个 Bash(tokBash) -> 队列自动推进到第二个 Read(tokRead)
    auto r1 = tracker.respond("claude-iso-1", "approve", "", kNow + 5, *tokBash);
    CHECK(r1.ok);
    auto sAfterFirst = tracker.findSession("claude-iso-1");
    CHECK(sAfterFirst.has_value() && sAfterFirst->hookWaiting && sAfterFirst->pendingCount == 1);
    CHECK(sAfterFirst->pendingToken == *tokRead);
    CHECK(sAfterFirst->currentTool == "Read");

    // 精确匹配的 PostToolUse(tu-read-2) -> 消解 Read 审批
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"iso-1","tool_name":"Read","tool_use_id":"tu-read-2"})",
        kNow + 6);
    auto sCleared = tracker.findSession("claude-iso-1");
    CHECK(sCleared.has_value() && !sCleared->hookWaiting && sCleared->pendingCount == 0);
    CHECK(sCleared->status == SessionStatus::Running);
}

void testRespondToctouRaceAndAllowApprovalDisabled() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    // 1. TOCTOU 竞争测试：在 respond 回调执行期间，旧 Bash 审批被消解且新 Read(new-unseen.txt) 挂起
    //    放行后旧 respond 必须返回冲突（ok=false），绝不能把旧 Bash 的 approve 发给新 Read！
    auto tokOldBash = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"race-1","tool_name":"Bash","tool_use_id":"tu-old","tool_input":{"command":"ls"}})",
        kNow);
    CHECK(tokOldBash.has_value());

    std::optional<std::string> tokNewRead;
    tracker.setApprovalCallback([&](const AiSession& s, const std::string&, const std::string&) {
        CHECK(s.currentTool == "Bash");
        // 模拟回调阻塞期间：旧 Bash 在终端结束，同时新的未见过的 Read 到达
        tracker.ingestHookPayload(
            R"({"hook_event_name":"PostToolUse","session_id":"race-1","tool_name":"Bash","tool_use_id":"tu-old"})",
            kNow + 1);
        tokNewRead = tracker.ingestHookPayload(
            R"({"hook_event_name":"PermissionRequest","session_id":"race-1","tool_name":"Read","tool_use_id":"tu-new","tool_input":{"file_path":"new-unseen.txt"}})",
            kNow + 2);
        return true;
    });

    auto raceRes = tracker.respond("claude-race-1", "approve", "", kNow + 3);
    CHECK(!raceRes.ok);
    CHECK(tokNewRead.has_value());
    // 新的 Read 挂起必须完好无损，绝未被旧批准消费！
    auto sStillWaiting = tracker.findSession("claude-race-1");
    CHECK(sStillWaiting.has_value() && sStillWaiting->hookWaiting);
    CHECK(sStillWaiting->pendingToken == *tokNewRead);
    CHECK(sStillWaiting->currentTool == "Read");
    tracker.setApprovalCallback({});

    // 2. allowApproval=false：禁用审批后，阻塞式 PermissionRequest 与 PreToolUse AskUserQuestion 立即返回 "{}" 且不建挂起
    cfg.allowApproval = false;
    tracker.setConfig(cfg);
    // 切换 allowApproval=false 后已有挂起也应立即释放
    auto afterDisable = tracker.findSession("claude-race-1");
    CHECK(afterDisable.has_value() && !afterDisable->hookWaiting);

    std::string reply1;
    auto tokBlocked1 = tracker.ingestHookPayload(
        R"({"hook_event_name":"PermissionRequest","session_id":"no-appr","tool_name":"Bash","tool_input":{"command":"echo hi"}})",
        kNow + 10, &reply1);
    CHECK(!tokBlocked1.has_value());
    CHECK(reply1 == "{}");

    std::string reply2;
    auto tokBlocked2 = tracker.ingestHookPayload(
        R"({"hook_event_name":"PreToolUse","session_id":"no-appr","tool_name":"AskUserQuestion","tool_input":{"questions":[{"question":"Q?","options":[{"label":"A"}]}]}})",
        kNow + 11, &reply2);
    CHECK(!tokBlocked2.has_value());
    CHECK(reply2 == "{}");
    auto sNoAppr = tracker.findSession("claude-no-appr");
    CHECK(sNoAppr.has_value() && !sNoAppr->hookWaiting);
}

void testPayloadTimestampsNeverCorruptActivityAndJsonParserSecurity() {
    constexpr int64_t kNow = 1797795000LL;
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);
    tracker.setProcessProbe([]() { return std::vector<RunningProcess>{}; });

    // 1. 载荷携带 2021 过去时间戳与 2030 未来时间戳 -> 内部 lastActivitySec 始终采用单调真实 nowSec，poll 绝不误删活跃会话
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"ts-past","tool_name":"Read","timestamp":"2021-01-01T00:00:00Z"})",
        kNow);
    tracker.ingestHookPayload(
        R"({"hook_event_name":"PostToolUse","session_id":"ts-future","tool_name":"Read","timestamp":"2030-01-01T00:00:00Z"})",
        kNow);
    tracker.poll(kNow + 5);
    auto sPast = tracker.findSession("claude-ts-past");
    auto sFuture = tracker.findSession("claude-ts-future");
    CHECK(sPast.has_value() && sPast->lastActivitySec == kNow);
    CHECK(sFuture.has_value() && sFuture->lastActivitySec == kNow);

    // 2. UTF-16 代理对正确解码为 4 字节 UTF-8；孤立代理与非法原始字节（\xff\xfe）严格拒绝
    // 注意：使用普通转义字符串避免 MSVC C3850 对 raw 字面量内 \uXXXX 孤立代理报错
    auto emojiNode = hooks::parseJson("{\"emoji\":\"\\ud83d\\ude00\"}");
    CHECK(emojiNode.has_value());
    const std::string expectedEmoji = "\xf0\x9f\x98\x80";
    CHECK(emojiNode->str("emoji") == std::optional<std::string>(expectedEmoji));
    CHECK(hooks::isValidUtf8(*emojiNode->str("emoji")));

    CHECK(!hooks::parseJson("{\"bad\":\"\\ud83d\"}").has_value());        // lone high surrogate
    CHECK(!hooks::parseJson("{\"bad\":\"\\ude00\"}").has_value());        // lone low surrogate
    CHECK(!hooks::parseJson("{\"bad\":\"\\ud83dabc\"}").has_value());     // high surrogate followed by non-surrogate
    std::string rawInvalid = std::string(R"({"bad":")") + std::string("\xff\xfe", 2) + "\"}";
    CHECK(!hooks::parseJson(rawInvalid).has_value());

    // 3. 内存放大 DoS 防护：2MB 内含 1,000,000 个标量元素的数组必须在配额处立即拒绝，不产生内存爆炸
    std::string giantArray;
    giantArray.reserve(2000100);
    giantArray.push_back('[');
    for (int i = 0; i < 1000000; ++i) {
        if (i > 0) giantArray.push_back(',');
        giantArray.push_back('0');
    }
    giantArray.push_back(']');
    CHECK(!hooks::parseJson(giantArray).has_value());
}

void testHookResponseAtomicWireLimitAndEscapeBoundary() {
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    const std::string askPayload =
        "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-wire-cap\",\"tool_name\":\"AskUserQuestion\","
        "\"tool_input\":{\"questions\":[{\"header\":\"Cap\",\"question\":\"Wire limit?\","
        "\"options\":[{\"label\":\"Opt1\"}]}]}}";
    const int64_t nowSec = 1797800000;
    auto tok1 = tracker.ingestHookPayload(askPayload, nowSec);
    CHECK(tok1.has_value());
    auto sess1 = tracker.findSession("claude-s-wire-cap");
    CHECK(sess1.has_value() && sess1->hookWaiting);

    // 计算使线上 JSON 恰好等于 kMaxHookResponseWireBytes（262,144B）的精确回答长度
    const size_t baseLen = buildHookDecisionJson(*sess1, "reply", "X").size() - 1;
    CHECK(baseLen < hooks::kMaxHookResponseWireBytes);
    const std::string exactAnswer(hooks::kMaxHookResponseWireBytes - baseLen, 'A');
    const std::string overByOneAnswer = exactAnswer + "A";
    CHECK(buildHookDecisionJson(*sess1, "reply", exactAnswer).size() == hooks::kMaxHookResponseWireBytes);
    CHECK(buildHookDecisionJson(*sess1, "reply", overByOneAnswer).size() == hooks::kMaxHookResponseWireBytes + 1);

    // 1. 仅超 1 字节（262,145B）必须明确拒绝且保留挂起请求，绝不消耗 pending
    auto rOver1 = tracker.respond("claude-s-wire-cap", "reply", overByOneAnswer, nowSec + 1, *tok1);
    CHECK(!rOver1.ok && !rOver1.message.empty());
    auto stillPending = tracker.findSession("claude-s-wire-cap");
    CHECK(stillPending.has_value() && stillPending->hookWaiting && stillPending->pendingToken == *tok1);

    // 2. JSON 转义膨胀超限：140,000 个双引号转义后约 280,221B > 262,144B -> 明确拒绝且保留挂起
    const std::string quotes140k(140000, '"');
    CHECK(buildHookDecisionJson(*sess1, "reply", quotes140k).size() > hooks::kMaxHookResponseWireBytes);
    auto rQuotesOver = tracker.respond("claude-s-wire-cap", "reply", quotes140k, nowSec + 2, *tok1);
    CHECK(!rQuotesOver.ok && !rQuotesOver.message.empty());
    stillPending = tracker.findSession("claude-s-wire-cap");
    CHECK(stillPending.has_value() && stillPending->hookWaiting && stillPending->pendingToken == *tok1);

    // 3. 恰好 262,144B 合法上限 -> 接受成功
    auto rExact = tracker.respond("claude-s-wire-cap", "reply", exactAnswer, nowSec + 3, *tok1);
    CHECK(rExact.ok);

    // 4. 130,000 个双引号转义后约 260,221B <= 262,144B -> 接受成功
    auto tok2 = tracker.ingestHookPayload(askPayload, nowSec + 4);
    CHECK(tok2.has_value());
    const std::string quotes130k(130000, '"');
    auto sess2 = tracker.findSession("claude-s-wire-cap");
    CHECK(sess2.has_value());
    CHECK(buildHookDecisionJson(*sess2, "reply", quotes130k).size() <= hooks::kMaxHookResponseWireBytes);
    auto rQuotesOk = tracker.respond("claude-s-wire-cap", "reply", quotes130k, nowSec + 5, *tok2);
    CHECK(rQuotesOk.ok);

    // 5. 320,000B 超限被拒后，调用 handoff 仍可正常交还终端
    auto tok3 = tracker.ingestHookPayload(askPayload, nowSec + 6);
    CHECK(tok3.has_value());
    auto rUltra = tracker.respond("claude-s-wire-cap", "reply", std::string(320000, 'B'), nowSec + 7, *tok3);
    CHECK(!rUltra.ok && !rUltra.message.empty());
    auto rHandoff = tracker.respond("claude-s-wire-cap", "handoff", "", nowSec + 8, *tok3);
    CHECK(rHandoff.ok);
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
    testAskUserQuestionFullPayloadMultiQuestionMultiSelectAndLongText();
    testUnrelatedEventsSubagentIsolationAndParallelPendingQueue();
    testRespondToctouRaceAndAllowApprovalDisabled();
    testPayloadTimestampsNeverCorruptActivityAndJsonParserSecurity();
    testHookResponseAtomicWireLimitAndEscapeBoundary();
#ifdef _WIN32
    // 17. DotIsle 原生 AI 会话钩子协议 & Windows 命名管道实时双向问答/异步消解/断管/静默停机安全 E2E 测试
    {
        // 17.1 协议生成断言
        AiSession claudeQ;
        claudeQ.agent = AgentKind::Claude;
        claudeQ.promptKind = PromptKind::Question;
        claudeQ.questionText = "Which state library?";
        auto qJson = buildHookDecisionJson(claudeQ, "reply", "Zustand");
        CHECK(qJson.find("\"hookEventName\":\"PermissionRequest\"") != std::string::npos);
        CHECK(qJson.find("\"behavior\":\"allow\"") != std::string::npos);
        CHECK(qJson.find("\"answers\":{\"Which state library?\":\"Zustand\"}") != std::string::npos);

        AiSession agyPerm;
        agyPerm.agent = AgentKind::Antigravity;
        agyPerm.promptKind = PromptKind::Permission;
        auto agyJson = buildHookDecisionJson(agyPerm, "reject", "unsafe");
        CHECK(agyJson == "{\"decision\":\"deny\",\"reason\":\"unsafe\"}");

        // 17.2 真实 Windows Named Pipe 阻塞式 AskUserQuestion（含 PermissionRequest 与 PreToolUse）双向回环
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
        auto parsedClient = hooks::parseJson(clientReceived);
        CHECK(parsedClient.has_value());
        const auto* cUpd = parsedClient->get("hookSpecificOutput")->get("decision")->get("updatedInput");
        CHECK(cUpd != nullptr && cUpd->get("questions") != nullptr && cUpd->get("questions")->arrVal.size() == 1);
        CHECK(cUpd->get("answers")->str("仪表盘应该用哪个状态管理库?") == std::optional<std::string>("Zustand"));

        // 17.3 真实 Named Pipe：PreToolUse AskUserQuestion 点选回传标准 PreToolUse 决策（含原始 questions）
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
        auto parsedPre = hooks::parseJson(preToolReceived);
        CHECK(parsedPre.has_value());
        const auto* pHso = parsedPre->get("hookSpecificOutput");
        CHECK(pHso->str("hookEventName") == std::optional<std::string>("PreToolUse"));
        CHECK(pHso->get("updatedInput")->get("questions")->arrVal.size() == 1);
        CHECK(pHso->get("updatedInput")->get("answers")->str("选择测试通道?") == std::optional<std::string>("Beta"));

        // 17.4 真实 Named Pipe：终端确认后收到精确匹配 PostToolUse，立即唤醒挂起管道返回 "{}" 并关闭审批卡
        std::string dismissedReceived;
        std::thread blockedPermClient([&] {
            HANDLE p = connectPipe();
            if (p == INVALID_HANDLE_VALUE) return;
            const std::string payload =
                "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-sync-pipe\",\"tool_name\":\"Bash\","
                "\"tool_use_id\":\"tu-pipe-1\",\"tool_input\":{\"command\":\"ctest\"}}\n";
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
        // 通过第二条管道发送匹配的异步 PostToolUse
        {
            HANDLE p2 = connectPipe();
            CHECK(p2 != INVALID_HANDLE_VALUE);
            const std::string postPayload =
                "{\"hook_event_name\":\"PostToolUse\",\"session_id\":\"s-sync-pipe\",\"tool_name\":\"Bash\",\"tool_use_id\":\"tu-pipe-1\"}\n";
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

        // 17.5 真实 Named Pipe：客户端提前断管 -> 服务端主动感知并清除僵尸审批卡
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

        // 17.6 真实 Named Pipe：多 pending 并发停机（8 个挂起审批 + 1 个静默客户端）-> stopHookServer 快速返回，
        // 所有 pending 客户端必须读到合法 "{}"（绝非空 EOF），停机后零回调，且重复 stop 幂等、重启后完全可用
        constexpr int kPendingClients = 8;
        std::vector<std::string> pendingReplies(kPendingClients);
        std::vector<std::thread> pendingThreads;
        pendingThreads.reserve(kPendingClients);
        for (int i = 0; i < kPendingClients; ++i) {
            pendingThreads.emplace_back([&, i] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-stop-" + std::to_string(i) +
                    "\",\"tool_name\":\"Bash\",\"tool_use_id\":\"tu-stop-" + std::to_string(i) +
                    "\",\"tool_input\":{\"command\":\"echo hi\"}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                char buf[512]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    pendingReplies[i].append(buf, rd);
                }
                CloseHandle(p);
            });
        }
        // 等待全部 8 个挂起审批进入 pending 状态
        for (int attempt = 0; attempt < 100; ++attempt) {
            int ready = 0;
            for (int i = 0; i < kPendingClients; ++i) {
                auto found = hookTracker.findSession("claude-s-stop-" + std::to_string(i));
                if (found && found->hookWaiting) ++ready;
            }
            if (ready == kPendingClients) break;
            Sleep(20);
        }

        HANDLE silentPipe = connectPipe();
        CHECK(silentPipe != INVALID_HANDLE_VALUE);
        Sleep(40);
        auto stopStart = std::chrono::steady_clock::now();
        hookTracker.stopHookServer();
        auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - stopStart)
                          .count();
        CHECK(stopMs < 1500);
        for (auto& t : pendingThreads) t.join();
        for (int i = 0; i < kPendingClients; ++i) {
            CHECK(pendingReplies[i] == "{}");
        }

        // 停机后重复 stop 幂等且不触发任何回调
        hookTracker.stopHookServer();
        const int countAfterStop = changedCount.load(std::memory_order_acquire);
        const std::string lateFrame =
            "{\"hook_event_name\":\"PostToolUse\",\"session_id\":\"late-1\",\"tool_name\":\"Bash\"}\n";
        DWORD lateWritten = 0;
        WriteFile(silentPipe, lateFrame.data(), static_cast<DWORD>(lateFrame.size()), &lateWritten, nullptr);
        CloseHandle(silentPipe);
        Sleep(50);
        CHECK(changedCount.load(std::memory_order_acquire) == countAfterStop);

        // 重启服务后管道与审批完全恢复可用
        hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
        Sleep(60);
        std::string restartReply;
        std::thread restartClient([&] {
            HANDLE p = connectPipe();
            if (p == INVALID_HANDLE_VALUE) return;
            const std::string payload =
                "{\"hook_event_name\":\"PermissionRequest\",\"session_id\":\"s-restart-1\",\"tool_name\":\"Bash\"}\n";
            DWORD written = 0;
            WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            char buf[512]{};
            DWORD rd = 0;
            while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                restartReply.append(buf, rd);
            }
            CloseHandle(p);
        });
        bool restartWaiting = false;
        for (int i = 0; i < 80 && !restartWaiting; ++i) {
            auto found = hookTracker.findSession("claude-s-restart-1");
            if (found && found->hookWaiting) restartWaiting = true;
            else Sleep(20);
        }
        CHECK(restartWaiting);
        CHECK(hookTracker.respond("claude-s-restart-1", "approve", "").ok);
        restartClient.join();
        CHECK(restartReply.find("\"behavior\":\"allow\"") != std::string::npos);
        hookTracker.stopHookServer();

        // 17.7 真实 Named Pipe：大响应（120,000 字节）+ 客户端延迟读取（350ms）+ respond 后立即停服（连续 3 轮）
        // 验证已批准的大响应在立即停服时走有界排空完整送达，绝不被提前取消为 0 字节 EOF
        const std::string kLargeAnswer(120000, 'A');
        for (int round = 0; round < 3; ++round) {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            const std::string sid = "s-large-drain-" + std::to_string(round);
            const std::string fullSid = "claude-" + sid;
            std::atomic<bool> respondDone{false};
            std::string largeReply;
            std::thread slowClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                    "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Large\","
                    "\"question\":\"Large payload?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                // 等待 respond 完成并故意延迟 350ms（超过原 250ms 截断线）再开始慢速分块读取
                while (!respondDone.load(std::memory_order_acquire)) Sleep(5);
                Sleep(350);
                char buf[4096]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    largeReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool largeWaiting = false;
            for (int i = 0; i < 80 && !largeWaiting; ++i) {
                auto found = hookTracker.findSession(fullSid);
                if (found && found->hookWaiting) largeWaiting = true;
                else Sleep(20);
            }
            CHECK(largeWaiting);
            auto rLarge = hookTracker.respond(fullSid, "reply", kLargeAnswer);
            CHECK(rLarge.ok);
            respondDone.store(true, std::memory_order_release);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto drainMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - t0)
                               .count();
            slowClient.join();
            CHECK(drainMs < 4000);
            auto parsedLarge = hooks::parseJson(largeReply);
            CHECK(parsedLarge.has_value());
            const auto* lHso = parsedLarge->get("hookSpecificOutput");
            CHECK(lHso != nullptr && lHso->str("permissionDecision") == std::optional<std::string>("allow"));
            const auto* lAns = lHso->get("updatedInput") ? lHso->get("updatedInput")->get("answers") : nullptr;
            CHECK(lAns != nullptr);
            auto ansStr = lAns->str("Large payload?");
            CHECK(ansStr.has_value() && *ansStr == kLargeAnswer);
        }

        // 17.8 真实 Named Pipe：大响应背压（客户端在 stopHookServer 返回前完全不读）-> 停服快速有界返回，
        // 且客户端事后读取应收到完整合法决策 JSON（或合法 "{}"），绝非 0 字节 EOF 或截断拼接
        {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            std::atomic<bool> stopFinished{false};
            std::string backpressureReply;
            std::thread stalledClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-large-stall\",\"tool_name\":\"AskUserQuestion\","
                    "\"tool_input\":{\"questions\":[{\"header\":\"Stall\",\"question\":\"Stall?\","
                    "\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                // 故意等到 stopHookServer 完全返回后再开始读取
                while (!stopFinished.load(std::memory_order_acquire)) Sleep(10);
                char buf[4096]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    backpressureReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool stallWaiting = false;
            for (int i = 0; i < 80 && !stallWaiting; ++i) {
                auto found = hookTracker.findSession("claude-s-large-stall");
                if (found && found->hookWaiting) stallWaiting = true;
                else Sleep(20);
            }
            CHECK(stallWaiting);
            CHECK(hookTracker.respond("claude-s-large-stall", "reply", kLargeAnswer).ok);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto stallStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
            stopFinished.store(true, std::memory_order_release);
            stalledClient.join();
            CHECK(stallStopMs < 4500);
            auto parsedStall = hooks::parseJson(backpressureReply);
            CHECK(parsedStall.has_value());
            const auto* sHso = parsedStall->get("hookSpecificOutput");
            CHECK(sHso != nullptr && sHso->str("permissionDecision") == std::optional<std::string>("allow"));
            const auto* sAns = sHso->get("updatedInput") ? sHso->get("updatedInput")->get("answers") : nullptr;
            CHECK(sAns != nullptr && sAns->str("Stall?") == std::optional<std::string>(kLargeAnswer));
        }

        // 17.9 真实 Named Pipe：大响应 + 客户端连接中断 + 多次 stopHookServer 幂等与重启可用
        {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            HANDLE dropPipe = connectPipe();
            CHECK(dropPipe != INVALID_HANDLE_VALUE);
            const std::string payload =
                "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-large-drop\",\"tool_name\":\"AskUserQuestion\","
                "\"tool_input\":{\"questions\":[{\"header\":\"Drop\",\"question\":\"Drop?\","
                "\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
            DWORD written = 0;
            WriteFile(dropPipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
            bool dropWaiting = false;
            for (int i = 0; i < 80 && !dropWaiting; ++i) {
                auto found = hookTracker.findSession("claude-s-large-drop");
                if (found && found->hookWaiting) dropWaiting = true;
                else Sleep(20);
            }
            CHECK(dropWaiting);
            CHECK(hookTracker.respond("claude-s-large-drop", "reply", kLargeAnswer).ok);
            // 客户端立即断开管道，随后连续多次 stopHookServer
            CloseHandle(dropPipe);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            hookTracker.stopHookServer();
            hookTracker.stopHookServer();
            auto dropStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - t0)
                                  .count();
            CHECK(dropStopMs < 1500);
        }

        // 17.10 真实 Named Pipe：大响应 + 客户端先读 8192 字节后暂停 3.5s + 立即停服（连续 2 轮）
        // 验证已交付部分前缀后被取消时，绝不再追写 "{}" 形成损坏 JSON（如 ...AAAA{}）
        for (int round = 0; round < 2; ++round) {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            const std::string sid = "s-large-partial-" + std::to_string(round);
            const std::string fullSid = "claude-" + sid;
            std::atomic<bool> respondDone{false};
            std::string partialReply;
            std::thread partialClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                    "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Partial\","
                    "\"question\":\"Partial payload?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                while (!respondDone.load(std::memory_order_acquire)) Sleep(5);
                // 先读 8192 字节前缀，然后故意暂停 3.5s 触发停服排空超时，再读完管道剩余数据
                char buf[8192]{};
                DWORD rd = 0;
                if (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    partialReply.append(buf, rd);
                }
                Sleep(3500);
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    partialReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool partialWaiting = false;
            for (int i = 0; i < 80 && !partialWaiting; ++i) {
                auto found = hookTracker.findSession(fullSid);
                if (found && found->hookWaiting) partialWaiting = true;
                else Sleep(20);
            }
            CHECK(partialWaiting);
            auto sessBefore = hookTracker.findSession(fullSid);
            CHECK(sessBefore.has_value());
            const std::string expectedJson = buildHookDecisionJson(*sessBefore, "reply", kLargeAnswer);
            CHECK(hookTracker.respond(fullSid, "reply", kLargeAnswer).ok);
            respondDone.store(true, std::memory_order_release);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto partialStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - t0)
                                     .count();
            partialClient.join();
            CHECK(partialStopMs < 4500);
            CHECK(partialReply == expectedJson);
            auto parsedPartial = hooks::parseJson(partialReply);
            CHECK(parsedPartial.has_value());
            const auto* partialHso = parsedPartial->get("hookSpecificOutput");
            CHECK(partialHso != nullptr && partialHso->str("permissionDecision") == std::optional<std::string>("allow"));
            const auto* pAns = partialHso->get("updatedInput") ? partialHso->get("updatedInput")->get("answers") : nullptr;
            CHECK(pAns != nullptr && pAns->str("Partial payload?") == std::optional<std::string>(kLargeAnswer));
        }

        // 17.11 真实 Named Pipe：大响应 + 客户端持续慢速背压读取（每 230ms 读 4096 字节）+ 立即停服（连续 2 轮）
        // 验证持续慢读在排空预算到期中止后，绝不在已交付前缀末尾追加 "{}"
        for (int round = 0; round < 2; ++round) {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            const std::string sid = "s-large-slowbp-" + std::to_string(round);
            const std::string fullSid = "claude-" + sid;
            std::atomic<bool> respondDone{false};
            std::string slowBpReply;
            std::thread slowBpClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                    "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"SlowBP\","
                    "\"question\":\"SlowBP payload?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                while (!respondDone.load(std::memory_order_acquire)) Sleep(5);
                char buf[4096]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    slowBpReply.append(buf, rd);
                    Sleep(230);
                }
                CloseHandle(p);
            });
            bool slowBpWaiting = false;
            for (int i = 0; i < 80 && !slowBpWaiting; ++i) {
                auto found = hookTracker.findSession(fullSid);
                if (found && found->hookWaiting) slowBpWaiting = true;
                else Sleep(20);
            }
            CHECK(slowBpWaiting);
            auto sessBefore = hookTracker.findSession(fullSid);
            CHECK(sessBefore.has_value());
            const std::string expectedJson = buildHookDecisionJson(*sessBefore, "reply", kLargeAnswer);
            CHECK(hookTracker.respond(fullSid, "reply", kLargeAnswer).ok);
            respondDone.store(true, std::memory_order_release);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto slowBpStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
            slowBpClient.join();
            CHECK(slowBpStopMs < 4500);
            CHECK(slowBpReply == expectedJson);
            auto parsedSlowBp = hooks::parseJson(slowBpReply);
            CHECK(parsedSlowBp.has_value());
            const auto* sbHso = parsedSlowBp->get("hookSpecificOutput");
            CHECK(sbHso != nullptr && sbHso->str("permissionDecision") == std::optional<std::string>("allow"));
            const auto* sbAns = sbHso->get("updatedInput") ? sbHso->get("updatedInput")->get("answers") : nullptr;
            CHECK(sbAns != nullptr && sbAns->str("SlowBP payload?") == std::optional<std::string>(kLargeAnswer));
        }

        // 17.12a 真实 Named Pipe：精确 262,144B 线上 JSON 边界 + 客户端停服前完全不读 -> 完整原子送达合法 JSON
        {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            const std::string sid = "s-exact-256k";
            const std::string fullSid = "claude-" + sid;
            std::atomic<bool> stopFinished{false};
            std::string exactReply;
            std::thread exactClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"" + sid +
                    "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Exact\","
                    "\"question\":\"Exact 256K?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                while (!stopFinished.load(std::memory_order_acquire)) Sleep(10);
                char buf[8192]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    exactReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool waiting = false;
            for (int i = 0; i < 80 && !waiting; ++i) {
                auto found = hookTracker.findSession(fullSid);
                if (found && found->hookWaiting) waiting = true;
                else Sleep(20);
            }
            CHECK(waiting);
            auto sessBefore = hookTracker.findSession(fullSid);
            CHECK(sessBefore.has_value());
            const size_t baseLen = buildHookDecisionJson(*sessBefore, "reply", "X").size() - 1;
            const std::string exactAnswer(hooks::kMaxHookResponseWireBytes - baseLen, 'E');
            const std::string expectedExact = buildHookDecisionJson(*sessBefore, "reply", exactAnswer);
            CHECK(expectedExact.size() == hooks::kMaxHookResponseWireBytes);
            CHECK(hookTracker.respond(fullSid, "reply", exactAnswer).ok);
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto exactStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
            stopFinished.store(true, std::memory_order_release);
            exactClient.join();
            CHECK(exactStopMs < 1500);
            CHECK(exactReply.size() == hooks::kMaxHookResponseWireBytes);
            CHECK(exactReply == expectedExact);
            auto parsedExact = hooks::parseJson(exactReply);
            CHECK(parsedExact.has_value());
            const auto* eAns = parsedExact->get("hookSpecificOutput")->get("updatedInput")->get("answers");
            CHECK(eAns != nullptr && eAns->str("Exact 256K?") == std::optional<std::string>(exactAnswer));
        }

        // 17.12b 真实 Named Pipe：超限 262,145B / 140,000 引号转义膨胀 / 320,000B 均在 respond 前明确拒绝，
        // 挂起请求保持有效，立即停服时 8 并发不读客户端均收到合法 "{}"（绝非 0B EOF 或半截 JSON）
        {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            constexpr int kOverClients = 8;
            std::atomic<bool> stopFinished{false};
            std::vector<std::string> overReplies(kOverClients);
            std::vector<std::thread> overThreads;
            for (int idx = 0; idx < kOverClients; ++idx) {
                overThreads.emplace_back([&, idx] {
                    HANDLE p = connectPipe();
                    if (p == INVALID_HANDLE_VALUE) return;
                    const std::string payload =
                        "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-over-" + std::to_string(idx) +
                        "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Over\","
                        "\"question\":\"Over limit?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                    DWORD written = 0;
                    WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                    while (!stopFinished.load(std::memory_order_acquire)) Sleep(10);
                    char buf[4096]{};
                    DWORD rd = 0;
                    while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                        overReplies[static_cast<size_t>(idx)].append(buf, rd);
                    }
                    CloseHandle(p);
                });
            }
            for (int idx = 0; idx < kOverClients; ++idx) {
                const std::string fullSid = "claude-s-over-" + std::to_string(idx);
                bool waiting = false;
                for (int i = 0; i < 80 && !waiting; ++i) {
                    auto found = hookTracker.findSession(fullSid);
                    if (found && found->hookWaiting) waiting = true;
                    else Sleep(20);
                }
                CHECK(waiting);
                auto sessBefore = hookTracker.findSession(fullSid);
                CHECK(sessBefore.has_value());
                const size_t baseLen = buildHookDecisionJson(*sessBefore, "reply", "X").size() - 1;
                const std::string overByOne(hooks::kMaxHookResponseWireBytes - baseLen + 1, 'O');
                // 仅超 1B、140,000 引号转义膨胀、320,000B 全部被明确拒绝，且不破坏挂起状态
                CHECK(!hookTracker.respond(fullSid, "reply", overByOne).ok);
                CHECK(!hookTracker.respond(fullSid, "reply", std::string(140000, '"')).ok);
                CHECK(!hookTracker.respond(fullSid, "reply", std::string(320000, 'B')).ok);
            }
            auto t0 = std::chrono::steady_clock::now();
            hookTracker.stopHookServer();
            auto overStopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - t0)
                                  .count();
            stopFinished.store(true, std::memory_order_release);
            for (auto& t : overThreads) t.join();
            CHECK(overStopMs < 2000);
            for (int idx = 0; idx < kOverClients; ++idx) {
                CHECK(overReplies[static_cast<size_t>(idx)] == "{}");
                CHECK(hooks::parseJson(overReplies[static_cast<size_t>(idx)]).has_value());
            }
        }

        // 17.12c 真实 Named Pipe：130,000 引号转义后 <= 256 KiB + 先读 8192B 暂停 + 立即停服 -> 完整合法 JSON，
        // 且 320,000B 被拒后调用 handoff 可正常返回 "{}"
        {
            hookTracker.startHookServer(testPipe, [&] { changedCount.fetch_add(1, std::memory_order_relaxed); });
            Sleep(40);
            const std::string quotes130k(130000, '"');
            std::atomic<bool> respondDone{false};
            std::string quoteReply;
            std::thread quoteClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-quotes-130k\","
                    "\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Quotes\","
                    "\"question\":\"Quotes 130K?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                while (!respondDone.load(std::memory_order_acquire)) Sleep(5);
                char buf[8192]{};
                DWORD rd = 0;
                if (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    quoteReply.append(buf, rd);
                }
                Sleep(1000);
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    quoteReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool qWaiting = false;
            for (int i = 0; i < 80 && !qWaiting; ++i) {
                auto found = hookTracker.findSession("claude-s-quotes-130k");
                if (found && found->hookWaiting) qWaiting = true;
                else Sleep(20);
            }
            CHECK(qWaiting);
            CHECK(hookTracker.respond("claude-s-quotes-130k", "reply", quotes130k).ok);
            respondDone.store(true, std::memory_order_release);

            // 同场验证：超限被拒后直接 handoff 交还终端
            std::string handoffAfterOverReply;
            std::thread handoffClient([&] {
                HANDLE p = connectPipe();
                if (p == INVALID_HANDLE_VALUE) return;
                const std::string payload =
                    "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-over-handoff\","
                    "\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Handoff\","
                    "\"question\":\"Fallback handoff?\",\"options\":[{\"label\":\"Opt1\"}]}]}}\n";
                DWORD written = 0;
                WriteFile(p, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                char buf[4096]{};
                DWORD rd = 0;
                while (ReadFile(p, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                    handoffAfterOverReply.append(buf, rd);
                }
                CloseHandle(p);
            });
            bool hWaiting = false;
            for (int i = 0; i < 80 && !hWaiting; ++i) {
                auto found = hookTracker.findSession("claude-s-over-handoff");
                if (found && found->hookWaiting) hWaiting = true;
                else Sleep(20);
            }
            CHECK(hWaiting);
            CHECK(!hookTracker.respond("claude-s-over-handoff", "reply", std::string(320000, 'B')).ok);
            CHECK(hookTracker.respond("claude-s-over-handoff", "handoff", "").ok);
            handoffClient.join();
            CHECK(handoffAfterOverReply == "{}");

            hookTracker.stopHookServer();
            quoteClient.join();
            auto parsedQuotes = hooks::parseJson(quoteReply);
            CHECK(parsedQuotes.has_value());
            const auto* qAns = parsedQuotes->get("hookSpecificOutput")->get("updatedInput")->get("answers");
            CHECK(qAns != nullptr && qAns->str("Quotes 130K?") == std::optional<std::string>(quotes130k));
        }
    }
#endif

    // === Group 18: Disabled master switch and per-agent switches must never produce sessions ===
    {
        AiSessionTracker tracker;
        Config disabledCfg;
        disabledCfg.enabled = false;
        disabledCfg.claude = true;
        disabledCfg.codex = true;
        disabledCfg.gemini = true;
        tracker.setConfig(disabledCfg);

        const std::string claudeAsk =
            "{\"hook_event_name\":\"PreToolUse\",\"session_id\":\"s-off-1\",\"source\":\"claude\","
            "\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":[{\"header\":\"Q\","
            "\"question\":\"Should not pop up?\",\"options\":[{\"label\":\"No\"}]}]}}";
        std::string reply;
        CHECK(!tracker.ingestHookPayload(claudeAsk, 1770000000LL, &reply).has_value());
        CHECK(tracker.sessions().empty());
        CHECK(!tracker.findSession("claude-s-off-1").has_value());

        // Master switch enabled, but Claude specifically disabled -> must ignore Claude hook events
        Config noClaudeCfg = disabledCfg;
        noClaudeCfg.enabled = true;
        noClaudeCfg.claude = false;
        tracker.setConfig(noClaudeCfg);
        CHECK(!tracker.ingestHookPayload(claudeAsk, 1770000010LL, &reply).has_value());
        CHECK(tracker.sessions().empty());

        // Enable Claude -> accepts event; then disable Claude -> immediately prunes existing session
        Config allOnCfg = noClaudeCfg;
        allOnCfg.claude = true;
        tracker.setConfig(allOnCfg);
        CHECK(tracker.ingestHookPayload(claudeAsk, 1770000020LL, &reply).has_value());
        CHECK(tracker.findSession("claude-s-off-1").has_value());
        tracker.setConfig(noClaudeCfg);
        CHECK(tracker.sessions().empty());
        CHECK(!tracker.findSession("claude-s-off-1").has_value());
    }

    // === Group 19: Disabled background worker sleeps with zero periodic wakeups and wakes immediately on re-enable/stop ===
    {
        AiSessionTracker tracker;
        Config offCfg;
        offCfg.enabled = false;
        tracker.setConfig(offCfg);
        tracker.startBackground(nullptr);

        // Give the worker a brief moment to enter the disabled CV wait.
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        const uint64_t iterWhileOffStart = tracker.bgLoopIterationsForTesting();
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
        const uint64_t iterWhileOffEnd = tracker.bgLoopIterationsForTesting();
        CHECK(iterWhileOffEnd == iterWhileOffStart);

        // Enabling must wake the background thread immediately (far faster than the 3s poll cadence).
        Config onCfg;
        onCfg.enabled = true;
        onCfg.claude = false;
        onCfg.codex = false;
        onCfg.gemini = false;
        tracker.setConfig(onCfg);
        const auto wakeDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (tracker.bgLoopIterationsForTesting() == iterWhileOffEnd &&
               std::chrono::steady_clock::now() < wakeDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(tracker.bgLoopIterationsForTesting() > iterWhileOffEnd);

        // Disabling again returns to zero periodic wakeups.
        tracker.setConfig(offCfg);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        const uint64_t iterAfterDisable = tracker.bgLoopIterationsForTesting();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(tracker.bgLoopIterationsForTesting() == iterAfterDisable);

        // stopBackground() must return promptly even while parked in disabled wait.
        const auto stopStart = std::chrono::steady_clock::now();
        tracker.stopBackground();
        const auto stopElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - stopStart).count();
        CHECK(stopElapsedMs < 500);
    }

    std::printf("ai_session_test: ALL 19 TEST GROUPS PASSED\n");
    return 0;
}
