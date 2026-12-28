// 纯 C++23 AI 问答点击/审批索引路由与空回复校验单元测试（支持 Linux ASan/UBSan 与 Windows MSVC CTest）。
// 覆盖：0/1/3/4/5/6/7 个选项、控制槽位唯一映射（绝不折叠到 Option 4）、handoff/cancel/dismiss、
// 空回复/空白回复/问答误批准拦截、非法索引与畸形 payload、Hook 决策与 resolveAction 状态一致性。

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "ai_session_hooks.h"
#include "ai_session_routing.h"
#include "music.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;
int g_passed = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));    \
            ++g_failures;                                                     \
        } else {                                                              \
            ++g_passed;                                                       \
        }                                                                     \
    } while (0)

using namespace island;
using namespace island::ai_session;
using namespace island::ai_session::routing;

AiSession makeQuestionSession(size_t optionCount, std::string pendingTok = "tok-q1") {
    AiSession s;
    s.id = "claude-s-qa";
    s.agent = AgentKind::Claude;
    s.agentId = "claude";
    s.displayName = "Claude Code";
    s.status = SessionStatus::WaitingApproval;
    s.promptKind = PromptKind::Question;
    s.hookEventName = "PreToolUse";
    s.pendingToken = std::move(pendingTok);
    s.questionHeader = "架构选择";
    s.questionText = "请选择构建方案？";

    AskQuestionItem qi;
    qi.header = s.questionHeader;
    qi.question = s.questionText;
    qi.multiSelect = false;
    for (size_t i = 0; i < optionCount; ++i) {
        QuestionOption opt;
        opt.label = "Option " + std::to_string(i + 1);
        opt.description = "Desc " + std::to_string(i + 1);
        s.options.push_back(opt);
        qi.options.push_back(opt);
    }
    s.questions.push_back(std::move(qi));
    return s;
}

AiSession makePermissionSession(std::string pendingTok = "tok-p1") {
    AiSession s;
    s.id = "claude-s-perm";
    s.agent = AgentKind::Claude;
    s.agentId = "claude";
    s.displayName = "Claude Code";
    s.status = SessionStatus::WaitingApproval;
    s.promptKind = PromptKind::Permission;
    s.hookEventName = "PermissionRequest";
    s.pendingToken = std::move(pendingTok);
    s.currentTool = "Bash";
    s.approvalPrompt = "Run cmake --build?";
    return s;
}

void testControlSlotsNeverFoldToOption4() {
    // 1. 验证 0..7 每个索引均映射到唯一 Control，且往返一致
    std::set<Control> seen;
    for (unsigned i = 0; i < kMaxExtensionButtons; ++i) {
        const Control ctrl = extensionButtonControl(i);
        CHECK(ctrl != Control::none, "slot 0..7 must not be Control::none");
        CHECK(isExtensionButtonControl(ctrl), "slot 0..7 must satisfy isExtensionButtonControl");
        CHECK(extensionButtonIndex(ctrl) == static_cast<int>(i), "extensionButtonIndex round-trip must match");
        CHECK(seen.insert(ctrl).second, "each extension button index must map to a unique Control enum");
    }
    // 2. 越界索引必须返回 Control::none，绝不折叠到 extensionFourth
    CHECK(extensionButtonControl(8) == Control::none, "index 8 must return Control::none");
    CHECK(extensionButtonControl(99) == Control::none, "index 99 must return Control::none");
    CHECK(extensionButtonIndex(Control::none) == -1, "Control::none index must be -1");
    CHECK(!isExtensionButtonControl(Control::surface), "Control::surface is not extension button");
}

