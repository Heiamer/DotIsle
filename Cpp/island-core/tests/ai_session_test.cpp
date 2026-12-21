#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

#include "ai_session.h"

#include <atomic>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace island::ai_session;

namespace {

void checkImpl(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
        std::exit(1);
    }
}
#define TEST_CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

class MockProcessLivenessProbe final : public IProcessLivenessProbe {
public:
    std::set<SessionOrigin> runningAgents;
    std::set<uint32_t> alivePids;

    bool isAgentRunning(SessionOrigin origin) const override { return runningAgents.contains(origin); }
    bool isPidRunning(uint32_t pid) const override { return alivePids.contains(pid); }
};

void testGenericSessionParsingAndProviderInference() {
    const std::string json = R"({
        "session_id": "sess-001",
        "tool": "claude-code",
        "model": "claude-sonnet-4-5",
        "workspace": "D:\\Projects\\DotIsle",
        "title": "实现 AI 会话追踪引擎",
        "stage": "编写单元测试",
        "status": "running",
        "started_at": 1700000000,
        "updated_at": 1700000125,
        "progress": 68,
        "input_tokens": 12400,
        "output_tokens": 3100,
        "pid": 4242,
        "hwnd": 1048576,
        "approval_id": "appr-77"
    })";

    auto list = parseGenericSessionJson(json, SessionOrigin::Ipc, 1700000200);
    TEST_CHECK(list.size() == 1);
    const auto& s = list[0];
    TEST_CHECK(s.id == "sess-001");
    TEST_CHECK(s.source == "claude-code");
    TEST_CHECK(s.provider == "claude");
    TEST_CHECK(s.model == "claude-sonnet-4-5");
    TEST_CHECK(s.workspace == "DotIsle");
    TEST_CHECK(s.title == "实现 AI 会话追踪引擎");
    TEST_CHECK(s.stage == "编写单元测试");
    TEST_CHECK(s.status == SessionStatus::Running);
    TEST_CHECK(s.elapsedSec == 125);
    TEST_CHECK(s.progress == 68.0);
    TEST_CHECK(s.inputTokens == 12400);
    TEST_CHECK(s.outputTokens == 3100);
    TEST_CHECK(s.approval.pid == 4242);
    TEST_CHECK(s.approval.hwnd == 1048576);
    TEST_CHECK(s.approval.approvalId == "appr-77");

    // Batch {"sessions":[...]} + fractional progress (0.45 -> 45%)
    const std::string batchJson = R"({
        "sessions": [
            {"id": "b1", "source": "codex", "model": "gpt-5-codex", "status": "awaiting_approval", "progress": 0.45},
            {"id": "b2", "source": "gemini-cli", "model": "gemini-2.5-pro", "status": "done", "tokens": {"input": 500, "output": 250}}
        ]
    })";
    auto batch = parseGenericSessionJson(batchJson, SessionOrigin::WatchFile, 1700000300);
    TEST_CHECK(batch.size() == 2);
    TEST_CHECK(batch[0].provider == "codex");
    TEST_CHECK(batch[0].status == SessionStatus::AwaitingApproval);
    TEST_CHECK(batch[0].progress == 45.0);
    TEST_CHECK(batch[1].provider == "antigravity");
    TEST_CHECK(batch[1].status == SessionStatus::Completed);
    TEST_CHECK(batch[1].inputTokens == 500);
    TEST_CHECK(batch[1].outputTokens == 250);
}

void testCliAdapters() {
    // 1. Claude Code JSONL transcript
    const std::string claudeJsonl =
        "{\"type\":\"user\",\"sessionId\":\"cl-99\",\"cwd\":\"C:/work/"
        "dotisle\",\"timestamp\":1700001000,\"message\":{\"content\":\"重构渲染管线\"}}\n"
        "{\"type\":\"assistant\",\"sessionId\":\"cl-99\",\"timestamp\":1700001040,\"message\":{\"model\":\"claude-opus-"
        "4\",\"stop_reason\":\"tool_use\",\"usage\":{\"input_tokens\":8000,\"output_tokens\":1200}}}\n"
        "{\"type\":\"permission_request\",\"sessionId\":\"cl-99\",\"timestamp\":1700001050,\"tool_name\":\"Bash\","
        "\"approval_id\":\"req-9\",\"prompt\":\"允许运行 ctest?\"}\n";
    auto cl = parseClaudeCodeSessionContent(claudeJsonl, "fallback", 1700001060);
    TEST_CHECK(cl.has_value());
    TEST_CHECK(cl->id == "cl-99");
    TEST_CHECK(cl->provider == "claude");
    TEST_CHECK(cl->workspace == "dotisle");
    TEST_CHECK(cl->title == "重构渲染管线");
    TEST_CHECK(cl->model == "claude-opus-4");
    TEST_CHECK(cl->status == SessionStatus::AwaitingApproval);
    TEST_CHECK(cl->inputTokens == 8000);
    TEST_CHECK(cl->outputTokens == 1200);
    TEST_CHECK(cl->approval.approvalId == "req-9");

    // 2. Codex rollout JSONL
    const std::string codexJsonl =
        "{\"type\":\"session_meta\",\"timestamp\":1700002000,\"payload\":{\"id\":\"cx-12\",\"cwd\":\"/repo/"
        "DotIsle\",\"model\":\"gpt-5-codex\"}}\n"
        "{\"type\":\"event_msg\",\"timestamp\":1700002010,\"payload\":{\"type\":\"task_started\",\"title\":"
        "\"修复构建警告\",\"stage\":\"分析日志\"}}\n"
        "{\"type\":\"event_msg\",\"timestamp\":1700002060,\"payload\":{\"type\":\"token_count\",\"info\":{\"total_"
        "token_usage\":{\"input_tokens\":15000,\"output_tokens\":4500}}}}\n"
        "{\"type\":\"event_msg\",\"timestamp\":1700002080,\"payload\":{\"type\":\"task_complete\"}}\n";
    auto cx = parseCodexRolloutContent(codexJsonl, "fallback", 1700002090);
    TEST_CHECK(cx.has_value());
    TEST_CHECK(cx->id == "cx-12");
    TEST_CHECK(cx->provider == "codex");
    TEST_CHECK(cx->workspace == "DotIsle");
    TEST_CHECK(cx->title == "修复构建警告");
    TEST_CHECK(cx->status == SessionStatus::Completed);
    TEST_CHECK(cx->inputTokens == 15000);
    TEST_CHECK(cx->outputTokens == 4500);
    TEST_CHECK(cx->elapsedSec == 80);

    // 3. Gemini CLI session JSON
    const std::string geminiJson = R"({
        "sessionId": "gm-7",
        "workspace": "/src/app",
        "startTime": 1700003000,
        "lastUpdated": 1700003095,
        "messages": [
            {"type": "user", "content": "生成架构图"},
            {"type": "gemini", "model": "gemini-2.5-pro", "tokens": {"input": 3000, "output": 900}}
        ]
    })";
    auto gm = parseGeminiSessionContent(geminiJson, "fallback", 1700003100);
    TEST_CHECK(gm.has_value());
    TEST_CHECK(gm->id == "gm-7");
    TEST_CHECK(gm->provider == "antigravity");
    TEST_CHECK(gm->model == "gemini-2.5-pro");
    TEST_CHECK(gm->title == "生成架构图");
    TEST_CHECK(gm->inputTokens == 3000);
    TEST_CHECK(gm->outputTokens == 900);
}

