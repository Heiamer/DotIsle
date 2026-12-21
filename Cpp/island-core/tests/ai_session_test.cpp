#include "ai_session.h"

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
    const auto& s = tracker.sessions().front();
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

} // namespace

int main() {
    testStrictTimestampParsing();
    testStaleAndDirtyFilesNeverAppearOnIsland();
    testFreshTimestampWithoutLiveProcessIsHidden();
    testLiveProcessLifecycleApprovalJumpAndAutoHideOnExit();
    testScriptHostProcessMatching();
    testDisabledConfigClearsSessionsImmediately();
    std::printf("ai_session_test: ALL 6 TEST GROUPS PASSED\n");
    return 0;
}