void testQuestionOptionCounts0To7AndHandoffRouting() {
    const std::vector<size_t> counts = {0, 1, 3, 4, 5, 6, 7};
    for (const size_t n : counts) {
        const AiSession s = makeQuestionSession(n, "tok-" + std::to_string(n));
        const auto buttons = buildAiSessionCardButtons(s, /*allowApproval=*/true, /*jumpToWindow=*/true);

        CHECK(buttons.size() <= kMaxExtensionButtons, "button count must never exceed control slot capacity");

        if (n == 0 || n > kMaxInlineQuestionOptions) {
            // 0 个选项或 7 个选项：安全降级为 cancel + jump，绝不截断/折叠
            CHECK(buttons.size() == 2, "0 or >6 options must emit cancel + jump");
            CHECK(buttons[0].id == "cancel@tok-" + std::to_string(n), "first button must be cancel@tok");
            CHECK(buttons[1].id == "jump", "second button must be jump");
        } else {
            // 1..6 个选项：完整生成 opt:0..opt:(n-1) + cancel，按钮数 = n + 1（最多 7 个）
            CHECK(buttons.size() == n + 1, "1..6 options must emit n options + cancel");

            std::set<std::string> routedReplies;
            for (unsigned i = 0; i < static_cast<unsigned>(buttons.size()); ++i) {
                const Control ctrl = extensionButtonControl(i);
                CHECK(ctrl != Control::none, "every emitted button must have a valid Control");
                const int resolvedIdx = extensionButtonIndex(ctrl);
                CHECK(resolvedIdx == static_cast<int>(i), "Control slot must resolve back to exact button index");
                const std::string payload = s.id + "/" + buttons[static_cast<size_t>(resolvedIdx)].id;
                const ParsedActionRoute route = parseAiSessionActionPayload(payload, &s);
                CHECK(route.kind == ParsedActionRoute::Kind::Respond, "button click must route to Respond");
                CHECK(route.sessionId == s.id, "sessionId must match");
                CHECK(route.pendingToken == "tok-" + std::to_string(n), "pendingToken must match");

                if (i < n) {
                    const std::string expectedReply = "Option " + std::to_string(i + 1);
                    CHECK(route.action == "reply", "option button must route to reply");
                    CHECK(route.reply == expectedReply, "option index must route to exact option label, never Option 4");
                    CHECK(routedReplies.insert(route.reply).second, "each option button must map to a distinct reply");
                } else {
                    // 最后一个按钮是交还终端（cancel），即使在 4/5/6 选项时（位于索引 4/5/6）也绝不能折叠成 Option 4！
                    CHECK(route.action == "handoff", "last button (cancel) must route to handoff, never Option 4");
                    CHECK(route.reply.empty(), "handoff must have empty reply");
                }
            }
            CHECK(routedReplies.size() == n, "all n options must be uniquely reachable");
        }
    }
}

void testHandoffCancelDismissAndTokenValidation() {
    const AiSession q = makeQuestionSession(5, "tok-abc");

    for (const std::string verb : {"handoff", "cancel", "dismiss", "terminal", "return_to_terminal", "HANDOFF"}) {
        const auto route = parseAiSessionActionPayload("claude-s-qa/" + verb + "@tok-abc", &q);
        CHECK(route.kind == ParsedActionRoute::Kind::Respond, "handoff/cancel/dismiss must parse to Respond");
        CHECK(route.action == "handoff", "handoff/cancel/dismiss must normalize to handoff");
        CHECK(route.pendingToken == "tok-abc", "pendingToken preserved");

        const auto v = validateAndClassifyRespond(PromptKind::Question, verb, "");
        CHECK(v.ok, "handoff/cancel/dismiss must be valid with empty reply");
        CHECK(v.normalizedAction == "handoff", "normalizedAction must be handoff");
        CHECK(v.feedback == "已交还终端", "feedback must be 已交还终端, never 已批准");
    }

    // Token 不匹配时 opt:0 必须被拒绝
    const auto staleOpt = parseAiSessionActionPayload("claude-s-qa/opt:0@tok-old", &q);
    CHECK(staleOpt.kind == ParsedActionRoute::Kind::Invalid, "mismatched pendingToken on opt must be rejected");
}