void testStateMachineTransitionsPriorityAndQuotaLinkage() {
    SessionTracker tracker;
    MonitorConfig cfg;
    cfg.autoHideCompletedSeconds = 120;
    tracker.setConfig(cfg);

    std::vector<StatusTransitionEvent> callbackEvents;
    bool approvalCalled = false;
    bool focusCalled = false;
    tracker.setCallbacks(SessionCallbacks{
        .onTransition = [&](const StatusTransitionEvent& ev) { callbackEvents.push_back(ev); },
        .onApprovalDecision =
            [&](std::string_view sid, std::string_view apprId, bool approved, std::string_view) {
                approvalCalled = (sid == "s-claude" && apprId == "ap-1" && approved);
                return approvalCalled;
            },
        .onFocusWindowRequested =
            [&](std::string_view sid, uint32_t pid, uint64_t hwnd, std::string_view) {
                focusCalled = (sid == "s-claude" && pid == 9001 && hwnd == 555);
                return focusCalled;
            },
    });

    Session s1;
    s1.id = "s-codex";
    s1.source = "codex";
    s1.model = "gpt-5-codex";
    s1.title = "重构 IPC";
    s1.status = SessionStatus::Running;
    s1.startedAt = 1000;
    s1.updatedAt = 1010;
    s1.inputTokens = 10000;
    s1.outputTokens = 2000;
    TEST_CHECK(tracker.upsert(s1, 1010));
    TEST_CHECK(tracker.drainTransitions().empty()); // Running 不发提醒

    Session s2;
    s2.id = "s-claude";
    s2.source = "claude-code";
    s2.model = "claude-sonnet-4-5";
    s2.title = "运行集成测试";
    s2.status = SessionStatus::AwaitingApproval;
    s2.startedAt = 1005;
    s2.updatedAt = 1015;
    s2.inputTokens = 5000;
    s2.outputTokens = 1500;
    s2.approval.pid = 9001;
    s2.approval.hwnd = 555;
    s2.approval.approvalId = "ap-1";
    TEST_CHECK(tracker.upsert(s2, 1015));
    auto evs = tracker.drainTransitions();
    TEST_CHECK(evs.size() == 1);
    TEST_CHECK(evs[0].currentStatus == SessionStatus::AwaitingApproval);
    TEST_CHECK(callbackEvents.size() == 1);

    // 额度与 Token 联动快照
    std::vector<QuotaSummaryInput> quotas = {
        {.id = "claude-local",
         .provider = "claude",
         .name = "Claude",
         .status = "本机记录",
         .detail = "剩余 72.0%",
         .fiveHourPct = 72.0,
         .weeklyPct = 88.0,
         .remainingPct = 72.0},
        {.id = "codex-local",
         .provider = "codex",
         .name = "Codex",
         .status = "本机记录",
         .detail = "剩余 45.0%",
         .fiveHourPct = 45.0,
         .weeklyPct = 60.0,
         .remainingPct = 45.0},
    };
    auto snap = tracker.buildUnifiedSnapshot(quotas, 1060);
    TEST_CHECK(snap.sessions.size() == 2);
    // 优先级：AwaitingApproval 排在 Running 前面
    TEST_CHECK(snap.sessions[0].id == "s-claude");
    TEST_CHECK(snap.sessions[0].quota.available);
    TEST_CHECK(snap.sessions[0].quota.remainingPct == 72.0);
    TEST_CHECK(snap.sessions[1].id == "s-codex");
    TEST_CHECK(snap.sessions[1].quota.available);
    TEST_CHECK(snap.sessions[1].quota.remainingPct == 45.0);
    TEST_CHECK(snap.sessions[1].elapsedSec == 60); // 1060 - 1000
    TEST_CHECK(snap.activeCount == 2);
    TEST_CHECK(snap.awaitingApprovalCount == 1);
    TEST_CHECK(snap.totalInputTokens == 15000);
    TEST_CHECK(snap.totalOutputTokens == 3500);
    TEST_CHECK(snap.providerUsage.size() == 2);

    // 2B 回调验证
    TEST_CHECK(tracker.requestFocusWindow("s-claude"));
    TEST_CHECK(focusCalled);
    TEST_CHECK(tracker.submitApprovalDecision("s-claude", true, "ok"));
    TEST_CHECK(approvalCalled);
    auto afterAppr = tracker.find("s-claude");
    TEST_CHECK(afterAppr && afterAppr->status == SessionStatus::Running);
    TEST_CHECK(afterAppr->acknowledged);

    // 状态流转到 Completed 并自动隐藏
    s1.status = SessionStatus::Completed;
    s1.updatedAt = 1100;
    TEST_CHECK(tracker.upsert(s1, 1100));
    auto doneEvs = tracker.drainTransitions();
    TEST_CHECK(doneEvs.size() == 1);
    TEST_CHECK(doneEvs[0].currentStatus == SessionStatus::Completed);
    TEST_CHECK(tracker.acknowledge("s-codex"));
    TEST_CHECK(!tracker.acknowledge("s-codex")); // 重复已读应返回 false

    TEST_CHECK(!tracker.pruneExpired(1200)); // 100s < 120s
    TEST_CHECK(tracker.pruneExpired(1220));  // 120s >= 120s -> 自动隐藏
    TEST_CHECK(!tracker.find("s-codex").has_value());

    // 忽略后从可见快照隐藏
    TEST_CHECK(tracker.dismiss("s-claude"));
    auto emptySnap = tracker.buildUnifiedSnapshot(quotas, 1230);
    TEST_CHECK(emptySnap.sessions.empty());
}

void testDirectoryWatcherAndCleanup() {
    namespace fs = std::filesystem;
    auto tmpRoot = fs::temp_directory_path() / "dotisle_ai_session_test_dir";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "watch", ec);
    fs::create_directories(tmpRoot / "codex" / "sessions" / "2026" / "12" / "18", ec);

    auto watchFile = tmpRoot / "watch" / "agent1.json";
    {
        std::ofstream f(watchFile);
        f << R"({"id":"file-s1","tool":"cursor","model":"claude-sonnet-4","title":"编辑 UI","stage":"保存文件","status":"running","progress":30,"inputTokens":2200,"outputTokens":800})";
    }
    auto codexFile = tmpRoot / "codex" / "sessions" / "2026" / "12" / "18" / "rollout-001.jsonl";
    {
        std::ofstream f(codexFile);
        f << "{\"type\":\"session_meta\",\"timestamp\":1700005000,\"payload\":{\"id\":\"cx-watch\",\"cwd\":\"/app/"
             "DotIsle\",\"model\":\"gpt-5-codex\"}}\n";
        f << "{\"type\":\"event_msg\",\"timestamp\":1700005020,\"payload\":{\"type\":\"task_started\",\"title\":"
             "\"扫描测试\"}}\n";
    }

    SessionTracker tracker;
    auto probe = std::make_shared<MockProcessLivenessProbe>();
    probe->runningAgents.insert(SessionOrigin::Codex);
    tracker.setProcessLivenessProbe(probe);
    ScanPaths paths;
    paths.watchDir = tmpRoot / "watch";
    paths.codexDir = tmpRoot / "codex";

    TEST_CHECK(tracker.scanSources(paths, 1700005050));
    TEST_CHECK(tracker.find("file-s1").has_value());
    TEST_CHECK(tracker.find("cx-watch").has_value());

    // 无文件改动时二次扫描应零变化
    TEST_CHECK(!tracker.scanSources(paths, 1700005051));

    // 删除状态文件后应自动回收对应会话
    fs::remove(watchFile, ec);
    TEST_CHECK(tracker.scanSources(paths, 1700005055));
    TEST_CHECK(!tracker.find("file-s1").has_value());
    TEST_CHECK(tracker.find("cx-watch").has_value());

    fs::remove_all(tmpRoot, ec);
}

