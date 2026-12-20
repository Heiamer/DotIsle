#include "ai_session.h"

#include <atomic>
#include <cassert>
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
    assert(list.size() == 1);
    const auto& s = list[0];
    assert(s.id == "sess-001");
    assert(s.source == "claude-code");
    assert(s.provider == "claude");
    assert(s.model == "claude-sonnet-4-5");
    assert(s.workspace == "DotIsle");
    assert(s.title == "实现 AI 会话追踪引擎");
    assert(s.stage == "编写单元测试");
    assert(s.status == SessionStatus::Running);
    assert(s.elapsedSec == 125);
    assert(s.progress == 68.0);
    assert(s.inputTokens == 12400);
    assert(s.outputTokens == 3100);
    assert(s.approval.pid == 4242);
    assert(s.approval.hwnd == 1048576);
    assert(s.approval.approvalId == "appr-77");

    // Batch {"sessions":[...]} + fractional progress (0.45 -> 45%)
    const std::string batchJson = R"({
        "sessions": [
            {"id": "b1", "source": "codex", "model": "gpt-5-codex", "status": "awaiting_approval", "progress": 0.45},
            {"id": "b2", "source": "gemini-cli", "model": "gemini-2.5-pro", "status": "done", "tokens": {"input": 500, "output": 250}}
        ]
    })";
    auto batch = parseGenericSessionJson(batchJson, SessionOrigin::WatchFile, 1700000300);
    assert(batch.size() == 2);
    assert(batch[0].provider == "codex");
    assert(batch[0].status == SessionStatus::AwaitingApproval);
    assert(batch[0].progress == 45.0);
    assert(batch[1].provider == "antigravity");
    assert(batch[1].status == SessionStatus::Completed);
    assert(batch[1].inputTokens == 500);
    assert(batch[1].outputTokens == 250);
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
    assert(cl.has_value());
    assert(cl->id == "cl-99");
    assert(cl->provider == "claude");
    assert(cl->workspace == "dotisle");
    assert(cl->title == "重构渲染管线");
    assert(cl->model == "claude-opus-4");
    assert(cl->status == SessionStatus::AwaitingApproval);
    assert(cl->inputTokens == 8000);
    assert(cl->outputTokens == 1200);
    assert(cl->approval.approvalId == "req-9");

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
    assert(cx.has_value());
    assert(cx->id == "cx-12");
    assert(cx->provider == "codex");
    assert(cx->workspace == "DotIsle");
    assert(cx->title == "修复构建警告");
    assert(cx->status == SessionStatus::Completed);
    assert(cx->inputTokens == 15000);
    assert(cx->outputTokens == 4500);
    assert(cx->elapsedSec == 80);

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
    assert(gm.has_value());
    assert(gm->id == "gm-7");
    assert(gm->provider == "antigravity");
    assert(gm->model == "gemini-2.5-pro");
    assert(gm->title == "生成架构图");
    assert(gm->inputTokens == 3000);
    assert(gm->outputTokens == 900);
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
    assert(tracker.upsert(s1, 1010));
    assert(tracker.drainTransitions().empty()); // Running 不发提醒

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
    assert(tracker.upsert(s2, 1015));
    auto evs = tracker.drainTransitions();
    assert(evs.size() == 1);
    assert(evs[0].currentStatus == SessionStatus::AwaitingApproval);
    assert(callbackEvents.size() == 1);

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
    assert(snap.sessions.size() == 2);
    // 优先级：AwaitingApproval 排在 Running 前面
    assert(snap.sessions[0].id == "s-claude");
    assert(snap.sessions[0].quota.available);
    assert(snap.sessions[0].quota.remainingPct == 72.0);
    assert(snap.sessions[1].id == "s-codex");
    assert(snap.sessions[1].quota.available);
    assert(snap.sessions[1].quota.remainingPct == 45.0);
    assert(snap.sessions[1].elapsedSec == 60); // 1060 - 1000
    assert(snap.activeCount == 2);
    assert(snap.awaitingApprovalCount == 1);
    assert(snap.totalInputTokens == 15000);
    assert(snap.totalOutputTokens == 3500);
    assert(snap.providerUsage.size() == 2);

    // 2B 回调验证
    assert(tracker.requestFocusWindow("s-claude"));
    assert(focusCalled);
    assert(tracker.submitApprovalDecision("s-claude", true, "ok"));
    assert(approvalCalled);
    auto afterAppr = tracker.find("s-claude");
    assert(afterAppr && afterAppr->status == SessionStatus::Running);
    assert(afterAppr->acknowledged);

    // 状态流转到 Completed 并自动隐藏
    s1.status = SessionStatus::Completed;
    s1.updatedAt = 1100;
    assert(tracker.upsert(s1, 1100));
    auto doneEvs = tracker.drainTransitions();
    assert(doneEvs.size() == 1);
    assert(doneEvs[0].currentStatus == SessionStatus::Completed);
    assert(tracker.acknowledge("s-codex"));
    assert(!tracker.acknowledge("s-codex")); // 重复已读应返回 false

    assert(!tracker.pruneExpired(1200)); // 100s < 120s
    assert(tracker.pruneExpired(1220));  // 120s >= 120s -> 自动隐藏
    assert(!tracker.find("s-codex").has_value());

    // 忽略后从可见快照隐藏
    assert(tracker.dismiss("s-claude"));
    auto emptySnap = tracker.buildUnifiedSnapshot(quotas, 1230);
    assert(emptySnap.sessions.empty());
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
    ScanPaths paths;
    paths.watchDir = tmpRoot / "watch";
    paths.codexDir = tmpRoot / "codex";

    assert(tracker.scanSources(paths, 1700005050));
    assert(tracker.find("file-s1").has_value());
    assert(tracker.find("cx-watch").has_value());

    // 无文件改动时二次扫描应零变化
    assert(!tracker.scanSources(paths, 1700005051));

    // 删除状态文件后应自动回收对应会话
    fs::remove(watchFile, ec);
    assert(tracker.scanSources(paths, 1700005055));
    assert(!tracker.find("file-s1").has_value());
    assert(tracker.find("cx-watch").has_value());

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
    assert(!missingRes.success);
    assert(!missingRes.error.empty());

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
    assert(tracker.upsert(s, 1700008950));

    // 3. 审批 ID 不匹配应拒绝
    auto mismatchRes = tracker.submitApprovalDecisionDetailed("sess-appr-1", "wrong-id", true, "go", 1700009000000);
    assert(!mismatchRes.success);
    assert(cbCount == 0);

    // 4. 正确批准 -> 原子写入 sanitized JSON 文件、触发回调、即时回到 Running 并清除待审批元数据（保留 pid/hwnd/workingDir）
    auto approveRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", true, "LGTM \"safe\"", 1700009001234);
    assert(approveRes.success);
    assert(cbCount == 1);
    assert(cbSession == "sess-appr-1");
    assert(cbApproval == "../req/exec:42");
    assert(cbApproved == true);
    assert(cbReason == "LGTM \"safe\"");
    assert(!approveRes.decisionFilePath.empty());
    assert(fs::exists(approveRes.decisionFilePath));

    // 检查文件名已做路径穿越消毒
    const std::string sanitized = sanitizeApprovalId("../req/exec:42");
    assert(sanitized.find('/') == std::string::npos);
    assert(sanitized.find('\\') == std::string::npos);
    assert(sanitized.find("..") == std::string::npos);
    assert(fs::path(approveRes.decisionFilePath).filename().string() == sanitized + ".json");

    // 检查原子写入的 JSON 内容
    {
        std::ifstream ifs(approveRes.decisionFilePath);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        assert(content.find("\"sessionId\":\"sess-appr-1\"") != std::string::npos);
        assert(content.find("\"approvalId\":\"../req/exec:42\"") != std::string::npos);
        assert(content.find("\"decision\":\"approve\"") != std::string::npos);
        assert(content.find("\"reason\":\"LGTM \\\"safe\\\"\"") != std::string::npos);
        assert(content.find("\"decidedAtMs\":1700009001234") != std::string::npos);
    }

    auto afterApprove = tracker.find("sess-appr-1");
    assert(afterApprove.has_value());
    assert(afterApprove->status == SessionStatus::Running);
    assert(afterApprove->acknowledged);
    assert(afterApprove->approval.approvalId.empty());
    assert(afterApprove->approval.command.empty());
    assert(afterApprove->approval.prompt.empty());
    // 窗口元数据应保留以便继续回跳
    assert(afterApprove->approval.pid == 4321);
    assert(afterApprove->approval.hwnd == 98765);
    assert(afterApprove->approval.workingDir == "D:\\Projects\\DotIsle");

    // 5. 重复提交同一会话（已非 AwaitingApproval）应被拦截
    auto dupRes = tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", true, "", 1700009002000);
    assert(!dupRes.success);
    assert(cbCount == 1);

    // 6. 即使重放相同 approvalId 回到 AwaitingApproval，也应被防重放集合拦截
    s.updatedAt = 1700009003;
    assert(tracker.upsert(s, 1700009003));
    auto replayRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "../req/exec:42", false, "replay", 1700009003500);
    assert(!replayRes.success);
    assert(cbCount == 1);

    // 7. 新的 approvalId 执行拒绝 -> 状态变为 Failed，写入 reject 决策文件，快照保留最近审批记录
    s.approval.approvalId = "req-reject-99";
    s.approval.command = "rm -rf /tmp/demo";
    s.updatedAt = 1700009005;
    assert(tracker.upsert(s, 1700009005));
    auto rejectRes =
        tracker.submitApprovalDecisionDetailed("sess-appr-1", "req-reject-99", false, "危险命令", 1700009006000);
    assert(rejectRes.success);
    assert(rejectRes.record.decision == "reject");
    assert(fs::exists(tmpDir / "req-reject-99.json"));

    auto afterReject = tracker.find("sess-appr-1");
    assert(afterReject.has_value());
    assert(afterReject->status == SessionStatus::Failed);
    assert(afterReject->stage.find("危险命令") != std::string::npos);
    assert(afterReject->approval.approvalId.empty());

    auto snap = tracker.buildUnifiedSnapshot({}, 1700009010);
    assert(snap.recentApprovals.size() == 2);
    assert(snap.recentApprovals[0].approvalId == "req-reject-99");
    assert(snap.recentApprovals[0].decision == "reject");
    assert(snap.recentApprovals[1].approvalId == "../req/exec:42");
    assert(snap.recentApprovals[1].decision == "approve");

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
        assert(tracker.upsert(s, 100));
        auto res = tracker.requestFocusWindowDetailed("focus-hwnd");
        assert(res.success);
        assert(res.matchedBy == WindowFocusMatch::Hwnd);
        assert(res.focusedHwnd == 0x9999);
        assert(!probe->activatedCalls.empty() && probe->activatedCalls.back().first == 0x9999 &&
               probe->activatedCalls.back().second == true);
    }

    // 2. hwnd 失效时回退到精确 pid
    {
        Session s;
        s.id = "focus-pid";
        s.title = "测试 pid";
        s.approval.hwnd = 0xDEAD; // 不存在
        s.approval.pid = 500;
        assert(tracker.upsert(s, 101));
        auto res = tracker.requestFocusWindowDetailed("focus-pid");
        assert(res.success);
        assert(res.matchedBy == WindowFocusMatch::Pid);
        assert(res.focusedHwnd == 0x2002);
    }

    // 3. pid 无直接窗口时向上回溯父进程链命中宿主终端（300 -> 200 -> 100）
    {
        Session s;
        s.id = "focus-parent";
        s.title = "测试父进程链";
        s.approval.pid = 300;
        assert(tracker.upsert(s, 102));
        auto res = tracker.requestFocusWindowDetailed("focus-parent");
        assert(res.success);
        assert(res.matchedBy == WindowFocusMatch::ParentPid);
        assert(res.focusedHwnd == 0x1001);
        assert(res.focusedPid == 100);
    }

    // 4. hwnd/pid 均无命中时按 workingDir 目录名匹配 IDE/终端窗口标题
    {
        Session s;
        s.id = "focus-title";
        s.title = "测试标题匹配";
        s.approval.pid = 7777; // 不存在
        s.approval.workingDir = "C:\\Users\\dev\\DotIsle";
        assert(tracker.upsert(s, 103));
        auto res = tracker.requestFocusWindowDetailed("focus-title");
        assert(res.success);
        assert(res.matchedBy == WindowFocusMatch::Title);
        assert(res.focusedHwnd == 0x1001 || res.focusedHwnd == 0x2002 || res.focusedHwnd == 0x3003);
    }

    // 5. 窗口全部关闭时给出清晰降级错误而非静默失败
    {
        Session s;
        s.id = "focus-closed";
        s.title = "已关闭项目";
        s.approval.hwnd = 0xBAD0;
        s.approval.pid = 8888;
        s.approval.workingDir = "D:\\ClosedProjectXYZ";
        assert(tracker.upsert(s, 104));
        auto res = tracker.requestFocusWindowDetailed("focus-closed");
        assert(!res.success);
        assert(res.matchedBy == WindowFocusMatch::None);
        assert(!res.error.empty());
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
    assert(scanStarted.load(std::memory_order_acquire));

    // Caller thread polling while slow scan is in flight must return immediately (< 50ms)
    const auto t0 = std::chrono::steady_clock::now();
    auto emptyBatch = worker.takePendingBatch();
    worker.requestRefresh();
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    assert(!emptyBatch.has_value());
    assert(elapsedMs < 50);

    // Let slow scan complete and verify batch handoff into SessionTracker
    allowFinish.store(true, std::memory_order_release);
    for (int i = 0; i < 200 && readyCount.load(std::memory_order_acquire) == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(readyCount.load(std::memory_order_acquire) >= 1);

    auto batch = worker.takePendingBatch();
    assert(batch.has_value() && batch->valid);

    SessionTracker tracker;
    tracker.setConfig(cfg);
    assert(tracker.applyScanBatch(std::move(*batch)));
    auto found = tracker.find("bg-1");
    assert(found.has_value() && found->title == "Background Scan");

    // 2. Delete file, trigger refresh, verify deleted-file cleanup via applyScanBatch
    fs::remove(watchFile, ec);
    const int beforeReady = readyCount.load(std::memory_order_acquire);
    worker.requestRefresh();
    for (int i = 0; i < 200 && readyCount.load(std::memory_order_acquire) == beforeReady; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    auto cleanupBatch = worker.takePendingBatch();
    assert(cleanupBatch.has_value() && cleanupBatch->valid);
    assert(tracker.applyScanBatch(std::move(*cleanupBatch)));
    assert(!tracker.find("bg-1").has_value());

    // 3. Disable monitoring -> worker stays idle and stops cleanly
    cfg.enabled = false;
    worker.updateConfig(cfg, paths);
    worker.stop();
    assert(!worker.running());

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
    ScanPaths paths;
    paths.claudeDir = tmpRoot / "claude";
    paths.codexDir = tmpRoot / "codex";
    paths.geminiDir = tmpRoot / "gemini";

    // Must not throw or hang even with broken symlink, symlink loop, and permission-denied dir
    tracker.scanSources(paths, 1700008050);
    assert(tracker.find("cl-safe").has_value());
    assert(tracker.find("cx-safe").has_value());
    assert(tracker.find("gm-safe").has_value());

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
    assert(callCount.load(std::memory_order_acquire) >= 2);
    assert(readyCount.load(std::memory_order_acquire) >= 1);
    auto batch = worker.takePendingBatch();
    assert(batch.has_value() && batch->valid);
    worker.stop();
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
    std::cout << "ai_session_test: all tests passed!\n";
    return 0;
}