void testQuestionVsPermissionEmptyReplyAndNoFalseApprove() {
    // 1. AskUserQuestion 严禁 approve（无论回复是否为空）
    {
        const auto vEmpty = validateAndClassifyRespond(PromptKind::Question, "approve", "");
        CHECK(!vEmpty.ok, "Question + approve + empty reply must be rejected");
        CHECK(vEmpty.feedback != "已批准", "must never report 已批准");

        const auto vWithText = validateAndClassifyRespond(PromptKind::Question, "approve", "Option 1");
        CHECK(!vWithText.ok, "Question + approve must be rejected even with text");
    }

    // 2. AskUserQuestion 严禁空回复或纯空白回复
    {
        const auto vEmpty = validateAndClassifyRespond(PromptKind::Question, "reply", "");
        CHECK(!vEmpty.ok, "Question + reply + empty must be rejected");

        const auto vSpaces = validateAndClassifyRespond(PromptKind::Question, "reply", "   \t\r\n  ");
        CHECK(!vSpaces.ok, "Question + reply + whitespace must be rejected");
    }

    // 3. AskUserQuestion 有效回复：若 hook 决策为完整答案 -> 已回复；若退化为 "{}" -> 已交还终端
    {
        const auto vAnswered = validateAndClassifyRespond(PromptKind::Question, "reply", "Option 5", "{\"hookSpecificOutput\":{}}");
        CHECK(vAnswered.ok && vAnswered.feedback == "已回复", "valid Question reply must report 已回复");

        const auto vFallbackHandoff = validateAndClassifyRespond(PromptKind::Question, "reply", "Option 5", "{}");
        CHECK(vFallbackHandoff.ok && vFallbackHandoff.feedback == "已交还终端",
              "Question reply degrading to {} must report 已交还终端, not 已批准 or 已回复");
    }

    // 4. 权限审批（PromptKind::Permission）：允许 approve / reject / handoff，但空 reply 必须拒绝
    {
        const auto vApprove = validateAndClassifyRespond(PromptKind::Permission, "approve", "");
        CHECK(vApprove.ok && vApprove.feedback == "已批准", "Permission + approve must report 已批准");

        const auto vReject = validateAndClassifyRespond(PromptKind::Permission, "reject", "");
        CHECK(vReject.ok && vReject.feedback == "已拒绝", "Permission + reject must report 已拒绝");

        const auto vEmptyReply = validateAndClassifyRespond(PromptKind::Permission, "reply", "   ");
        CHECK(!vEmptyReply.ok, "Permission + empty reply must be rejected");

        const auto vHandoff = validateAndClassifyRespond(PromptKind::Permission, "dismiss", "");
        CHECK(vHandoff.ok && vHandoff.feedback == "已交还终端", "Permission + dismiss must report 已交还终端");
    }
}

void testInvalidIndicesAndMalformedPayloads() {
    const AiSession q = makeQuestionSession(4, "tok-4");
    const AiSession p = makePermissionSession("tok-p");

    const std::vector<std::string> badPayloads = {
        "",
        "no-slash",
        "/opt:0",
        "claude-s-qa/",
        "   /opt:0",
        "claude-s-qa/opt:@tok-4",
        "claude-s-qa/opt:-1@tok-4",
        "claude-s-qa/opt:+1@tok-4",
        "claude-s-qa/opt:abc@tok-4",
        "claude-s-qa/opt:1abc@tok-4",
        "claude-s-qa/opt:4@tok-4",   // out of range (valid: 0..3)
        "claude-s-qa/opt:99@tok-4",  // out of range
        "claude-s-qa/opt:999999999999999999999@tok-4", // overflow
        "claude-s-qa/opt:0@",        // empty token after @
        "claude-s-qa/unknown_verb@tok-4",
        "claude-s-qa/opt:0\n@tok-4", // control char
    };

    for (const auto& payload : badPayloads) {
        const auto route = parseAiSessionActionPayload(payload, &q);
        CHECK(route.kind == ParsedActionRoute::Kind::Invalid, ("malformed payload must be rejected: " + payload).c_str());
    }

    // 会话不存在时 opt:0 必须被拒绝
    CHECK(parseAiSessionActionPayload("claude-s-qa/opt:0@tok-4", nullptr).kind == ParsedActionRoute::Kind::Invalid,
          "opt:0 with null session must be rejected");

    // 权限审批会话上点击 opt:0 必须被拒绝
    CHECK(parseAiSessionActionPayload("claude-s-perm/opt:0@tok-p", &p).kind == ParsedActionRoute::Kind::Invalid,
          "opt:0 on Permission session must be rejected");

    // 选项标签为空白时必须被拒绝
    AiSession emptyLabelQ = makeQuestionSession(2, "tok-e");
    emptyLabelQ.options[1].label = "   ";
    CHECK(parseAiSessionActionPayload("claude-s-qa/opt:1@tok-e", &emptyLabelQ).kind == ParsedActionRoute::Kind::Invalid,
          "option with whitespace-only label must be rejected");
}