void testApprovalDecisionProtocolAndAtomicPersistence() {
    namespace fs = std::filesystem;
    auto tmpDir = fs::temp_directory_path() / "dotisle_ai_session_decisions_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);

    SessionTracker tracker;
    tracker.setDecisionDirectory(tmpDir);

    std::string cbSession;
    std::string cbApproval;
    bool cbApproved = false;
    std::string cbReason;
    int cbCount = 0;
    SessionCallbacks cb{};
    cb.onApprovalDecision = [&](std::string_view sid, std::string_view apprId, bool approved, std::string_view reason) {
        ++cbCount;
        cbSession = std::string(sid);
        cbApproval = std::string(apprId);
        cbApproved = approved;
        cbReason = std::string(reason);
        return true;
    };
    tracker.setCallbacks(std::move(cb));

    // 1. 不存在的会话应返回清晰错误
    auto missingRes = tracker.submitApprovalDecisionDetailed("no-such-session", "ap-0", true, "ok", 1700009000000);
    TEST_CHECK(!missingRes.success);
    TEST_CHECK(!missingRes.error.empty());

    // 2. 插入等待审批会话
    Session s;
    s.id = "sess-appr-1";
    s.source = "claude-code";
    s.model = "claude-sonnet-4-5";
    s.title = "执行迁移脚本";
    s.stage = "等待工具确认";
    s.status = SessionStatus::AwaitingApproval;
    s.startedAt = 1700008900;
    s.updatedAt = 1700008950;
    s.approval.pid = 4321;
    s.approval.hwnd = 98765;
    s.approval.approvalId = "../req/exec:42";
    s.approval.command = "ctest --output-on-failure";
    s.approval.prompt = "允许运行测试命令？";
    s.approval.workingDir = "D:\\Projects\\DotIsle";
    TEST_CHECK(tracker.upsert(s, 1700008950));

    // 3. 审批 ID 不匹配应拒绝
    auto mismatchRes = tracker.submitApprovalDecisionDetailed("sess-appr-1", "wrong-id", true, "go", 1700009000000);
    TEST_CHECK(!mismatchRes.success);
    TEST_CHECK(cbCount == 0);

    // 4. 正确批准 -> 原子写入 sanitized JSON 文件、触发回调、即时回到 Running 并清除待审批元数据（保留 pid/hwnd/workingDir）
    auto approveRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", true, "LGTM \"safe\"", 1700009001234);
    TEST_CHECK(approveRes.success);
    TEST_CHECK(cbCount == 1);
    TEST_CHECK(cbSession == "sess-appr-1");
    TEST_CHECK(cbApproval == "../req/exec:42");
    TEST_CHECK(cbApproved == true);
    TEST_CHECK(cbReason == "LGTM \"safe\"");
    TEST_CHECK(!approveRes.decisionFilePath.empty());
    TEST_CHECK(fs::exists(approveRes.decisionFilePath));

    // 检查文件名已做路径穿越消毒
    const std::string sanitized = sanitizeApprovalId("../req/exec:42");
    TEST_CHECK(sanitized.find('/') == std::string::npos);
    TEST_CHECK(sanitized.find('\\') == std::string::npos);
    TEST_CHECK(sanitized.find("..") == std::string::npos);
    TEST_CHECK(fs::path(approveRes.decisionFilePath).filename().string() == sanitized + ".json");

    // 检查原子写入的 JSON 内容
    {
        std::ifstream ifs(approveRes.decisionFilePath);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        TEST_CHECK(content.find("\"sessionId\":\"sess-appr-1\"") != std::string::npos);
        TEST_CHECK(content.find("\"approvalId\":\"../req/exec:42\"") != std::string::npos);
        TEST_CHECK(content.find("\"decision\":\"approve\"") != std::string::npos);
        TEST_CHECK(content.find("\"reason\":\"LGTM \\\"safe\\\"\"") != std::string::npos);
        TEST_CHECK(content.find("\"decidedAtMs\":1700009001234") != std::string::npos);
    }

    auto afterApprove = tracker.find("sess-appr-1");
    TEST_CHECK(afterApprove.has_value());
    TEST_CHECK(afterApprove->status == SessionStatus::Running);
    TEST_CHECK(afterApprove->acknowledged);
    TEST_CHECK(afterApprove->approval.approvalId.empty());
    TEST_CHECK(afterApprove->approval.command.empty());
    TEST_CHECK(afterApprove->approval.prompt.empty());
    // 窗口元数据应保留以便继续回跳
    TEST_CHECK(afterApprove->approval.pid == 4321);
    TEST_CHECK(afterApprove->approval.hwnd == 98765);
    TEST_CHECK(afterApprove->approval.workingDir == "D:\\Projects\\DotIsle");

    // 5. 重复提交同一会话（已非 AwaitingApproval）应被拦截
    auto dupRes = tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", true, "", 1700009002000);
    TEST_CHECK(!dupRes.success);
    TEST_CHECK(cbCount == 1);

    // 6. 即使重放相同 approvalId 回到 AwaitingApproval，也应被防重放集合拦截
    s.updatedAt = 1700009003;
    TEST_CHECK(tracker.upsert(s, 1700009003));
    auto replayRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", false, "replay", 1700009003500);
    TEST_CHECK(!replayRes.success);
    TEST_CHECK(cbCount == 1);

    // 7. 新的 approvalId 执行拒绝 -> 状态变为 Failed，写入 reject 决策文件，快照保留最近审批记录
    s.approval.approvalId = "req-reject-99";
    s.approval.command = "rm -rf /tmp/demo";
    s.updatedAt = 1700009005;
    TEST_CHECK(tracker.upsert(s, 1700009005));
    auto rejectRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "req-reject-99", false, "危险命令", 1700009006000);
    TEST_CHECK(rejectRes.success);
    TEST_CHECK(rejectRes.record.decision == "reject");
    TEST_CHECK(fs::exists(tmpDir / "req-reject-99.json"));

    auto afterReject = tracker.find("sess-appr-1");
    TEST_CHECK(afterReject.has_value());
    TEST_CHECK(afterReject->status == SessionStatus::Failed);
    TEST_CHECK(afterReject->stage.find("危险命令") != std::string::npos);
    TEST_CHECK(afterReject->approval.approvalId.empty());

    auto snap = tracker.buildUnifiedSnapshot({}, 1700009010);
    TEST_CHECK(snap.recentApprovals.size() == 2);
    TEST_CHECK(snap.recentApprovals[0].approvalId == "req-reject-99");
    TEST_CHECK(snap.recentApprovals[0].decision == "reject");
    TEST_CHECK(snap.recentApprovals[1].approvalId == "../req/exec:42");
    TEST_CHECK(snap.recentApprovals[1].decision == "approve");

    fs::remove_all(tmpDir, ec);
}

