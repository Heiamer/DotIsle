#include "ai_session.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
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

} // namespace

int main() {
    testGenericSessionParsingAndProviderInference();
    testCliAdapters();
    testStateMachineTransitionsPriorityAndQuotaLinkage();
    testDirectoryWatcherAndCleanup();
    std::cout << "ai_session_test: all tests passed!\n";
    return 0;
}