void testHookSessionCoreQuestionDecisionAndResolveAction() {
    hooks::HookStateMachine core;
    const int64_t kNow = 1770000000LL;
    const std::string askEvent =
        R"({"hook_event_name":"PreToolUse","session_id":"s-route-5","tool_name":"AskUserQuestion","cwd":"C:/work/DotIsle","tool_input":{"questions":[{"header":"方案","question":"选哪一个？","options":[{"label":"Opt1"},{"label":"Opt2"},{"label":"Opt3"},{"label":"Opt4"},{"label":"Opt5"}]}]}})";

    const auto parsed = hooks::parseHookEventPayload(askEvent, kNow);
    CHECK(parsed.has_value(), "AskUserQuestion PreToolUse JSON must parse");
    if (!parsed) return;
    const auto ingest = core.applyEvent(*parsed, kNow, /*allowApproval=*/true);
    CHECK(ingest.recognized && ingest.blocking && !ingest.pendingToken.empty(),
          "AskUserQuestion PreToolUse must block for decision");

    // 1. 对问答发送 approve 或空 reply 必须被 resolveAction 拒绝，且挂起请求仍然保留
    CHECK(!core.resolveAction("claude-s-route-5", "approve", "", kNow + 1, nullptr, ingest.pendingToken).has_value(),
          "resolveAction must reject approve on Question");
    CHECK(!core.resolveAction("claude-s-route-5", "reply", "   ", kNow + 2, nullptr, ingest.pendingToken).has_value(),
          "resolveAction must reject whitespace reply on Question");

    // 2. buildNativeHookDecisionJson 对 Question + approve + 空回复必须安全退化为 "{}"
    CHECK(hooks::buildNativeHookDecisionJson(*ingest.updatedSession, "approve", "") == "{}",
          "buildNativeHookDecisionJson must return {} for Question + approve + empty reply");

    // 3. 提交第 5 个选项（Opt5）必须成功并精确携带 Opt5
    AiSession updated;
    const auto woken = core.resolveAction("claude-s-route-5", "reply", "Opt5", kNow + 3, &updated, ingest.pendingToken);
    CHECK(woken.has_value(), "valid Opt5 reply must wake pending hook");
    if (woken) {
        CHECK(woken->reason == "已回复", "Opt5 reply feedback must be 已回复");
        const auto parsedDecision = hooks::parseJson(woken->replyJson);
        CHECK(parsedDecision.has_value(), "decisionJson must be valid JSON");
        if (parsedDecision) {
            const auto* hso = parsedDecision->get("hookSpecificOutput");
            const auto* upd = hso ? hso->get("updatedInput") : nullptr;
            const auto* ans = upd ? upd->get("answers") : nullptr;
            const auto picked = ans ? ans->str("选哪一个？") : std::nullopt;
            CHECK(picked.has_value() && *picked == "Opt5", "updatedInput.answers must equal Opt5, not Opt4");
        }
    }
}

void testToolActivitySemanticDescribeAndHttpHook() {
    CHECK(describeToolActivity("Bash", R"({"command":"git status -sb"})") == "运行 git status -sb",
          "Bash tool activity should describe command");
    CHECK(describeToolActivity("Edit", R"({"file_path":"C:/work/DotIsle/src/renderer.cpp"})") == "编辑 renderer.cpp",
          "Edit tool activity should extract file basename");
    CHECK(describeToolActivity("Read", R"({"file_path":"/repo/ai_session.cpp"})") == "读取 ai_session.cpp",
          "Read tool activity should extract file basename");
    CHECK(describeToolActivity("Grep", R"({"pattern":"IslandLiquidGlass"})") == "检索 IslandLiquidGlass",
          "Grep tool activity should include pattern");
    CHECK(describeToolActivity("mcp__github__list_pull_requests", "{}") == "MCP github: list_pull_requests",
          "MCP tool activity should format server and action");

    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.claude = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);