class MockWindowSystemProbe final : public IWindowSystemProbe {
public:
    std::map<uint64_t, WindowCandidateInfo> hwndMap;
    std::vector<WindowCandidateInfo> topWindows;
    std::map<uint32_t, uint32_t> parentPids;
    std::set<uint64_t> failActivateHwnds;
    std::vector<std::pair<uint64_t, bool>> activatedCalls;

    std::optional<WindowCandidateInfo> inspectHwnd(uint64_t hwnd) const override {
        auto it = hwndMap.find(hwnd);
        if (it == hwndMap.end()) return std::nullopt;
        return it->second;
    }

    std::vector<WindowCandidateInfo> enumerateTopLevelWindows() const override { return topWindows; }

    uint32_t queryParentPid(uint32_t pid) const override {
        auto it = parentPids.find(pid);
        return (it == parentPids.end()) ? 0 : it->second;
    }

    bool activateWindow(uint64_t hwnd, bool restoreIfMinimized, std::string& outError) override {
        activatedCalls.emplace_back(hwnd, restoreIfMinimized);
        if (failActivateHwnds.contains(hwnd)) {
            outError = "模拟激活失败";
            return false;
        }
        return true;
    }
};

void testWindowFocusAdapterFallbackOrder() {
    auto probe = std::make_shared<MockWindowSystemProbe>();
    auto adapter = std::make_shared<CascadingWindowFocusAdapter>(probe);

    SessionTracker tracker;
    tracker.setWindowFocusAdapter(adapter);

    // 准备模拟窗口与进程树: child(300) -> shell(200) -> WindowsTerminal(100)
    probe->parentPids[300] = 200;
    probe->parentPids[200] = 100;
    probe->parentPids[100] = 4;

    WindowCandidateInfo wtWin{
        .hwnd = 0x1001,
        .pid = 100,
        .visible = true,
        .minimized = true,
        .title = "Windows Terminal - DotIsle",
        .processName = "WindowsTerminal",
    };
    WindowCandidateInfo directPidWin{
        .hwnd = 0x2002,
        .pid = 500,
        .visible = true,
        .minimized = false,
        .title = "Code - DotIsle",
        .processName = "Code",
    };
    WindowCandidateInfo cursorWin{
        .hwnd = 0x3003,
        .pid = 800,
        .visible = true,
        .minimized = false,
        .title = "DotIsle - Cursor",
        .processName = "Cursor",
    };
    probe->hwndMap[0x9999] = WindowCandidateInfo{
        .hwnd = 0x9999,
        .pid = 999,
        .visible = true,
        .minimized = true,
        .title = "Direct HWND Terminal",
        .processName = "pwsh",
    };
    probe->topWindows = {wtWin, directPidWin, cursorWin};

    // 1. 优先命中 hwnd（且最小化窗口传入 restoreIfMinimized = true）
    {
        Session s;
        s.id = "focus-hwnd";
        s.title = "测试 hwnd";
        s.approval.hwnd = 0x9999;
        s.approval.pid = 500;
        s.approval.workingDir = "D:\\Work\\DotIsle";
        TEST_CHECK(tracker.upsert(s, 100));
        auto res = tracker.requestFocusWindowDetailed("focus-hwnd");
        TEST_CHECK(res.success);
        TEST_CHECK(res.matchedBy == WindowFocusMatch::Hwnd);
        TEST_CHECK(res.focusedHwnd == 0x9999);
        TEST_CHECK(!probe->activatedCalls.empty() && probe->activatedCalls.back().first == 0x9999 &&
                   probe->activatedCalls.back().second == true);
    }

    // 2. hwnd 失效时回退到精确 pid
    {
        Session s;
        s.id = "focus-pid";
        s.title = "测试 pid";
        s.approval.hwnd = 0xDEAD; // 不存在
        s.approval.pid = 500;
        TEST_CHECK(tracker.upsert(s, 101));
        auto res = tracker.requestFocusWindowDetailed("focus-pid");
        TEST_CHECK(res.success);
        TEST_CHECK(res.matchedBy == WindowFocusMatch::Pid);
        TEST_CHECK(res.focusedHwnd == 0x2002);
    }

    // 3. pid 无直接窗口时向上回溯父进程链命中宿主终端（300 -> 200 -> 100）
    {
        Session s;
        s.id = "focus-parent";
        s.title = "测试父进程链";
        s.approval.pid = 300;
        TEST_CHECK(tracker.upsert(s, 102));
        auto res = tracker.requestFocusWindowDetailed("focus-parent");
        TEST_CHECK(res.success);
        TEST_CHECK(res.matchedBy == WindowFocusMatch::ParentPid);
        TEST_CHECK(res.focusedHwnd == 0x1001);
        TEST_CHECK(res.focusedPid == 100);
    }

    // 4. hwnd/pid 均无命中时按 workingDir 目录名匹配 IDE/终端窗口标题
    {
        Session s;
        s.id = "focus-title";
        s.title = "测试标题匹配";
        s.approval.pid = 7777; // 不存在
        s.approval.workingDir = "C:\\Users\\dev\\DotIsle";
        TEST_CHECK(tracker.upsert(s, 103));
        auto res = tracker.requestFocusWindowDetailed("focus-title");
        TEST_CHECK(res.success);
        TEST_CHECK(res.matchedBy == WindowFocusMatch::Title);
        TEST_CHECK(res.focusedHwnd == 0x1001 || res.focusedHwnd == 0x2002 || res.focusedHwnd == 0x3003);
    }

    // 5. 窗口全部关闭时给出清晰降级错误而非静默失败
    {
        Session s;
        s.id = "focus-closed";
        s.title = "已关闭项目";
        s.approval.hwnd = 0xBAD0;
        s.approval.pid = 8888;
        s.approval.workingDir = "D:\\ClosedProjectXYZ";
        TEST_CHECK(tracker.upsert(s, 104));
        auto res = tracker.requestFocusWindowDetailed("focus-closed");
        TEST_CHECK(!res.success);
        TEST_CHECK(res.matchedBy == WindowFocusMatch::None);
        TEST_CHECK(!res.error.empty());
    }
}