#ifdef _WIN32
    CHECK(tracker.startHttpHookServer(0), "loopback HTTP hook server must start on ephemeral port");
    const uint16_t port = tracker.httpHookPort();
    CHECK(port != 0, "ephemeral HTTP hook port must be non-zero");
    const std::string token = tracker.httpHookToken();
    CHECK(token.size() >= 32, "HTTP hook server must generate a high-entropy bearer token");

    auto sendRawHttp = [port](const std::string& req) -> std::string {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return {};
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            closesocket(s);
            return {};
        }
        send(s, req.data(), static_cast<int>(req.size()), 0);
        std::string resp;
        char buf[1024];
        for (;;) {
            const int n = recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            resp.append(buf, static_cast<size_t>(n));
        }
        closesocket(s);
        return resp;
    };

    const std::string body = R"({"hook_event_name":"PostToolUse","session_id":"s-auth-1","tool_name":"Read"})";
    const std::string host = "127.0.0.1:" + std::to_string(port);

    // 1. Missing Authorization -> 401
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: " + host + "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 401 ") == 0, "missing bearer token must return 401");
    }
    // 2. Wrong Bearer token -> 401
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: " + host + "\r\nAuthorization: Bearer " + std::string(64, '0') +
            "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 401 ") == 0, "wrong bearer token must return 401");
    }
    // 3. Invalid Host (DNS rebinding) -> 403
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: evil.example:" + std::to_string(port) +
            "\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 403 ") == 0, "non-loopback Host header must return 403");
    }
    // 4. Browser CSRF Origin header -> 403
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: " + host + "\r\nOrigin: https://evil.example" +
            "\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 403 ") == 0, "request with Origin header must return 403");
    }
    // 5. Wrong Content-Type -> 415
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: " + host + "\r\nAuthorization: Bearer " + token +
            "\r\nContent-Type: text/plain\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 415 ") == 0, "non-JSON Content-Type must return 415");
    }
    // 6. Valid authenticated request -> 200 with security headers
    {
        const std::string r = sendRawHttp(
            "POST /hook HTTP/1.1\r\nHost: " + host + "\r\nAuthorization: Bearer " + token +
            "\r\nContent-Type: application/json\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        CHECK(r.find("HTTP/1.1 200 ") == 0, "valid authenticated hook POST must return 200");
        CHECK(r.find("Cache-Control: no-store") != std::string::npos, "response must include Cache-Control: no-store");
        CHECK(r.find("X-Content-Type-Options: nosniff") != std::string::npos, "response must include nosniff");
    }

    tracker.stopHttpHookServer();
    CHECK(tracker.httpHookPort() == 0, "HTTP hook port must reset to 0 after stop");
#else
    CHECK(!tracker.startHttpHookServer(0), "non-Windows stub HTTP hook server should return false");
    CHECK(tracker.httpHookPort() == 0, "non-Windows HTTP hook port must remain 0");
    tracker.stopHttpHookServer();
    CHECK(tracker.httpHookPort() == 0, "HTTP hook port must remain 0 after stop");
#endif
}

void testHttpHookSlotConcurrencyAndTimeouts() {
    static_assert(hooks::kMaxHttpReadTotalMs == 10000LL, "HTTP hook total read timeout must be 10s");
    static_assert(hooks::kMaxApprovalTimeoutSec == 600LL, "HTTP hook approval timeout cap must be 600s");

    std::atomic<int> shutdownAfterCloseErrors{0};
    std::atomic<int> totalCloses{0};
    for (int iter = 0; iter < 200; ++iter) {
        AiSessionTracker::HttpHookClientSlot slot;
        slot.id = static_cast<uint64_t>(iter + 1);
        slot.generation = 1;
        slot.sock = static_cast<uintptr_t>(1000 + iter);
        slot.acceptedAt = std::chrono::steady_clock::now();

        std::atomic<bool> closed{false};
        std::atomic<bool> go{false};
        std::thread stopper([&] {
            while (!go.load(std::memory_order_acquire)) {}
            for (int k = 0; k < 4; ++k) {
                slot.shutdownSocket([&](uintptr_t) {
                    if (closed.load(std::memory_order_acquire)) {
                        shutdownAfterCloseErrors.fetch_add(1, std::memory_order_relaxed);
                    }
                });
            }
        });
        std::thread worker([&] {
            while (!go.load(std::memory_order_acquire)) {}
            if (slot.closeSocket([&](uintptr_t) {
                    closed.store(true, std::memory_order_release);
                    totalCloses.fetch_add(1, std::memory_order_relaxed);
                })) {
                // 第二次关闭必须幂等返回 false
                if (slot.closeSocket([&](uintptr_t) {
                        totalCloses.fetch_add(1, std::memory_order_relaxed);
                    })) {
                    totalCloses.fetch_add(1000, std::memory_order_relaxed);
                }
            }
        });
        go.store(true, std::memory_order_release);
        stopper.join();
        worker.join();
    }
    CHECK(shutdownAfterCloseErrors.load() == 0, "shutdownSocket must never run on a closed socket");
    CHECK(totalCloses.load() == 200, "closeSocket must execute closer exactly once per slot");
}

} // namespace

int main() {
    testControlSlotsNeverFoldToOption4();
    testQuestionOptionCounts0To7AndHandoffRouting();
    testHandoffCancelDismissAndTokenValidation();
    testQuestionVsPermissionEmptyReplyAndNoFalseApprove();
    testInvalidIndicesAndMalformedPayloads();
    testHookSessionCoreQuestionDecisionAndResolveAction();
    testToolActivitySemanticDescribeAndHttpHook();
    testHttpHookSlotConcurrencyAndTimeouts();

    if (g_failures != 0) {
        std::fprintf(stderr, "ai_session_routing_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("ai_session_routing_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