void testBackgroundScanWorkerNonBlockingHandoff() {
    namespace fs = std::filesystem;
    const fs::path tmpRoot = fs::temp_directory_path() / "dotisle_ai_worker_test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot, ec);

    const fs::path watchFile = tmpRoot / "bg_session.json";
    {
        std::ofstream ofs(watchFile, std::ios::binary | std::ios::trunc);
        ofs << R"({"id":"bg-1","source":"claude-code","title":"Background Scan","status":"running","stage":"indexing"})";
    }

    MonitorConfig cfg{};
    cfg.enabled = true;
    cfg.watchDirectoryEnabled = true;
    cfg.claudeCode = false;
    cfg.codex = false;
    cfg.geminiCli = false;

    ScanPaths paths{};
    paths.watchDir = tmpRoot;

    // 1. Slow background scan must NOT block the caller thread on takePendingBatch() / requestRefresh()
    std::atomic<int> readyCount{0};
    std::atomic<bool> scanStarted{false};
    std::atomic<bool> allowFinish{false};

    SessionScanWorker worker;
    worker.start(
        cfg, paths, [&]() { readyCount.fetch_add(1, std::memory_order_release); }, 1500,
        [&](const MonitorConfig& c, const ScanPaths& p, int64_t nowSec,
            std::map<std::string, FileStamp, std::less<>>& stamps) {
            scanStarted.store(true, std::memory_order_release);
            while (!allowFinish.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return collectScanBatch(c, p, nowSec, stamps);
        });

    // Wait until background scan is actively in flight
    for (int i = 0; i < 200 && !scanStarted.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(scanStarted.load(std::memory_order_acquire));

    // Caller thread polling while slow scan is in flight must return immediately (< 50ms)
    const auto t0 = std::chrono::steady_clock::now();
    auto emptyBatch = worker.takePendingBatch();
    worker.requestRefresh();
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    TEST_CHECK(!emptyBatch.has_value());
    TEST_CHECK(elapsedMs < 50);

    // Let slow scan complete and verify batch handoff into SessionTracker
    allowFinish.store(true, std::memory_order_release);
    for (int i = 0; i < 200 && readyCount.load(std::memory_order_acquire) == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(readyCount.load(std::memory_order_acquire) >= 1);

    auto batch = worker.takePendingBatch();
    TEST_CHECK(batch.has_value() && batch->valid);

    SessionTracker tracker;
    tracker.setConfig(cfg);
    TEST_CHECK(tracker.applyScanBatch(std::move(*batch)));
    auto found = tracker.find("bg-1");
    TEST_CHECK(found.has_value() && found->title == "Background Scan");

    // 2. Delete file, trigger refresh, verify deleted-file cleanup via applyScanBatch
    fs::remove(watchFile, ec);
    const int beforeReady = readyCount.load(std::memory_order_acquire);
    worker.requestRefresh();
    for (int i = 0; i < 200 && readyCount.load(std::memory_order_acquire) == beforeReady; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto cleanupBatch = worker.takePendingBatch();
    TEST_CHECK(cleanupBatch.has_value() && cleanupBatch->valid);
    TEST_CHECK(tracker.applyScanBatch(std::move(*cleanupBatch)));
    TEST_CHECK(!tracker.find("bg-1").has_value());

    // 3. Disable monitoring -> worker stays idle and stops cleanly
    cfg.enabled = false;
    worker.updateConfig(cfg, paths);
    worker.stop();
    TEST_CHECK(!worker.running());

    fs::remove_all(tmpRoot, ec);
}

void testRecursiveWalkErrorResilienceAndWorkerExceptionGuard() {
    namespace fs = std::filesystem;
    const fs::path tmpRoot = fs::temp_directory_path() / "dotisle_ai_session_resilience_test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "claude" / "projects" / "valid", ec);
    fs::create_directories(tmpRoot / "codex" / "sessions" / "2026" / "12" / "20", ec);
    fs::create_directories(tmpRoot / "gemini" / "tmp" / "proj1" / "chats", ec);

    // Valid files alongside broken symlink and symlink loop
    {
        std::ofstream f(tmpRoot / "claude" / "projects" / "valid" / "ok.jsonl");
        f << "{\"type\":\"user\",\"sessionId\":\"cl-safe\",\"timestamp\":1700008000,\"message\":{\"content\":\"safe "
             "walk\"}}\n";
        f << "{\"type\":\"assistant\",\"sessionId\":\"cl-safe\",\"timestamp\":1700008010,\"message\":{\"model\":"
             "\"claude-sonnet-4-5\",\"stop_reason\":\"tool_use\"}}\n";
    }
    {
        std::ofstream f(tmpRoot / "codex" / "sessions" / "2026" / "12" / "20" / "rollout-safe.jsonl");
        f << "{\"type\":\"session_meta\",\"timestamp\":1700008000,\"payload\":{\"id\":\"cx-safe\",\"model\":\"gpt-5\"}}"
             "\n";
    }
    {
        std::ofstream f(tmpRoot / "gemini" / "tmp" / "proj1" / "chats" / "session-safe.json");
        f << R"({"sessionId":"gm-safe","startTime":1700008000,"lastUpdated":1700008010,"messages":[{"type":"user","content":"ok"}]})";
    }

    // Create a broken symlink and a directory symlink cycle (ignore if OS disallows symlinks)
    fs::create_symlink(tmpRoot / "nonexistent_target", tmpRoot / "claude" / "projects" / "broken.jsonl", ec);
    ec.clear();
    fs::create_directory_symlink(tmpRoot / "codex" / "sessions", tmpRoot / "codex" / "sessions" / "loop", ec);
    ec.clear();

    // Create an unreadable subdirectory on POSIX
    const fs::path deniedDir = tmpRoot / "gemini" / "tmp" / "denied";
    fs::create_directories(deniedDir, ec);
    fs::permissions(deniedDir, fs::perms::none, fs::perm_options::replace, ec);
    ec.clear();

    SessionTracker tracker;
    auto probe = std::make_shared<MockProcessLivenessProbe>();
    probe->runningAgents = {SessionOrigin::ClaudeCode, SessionOrigin::Codex, SessionOrigin::GeminiCli};
    tracker.setProcessLivenessProbe(probe);
    ScanPaths paths;
    paths.claudeDir = tmpRoot / "claude";
    paths.codexDir = tmpRoot / "codex";
    paths.geminiDir = tmpRoot / "gemini";

    // Must not throw or hang even with broken symlink, symlink loop, and permission-denied dir
    tracker.scanSources(paths, 1700008050);
    TEST_CHECK(tracker.find("cl-safe").has_value());
    TEST_CHECK(tracker.find("cx-safe").has_value());
    TEST_CHECK(tracker.find("gm-safe").has_value());

    // Restore permissions for cleanup
    fs::permissions(deniedDir, fs::perms::owner_all, fs::perm_options::replace, ec);
    fs::remove_all(tmpRoot, ec);

    // Worker must survive an exception thrown by the scanner and continue processing subsequent refreshes
    MonitorConfig cfg{};
    cfg.enabled = true;
    std::atomic<int> callCount{0};
    std::atomic<int> readyCount{0};

    SessionScanWorker worker;
    worker.start(
        cfg, ScanPaths{}, [&]() { readyCount.fetch_add(1, std::memory_order_release); }, 50,
        [&](const MonitorConfig&, const ScanPaths&, int64_t nowSec, std::map<std::string, FileStamp, std::less<>>&) {
            const int n = callCount.fetch_add(1, std::memory_order_acq_rel);
            if (n == 0) {
                throw std::runtime_error("simulated transient filesystem error");
            }
            ScanBatch b;
            b.valid = true;
            b.scannedAtSec = nowSec;
            return b;
        });

    for (int i = 0; i < 200 && readyCount.load(std::memory_order_acquire) == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(callCount.load(std::memory_order_acquire) >= 2);
    TEST_CHECK(readyCount.load(std::memory_order_acquire) >= 1);
    auto batch = worker.takePendingBatch();
    TEST_CHECK(batch.has_value() && batch->valid);
    worker.stop();
}

void testStaleHistoricalFilesNeverAppearOnIsland() {
    namespace fs = std::filesystem;
    const int64_t nowSec =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const int64_t threeYearsSec = 3LL * 365 * 24 * 3600;
    const int64_t staleSec = nowSec - threeYearsSec;

    // 1. 解析器严禁用 nowSec 伪造缺失时间戳的历史文件（覆盖 Claude Code / Codex / Gemini / WatchFile 全路径）
    {
        const std::string claudeNoTs =
            "{\"type\":\"user\",\"sessionId\":\"cl-no-ts\",\"message\":{\"content\":\"三年前旧任务\"}}\n"
            "{\"type\":\"assistant\",\"sessionId\":\"cl-no-ts\",\"message\":{\"stop_reason\":\"tool_use\"}}\n";
        auto parsedNoMtime = parseClaudeCodeSessionContent(claudeNoTs, "fallback", nowSec, 0);
        TEST_CHECK(parsedNoMtime.has_value());
        TEST_CHECK(parsedNoMtime->updatedAt == 0);
        TEST_CHECK(parsedNoMtime->status == SessionStatus::Idle);

        auto parsedOldMtime = parseClaudeCodeSessionContent(claudeNoTs, "fallback", nowSec, staleSec);
        TEST_CHECK(parsedOldMtime.has_value());
        TEST_CHECK(parsedOldMtime->updatedAt == staleSec);
        TEST_CHECK(parsedOldMtime->status == SessionStatus::Idle);

        // 即使历史记录停在 permission_request，无时间戳/过期时也不得伪造活跃审批
        const std::string claudeNoTsAppr =
            "{\"type\":\"permission_request\",\"sessionId\":\"cl-no-ts-appr\",\"tool_name\":\"Bash\"}\n";
        auto apprNoMtime = parseClaudeCodeSessionContent(claudeNoTsAppr, "fallback", nowSec, 0);
        TEST_CHECK(apprNoMtime.has_value());
        TEST_CHECK(apprNoMtime->updatedAt == 0);
        TEST_CHECK(apprNoMtime->status == SessionStatus::Idle);

        const std::string codexNoTs =
            "{\"type\":\"session_meta\",\"payload\":{\"id\":\"cx-no-ts\",\"cwd\":\"/repo/old\"}}\n"
            "{\"type\":\"event_msg\",\"payload\":{\"type\":\"task_started\",\"title\":\"陈年任务\"}}\n";
        auto cxNoMtime = parseCodexRolloutContent(codexNoTs, "fallback", nowSec, 0);
        TEST_CHECK(cxNoMtime.has_value());
        TEST_CHECK(cxNoMtime->updatedAt == 0);
        TEST_CHECK(cxNoMtime->status == SessionStatus::Idle);

        auto cxOldMtime = parseCodexRolloutContent(codexNoTs, "fallback", nowSec, staleSec);
        TEST_CHECK(cxOldMtime.has_value());
        TEST_CHECK(cxOldMtime->updatedAt == staleSec);
        TEST_CHECK(cxOldMtime->status == SessionStatus::Idle);

        const std::string geminiNoTs = R"({
            "sessionId": "gm-no-ts",
            "messages": [
                {"type": "user", "content": "陈年提问"},
                {"type": "gemini", "model": "gemini-2.5-pro"}
            ]
        })";
        auto gmNoMtime = parseGeminiSessionContent(geminiNoTs, "fallback", nowSec, 0);
        TEST_CHECK(gmNoMtime.has_value());
        TEST_CHECK(gmNoMtime->updatedAt == 0);
        TEST_CHECK(gmNoMtime->status == SessionStatus::Idle);

        auto gmOldMtime = parseGeminiSessionContent(geminiNoTs, "fallback", nowSec, staleSec);
        TEST_CHECK(gmOldMtime.has_value());
        TEST_CHECK(gmOldMtime->updatedAt == staleSec);
        TEST_CHECK(gmOldMtime->status == SessionStatus::Idle);

        // 非 IPC JSON 缺失 status 与时间戳时不得默认 running 或伪造 nowSec，且 upsert 不得接纳无时间戳非 IPC 会话
        auto watchNoFields =
            parseGenericSessionJson(R"({"id":"w-no-fields","source":"cursor"})", SessionOrigin::WatchFile, 0);
        TEST_CHECK(watchNoFields.size() == 1);
        TEST_CHECK(watchNoFields[0].updatedAt == 0);
        TEST_CHECK(watchNoFields[0].status == SessionStatus::Idle);

        SessionTracker strictTracker;
        TEST_CHECK(!strictTracker.upsert(*parsedNoMtime, nowSec));
        TEST_CHECK(!strictTracker.upsert(*cxNoMtime, nowSec));
        TEST_CHECK(!strictTracker.upsert(*gmNoMtime, nowSec));
        TEST_CHECK(!strictTracker.upsert(watchNoFields[0], nowSec));
        TEST_CHECK(strictTracker.totalCount() == 0);
    }

    // 2. 真实脏环境：3 年未修改且缺少 timestamp/ts 字段的旧 .claude / .codex / .gemini / watch 文件
    const fs::path tmpRoot = fs::temp_directory_path() / "dotisle_ai_stale_history_test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "watch", ec);
    fs::create_directories(tmpRoot / "claude" / "projects" / "ancient", ec);
    fs::create_directories(tmpRoot / "codex" / "sessions" / "2023" / "01" / "01", ec);
    fs::create_directories(tmpRoot / "gemini" / "tmp" / "old" / "chats", ec);

    const auto oldFileTime = fs::file_time_type::clock::now() - std::chrono::hours(24 * 365 * 3);

    const fs::path staleWatch = tmpRoot / "watch" / "ancient.json";
    {
        std::ofstream f(staleWatch);
        f << R"({"id":"watch-old","source":"cursor","title":"三年前状态","status":"running"})";
    }
    fs::last_write_time(staleWatch, oldFileTime, ec);

    const fs::path staleClaude = tmpRoot / "claude" / "projects" / "ancient" / "old.jsonl";
    {
        std::ofstream f(staleClaude);
        f << "{\"type\":\"user\",\"sessionId\":\"cl-ancient\",\"message\":{\"content\":\"三年前的会话\"}}\n";
        f << "{\"type\":\"assistant\",\"sessionId\":\"cl-ancient\",\"message\":{\"stop_reason\":\"tool_use\"}}\n";
    }
    fs::last_write_time(staleClaude, oldFileTime, ec);

    const fs::path staleCodex = tmpRoot / "codex" / "sessions" / "2023" / "01" / "01" / "rollout-ancient.jsonl";
    {
        std::ofstream f(staleCodex);
        f << "{\"type\":\"session_meta\",\"payload\":{\"id\":\"cx-ancient\",\"cwd\":\"/old\"}}\n";
        f << "{\"type\":\"event_msg\",\"payload\":{\"type\":\"task_started\",\"title\":\"三年前旧任务\"}}\n";
    }
    fs::last_write_time(staleCodex, oldFileTime, ec);

    const fs::path staleGemini = tmpRoot / "gemini" / "tmp" / "old" / "chats" / "session-ancient.json";
    {
        std::ofstream f(staleGemini);
        f << R"({"sessionId":"gm-ancient","messages":[{"type":"user","content":"三年前旧记录"}]})";
    }
    fs::last_write_time(staleGemini, oldFileTime, ec);

    ScanPaths paths;
    paths.watchDir = tmpRoot / "watch";
    paths.claudeDir = tmpRoot / "claude";
    paths.codexDir = tmpRoot / "codex";
    paths.geminiDir = tmpRoot / "gemini";

    // 2a. 对应进程未运行 -> 绝不上岛
    {
        auto probeNoneAlive = std::make_shared<MockProcessLivenessProbe>();
        SessionTracker tracker;
        tracker.setProcessLivenessProbe(probeNoneAlive);
        (void)tracker.scanSources(paths, nowSec);
        TEST_CHECK(tracker.totalCount() == 0);
        auto snap = tracker.buildUnifiedSnapshot({}, nowSec);
        TEST_CHECK(snap.sessions.empty());
        TEST_CHECK(!shouldShowOnIsland(snap));
    }

    // 2b. 即使所有 Agent 进程都在运行，陈年无时间戳文件仍绝不上岛
    {
        auto probeAllAlive = std::make_shared<MockProcessLivenessProbe>();
        probeAllAlive->runningAgents = {SessionOrigin::ClaudeCode, SessionOrigin::Codex, SessionOrigin::GeminiCli};
        SessionTracker tracker;
        tracker.setProcessLivenessProbe(probeAllAlive);
        (void)tracker.scanSources(paths, nowSec);
        TEST_CHECK(tracker.totalCount() == 0);
        auto snap = tracker.buildUnifiedSnapshot({}, nowSec);
        TEST_CHECK(snap.sessions.empty());
        TEST_CHECK(!shouldShowOnIsland(snap));
    }

    fs::remove_all(tmpRoot, ec);
}

void testProcessLivenessGatingAndAutoHideOnExit() {
    namespace fs = std::filesystem;
    const int64_t nowSec =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    // 验证真实系统进程存活探针基础行为（当前进程必须存活，PID 0 必为未运行）
    {
        const auto& sysProbe = defaultProcessLivenessProbe();
        TEST_CHECK(!sysProbe.isPidRunning(0));
#ifdef _WIN32
        TEST_CHECK(sysProbe.isPidRunning(static_cast<uint32_t>(GetCurrentProcessId())));
#elif defined(__linux__)
        TEST_CHECK(sysProbe.isPidRunning(static_cast<uint32_t>(::getpid())));
#endif
    }

    const fs::path tmpRoot = fs::temp_directory_path() / "dotisle_ai_liveness_test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "watch", ec);
    fs::create_directories(tmpRoot / "claude" / "projects" / "live", ec);
    fs::create_directories(tmpRoot / "codex" / "sessions" / "2026" / "12" / "20", ec);
    fs::create_directories(tmpRoot / "gemini" / "tmp" / "live" / "chats", ec);

    const fs::path claudeFile = tmpRoot / "claude" / "projects" / "live" / "sess.jsonl";
    {
        std::ofstream f(claudeFile);
        f << "{\"type\":\"user\",\"sessionId\":\"cl-live\",\"timestamp\":" << (nowSec - 20)
          << ",\"message\":{\"content\":\"实时任务\"}}\n";
        f << "{\"type\":\"assistant\",\"sessionId\":\"cl-live\",\"timestamp\":" << (nowSec - 5)
          << ",\"message\":{\"model\":\"claude-sonnet-4-5\",\"stop_reason\":\"tool_use\"}}\n";
    }
    const fs::path codexFile = tmpRoot / "codex" / "sessions" / "2026" / "12" / "20" / "rollout-live.jsonl";
    {
        std::ofstream f(codexFile);
        f << "{\"type\":\"session_meta\",\"timestamp\":" << (nowSec - 15)
          << ",\"payload\":{\"id\":\"cx-live\",\"cwd\":\"/repo/DotIsle\"}}\n";
        f << "{\"type\":\"event_msg\",\"timestamp\":" << (nowSec - 5)
          << ",\"payload\":{\"type\":\"task_started\",\"title\":\"实时修复\"}}\n";
    }
    const fs::path geminiFile = tmpRoot / "gemini" / "tmp" / "live" / "chats" / "session-live.json";
    {
        std::ofstream f(geminiFile);
        f << "{\"sessionId\":\"gm-live\",\"status\":\"running\",\"title\":\"Gemini 实时分析\",\"updatedAt\":"
          << (nowSec - 5) << "}";
    }
    const fs::path watchPidFile = tmpRoot / "watch" / "pid_agent.json";
    {
        std::ofstream f(watchPidFile);
        f << R"({"id":"watch-pid","source":"cursor","title":"本地活跃","status":"running","pid":54321})";
    }

    auto probe = std::make_shared<MockProcessLivenessProbe>();
    // 初始：所有 Agent 进程均未运行，PID 54321 也未存活 -> 全部不得上岛
    SessionTracker tracker;
    tracker.setProcessLivenessProbe(probe);
    ScanPaths paths;
    paths.watchDir = tmpRoot / "watch";
    paths.claudeDir = tmpRoot / "claude";
    paths.codexDir = tmpRoot / "codex";
    paths.geminiDir = tmpRoot / "gemini";

    (void)tracker.scanSources(paths, nowSec);
    TEST_CHECK(tracker.totalCount() == 0);
    TEST_CHECK(!shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, nowSec)));

    // 启动 Claude Code、Gemini CLI 与 PID 54321 -> 仅对应的活跃会话上岛，未启动的 Codex 不上岛
    probe->runningAgents.insert(SessionOrigin::ClaudeCode);
    probe->runningAgents.insert(SessionOrigin::GeminiCli);
    probe->alivePids.insert(54321);
    TEST_CHECK(tracker.scanSources(paths, nowSec + 1));
    TEST_CHECK(tracker.find("cl-live").has_value());
    TEST_CHECK(tracker.find("gm-live").has_value());
    TEST_CHECK(tracker.find("watch-pid").has_value());
    TEST_CHECK(!tracker.find("cx-live").has_value());
    {
        auto snap = tracker.buildUnifiedSnapshot({}, nowSec + 1);
        TEST_CHECK(snap.sessions.size() == 3);
        TEST_CHECK(snap.activeCount == 3);
        TEST_CHECK(shouldShowOnIsland(snap));
    }

    // 关闭 Claude Code、Gemini CLI 进程并结束 PID 54321 -> 下次轮询自动从快照与灵动岛移除隐藏
    probe->runningAgents.erase(SessionOrigin::ClaudeCode);
    probe->runningAgents.erase(SessionOrigin::GeminiCli);
    probe->alivePids.erase(54321);
    TEST_CHECK(tracker.scanSources(paths, nowSec + 2));
    TEST_CHECK(!tracker.find("cl-live").has_value());
    TEST_CHECK(!tracker.find("gm-live").has_value());
    TEST_CHECK(!tracker.find("watch-pid").has_value());
    {
        auto snap = tracker.buildUnifiedSnapshot({}, nowSec + 2);
        TEST_CHECK(snap.sessions.empty());
        TEST_CHECK(!shouldShowOnIsland(snap));
    }

    // 启动 Codex 后仅通过 pruneExpired 也能在进程退出后自动回收
    probe->runningAgents.insert(SessionOrigin::Codex);
    TEST_CHECK(tracker.scanSources(paths, nowSec + 3));
    TEST_CHECK(tracker.find("cx-live").has_value());
    probe->runningAgents.erase(SessionOrigin::Codex);
    TEST_CHECK(tracker.pruneExpired(nowSec + 4));
    TEST_CHECK(!tracker.find("cx-live").has_value());
    TEST_CHECK(!shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, nowSec + 4)));

    fs::remove_all(tmpRoot, ec);
}

void testIslandVisibilityPredicateAndProcessNameMatching() {
    // 1. 进程名匹配规则验证
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::ClaudeCode, "claude"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::ClaudeCode, "Claude.exe"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::ClaudeCode, "C:\\tools\\claude-code.exe"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::Codex, "codex.exe"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::Codex, "codex-cli"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::GeminiCli, "gemini.exe"));
    TEST_CHECK(matchesAgentProcessName(SessionOrigin::GeminiCli, "gemini-cli.exe"));
    TEST_CHECK(!matchesAgentProcessName(SessionOrigin::ClaudeCode, "node.exe"));
    TEST_CHECK(!matchesAgentProcessName(SessionOrigin::ClaudeCode, "Code.exe"));
    TEST_CHECK(!matchesAgentProcessName(SessionOrigin::Codex, "chrome.exe"));
    TEST_CHECK(!matchesAgentProcessName(SessionOrigin::GeminiCli, ""));

    // 1b. npm/bun/deno 启动的 CLI 命令行特征匹配（覆盖 Windows 反斜杠路径、Linux 路径与反例防误报）
    TEST_CHECK(matchesAgentCommandLine(
        SessionOrigin::ClaudeCode,
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@anthropic-ai\claude-code\cli.js")"));
    TEST_CHECK(
        matchesAgentCommandLine(SessionOrigin::ClaudeCode,
                                "/usr/bin/node /usr/local/lib/node_modules/@anthropic-ai/claude-code/cli.js --resume"));
    TEST_CHECK(matchesAgentCommandLine(SessionOrigin::ClaudeCode, "bun /opt/tools/claude-code/cli.mjs"));
    TEST_CHECK(!matchesAgentCommandLine(
        SessionOrigin::Codex,
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@anthropic-ai\claude-code\cli.js")"));

    TEST_CHECK(matchesAgentCommandLine(
        SessionOrigin::Codex,
        R"(C:\Program Files\nodejs\node.exe C:\Users\dev\AppData\Roaming\npm\node_modules\@openai\codex\bin\codex.js)"));
    TEST_CHECK(matchesAgentCommandLine(SessionOrigin::Codex, "/usr/local/bin/node /home/dev/.nvm/bin/codex.js"));
    TEST_CHECK(matchesAgentCommandLine(SessionOrigin::Codex, "bun.exe C:\\tools\\codex-cli\\dist\\index.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::ClaudeCode, "/usr/local/bin/node /home/dev/.nvm/bin/codex.js"));

    TEST_CHECK(matchesAgentCommandLine(
        SessionOrigin::GeminiCli,
        R"("C:\Program Files\nodejs\node.exe" "C:\Users\dev\AppData\Roaming\npm\node_modules\@google\gemini-cli\dist\index.js")"));
    TEST_CHECK(matchesAgentCommandLine(SessionOrigin::GeminiCli,
                                       "/usr/bin/node /usr/local/lib/node_modules/gemini-cli/dist/index.js"));
    TEST_CHECK(matchesAgentCommandLine(SessionOrigin::GeminiCli, "deno /opt/gemini-cli/bundle/gemini.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::GeminiCli,
                                        R"(C:\Program Files\nodejs\node.exe C:\Users\dev\bin\codex.js)"));

    // 普通 node/bun/deno 进程、无关目录名与非 CLI 来源绝不得误报
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::ClaudeCode, "node.exe server.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::Codex, "node.exe server.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::GeminiCli, "node.exe server.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::ClaudeCode, "node /home/dev/my-claude-app/index.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::Codex, R"(node.exe C:\work\codex-docs\build.js)"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::GeminiCli, "node /home/dev/gemini-demo/server.js"));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::ClaudeCode, ""));
    TEST_CHECK(!matchesAgentCommandLine(SessionOrigin::WatchFile, "@anthropic-ai/claude-code"));

    // 2. model.cpp 灵动岛组件激活条件 shouldShowOnIsland 验证
    UnifiedSnapshot emptySnap{};
    TEST_CHECK(!shouldShowOnIsland(emptySnap));

    SessionTracker tracker;
    Session idleSess;
    idleSess.id = "idle-1";
    idleSess.source = "claude-code";
    idleSess.status = SessionStatus::Idle;
    idleSess.updatedAt = 1000;
    TEST_CHECK(tracker.upsert(idleSess, 1000));
    auto idleSnap = tracker.buildUnifiedSnapshot({}, 1005);
    TEST_CHECK(idleSnap.sessions.empty());
    TEST_CHECK(!shouldShowOnIsland(idleSnap));
    TEST_CHECK(tracker.pruneExpired(1005));
    TEST_CHECK(!tracker.find("idle-1").has_value());

    Session doneSess;
    doneSess.id = "done-1";
    doneSess.source = "codex";
    doneSess.status = SessionStatus::Completed;
    doneSess.updatedAt = 1010;
    TEST_CHECK(tracker.upsert(doneSess, 1010));
    // 未读刚完成允许短暂提示
    TEST_CHECK(shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, 1015)));
    // 已读后不再占用灵动岛
    TEST_CHECK(tracker.acknowledge("done-1"));
    TEST_CHECK(!shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, 1016)));

    // 真实运行中会话必须激活灵动岛
    Session runSess;
    runSess.id = "run-1";
    runSess.source = "claude-code";
    runSess.status = SessionStatus::Running;
    runSess.updatedAt = 1020;
    TEST_CHECK(tracker.upsert(runSess, 1020));
    TEST_CHECK(shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, 1025)));
    TEST_CHECK(tracker.dismiss("run-1"));
    TEST_CHECK(!shouldShowOnIsland(tracker.buildUnifiedSnapshot({}, 1026)));
}

} // namespace

int main() {
    testGenericSessionParsingAndProviderInference();
    testCliAdapters();
    testStateMachineTransitionsPriorityAndQuotaLinkage();
    testDirectoryWatcherAndCleanup();
    testApprovalDecisionProtocolAndAtomicPersistence();
    testWindowFocusAdapterFallbackOrder();
    testBackgroundScanWorkerNonBlockingHandoff();
    testRecursiveWalkErrorResilienceAndWorkerExceptionGuard();
    testStaleHistoricalFilesNeverAppearOnIsland();
    testProcessLivenessGatingAndAutoHideOnExit();
    testIslandVisibilityPredicateAndProcessNameMatching();
    std::cout << "ai_session_test: all tests passed!\n";
    return 0;
}
