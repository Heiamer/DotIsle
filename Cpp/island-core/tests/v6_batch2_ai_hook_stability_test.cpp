// DotIsle v6.0.0 批次 2（AI Hook 与后台稳定性）全量回归与负向边界测试（纯 C++23 跨平台）
// 覆盖范围：
// 1. ai_hook_installer：对齐审批窗口的 curl 超时、全新安装、合并保留既有键与 Hook、旧版 -m 5 升级、
//    JSONC 注释 / UTF-8 BOM / 损坏 JSON / 空文件 / 非 Object 根节点 / 目录路径拒写且原文件逐字节保留、无临时文件残留；
// 2. ai_session HTTP Hook 套接字原子关闭与对端断连探针（SOCKET_ERROR / TCP RST / FIN / EWOULDBLOCK / 并发关闭零二次释放）
//    以及 disconnectPendingHook 立即清理失效审批卡片；
// 3. managed_process 退出看门狗与托管子进程紧急回收（正常退出即时唤醒、超时先回收子进程再退出、注销不重复调用、幂等性）；
// 4. battery_poll 预算约束、超时必调 Cancel()、异常与早退路径 RAII Close() 守卫、外部取消即时中止；
// 5. calendar_sync RRULE 高基数重复 BYDAY/BYMONTHDAY/BYMONTH 与非法大序数 DoS 防护、取消信号即时中止及 RFC 5545 正确性。

#include "ai_hook_installer.h"
#include "ai_session.h"
#include "ai_session_hooks.h"
#include "battery_poll_guard.h"
#include "calendar_sync.h"
#include "managed_process_guard.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void checkImpl(bool cond, int line, const char* msg) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "[FAIL] Line %d: %s\n", line, msg);
    }
}

#define CHECK(cond, msg) checkImpl((cond), __LINE__, (msg))

std::filesystem::path makeTempTestDir(const std::string& tag) {
    static std::atomic<uint64_t> seq{0};
    const auto base = std::filesystem::temp_directory_path() /
        ("dotisle_v6_batch2_" + tag + "_" + std::to_string(++seq));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    return base;
}

std::string readBytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void writeBytes(const std::filesystem::path& p, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

size_t countTempFilesInDir(const std::filesystem::path& dir) {
    size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const auto name = entry.path().filename().string();
        if (name.find(".dotisle-tmp-") != std::string::npos) {
            ++count;
        }
    }
    return count;
}

// ---------- 1. aiSessionInstallHook 配置安全与超时契约 ----------

void testHookCurlTimeoutAlignment() {
    using namespace island::ai_hook_installer;
    CHECK(computeHookCurlMaxTimeSec(300) == 315, "default 300s approval timeout must map to 315s curl -m");
    CHECK(computeHookCurlMaxTimeSec(600) == 615, "600s approval timeout must map to 615s curl -m");
    CHECK(computeHookCurlMaxTimeSec(1) == 20, "below-min approval timeout must clamp to 5s + 15s buffer");
    CHECK(computeHookCurlMaxTimeSec(99999) == 3615, "above-max approval timeout must clamp to 3600s + 15s buffer");

    const std::string cmd = buildHookCurlCommand(19876, 300);
    CHECK(cmd.find("--connect-timeout 5") != std::string::npos, "hook curl command must set --connect-timeout 5");
    CHECK(cmd.find("-m 315") != std::string::npos, "hook curl command must set -m 315 for 300s approval window");
    CHECK(cmd.find("-m 5 ") == std::string::npos, "hook curl command must never use truncated -m 5");
    CHECK(cmd.find("http://127.0.0.1:19876/hook") != std::string::npos, "hook curl command must target loopback hook URL");
}

void testHookInstallerMergeUpgradeAndRefuseInvalid() {
    using namespace island::ai_hook_installer;
    const auto dir = makeTempTestDir("hook_installer");
    struct DirGuard {
        std::filesystem::path p;
        ~DirGuard() { std::error_code ec; std::filesystem::remove_all(p, ec); }
    } guard{dir};

    const std::string cmd = buildHookCurlCommand(19876, 300);
    const std::vector<std::string> claudeEvents = {"PreToolUse", "PostToolUse", "PermissionRequest", "Stop"};

    // 1.1 全新安装：原子创建并写入对齐超时的命令
    const auto freshFile = dir / "fresh_settings.json";
    {
        const auto res = installHookConfigFileAtomic(freshFile, claudeEvents, cmd);
        CHECK(res.ok(), "fresh hook install must succeed");
        CHECK(res.createdNew, "fresh hook install must mark createdNew=true");
        const std::string body = readBytes(freshFile);
        CHECK(body.find("-m 315") != std::string::npos, "fresh hook config must contain -m 315");
        CHECK(body.find("PermissionRequest") != std::string::npos, "fresh hook config must include PermissionRequest");
        CHECK(countTempFilesInDir(dir) == 0, "atomic write must not leave temp files behind");
    }

    // 1.2 合法既有配置：保留用户原有字段与其他 Hook，并自动升级旧版 -m 5
    const auto legacyFile = dir / "legacy_settings.json";
    const std::string legacyJson =
        R"({"theme":"dark","customFlag":true,"hooks":{"PreToolUse":[{"matcher":"Bash","hooks":[{"type":"command","command":"echo custom"}]},{"matcher":"*","hooks":[{"type":"command","command":"curl -sS -m 5 -X POST -H \"Content-Type: application/json\" --data-binary @- http://127.0.0.1:19876/hook"}]}]}})";
    writeBytes(legacyFile, legacyJson);
    {
        const auto res = installHookConfigFileAtomic(legacyFile, claudeEvents, cmd);
        CHECK(res.ok(), "valid existing config install must succeed");
        CHECK(!res.createdNew, "existing config must mark createdNew=false");
        CHECK(res.upgradedExisting, "legacy -m 5 hook must be upgraded");
        const std::string body = readBytes(legacyFile);
        CHECK(body.find("\"theme\":\"dark\"") != std::string::npos, "existing user keys must be preserved");
        CHECK(body.find("\"customFlag\":true") != std::string::npos, "existing bool keys must be preserved");
        CHECK(body.find("echo custom") != std::string::npos, "existing third-party hook must be preserved");
        CHECK(body.find("-m 5 ") == std::string::npos, "legacy -m 5 must be replaced");
        CHECK(body.find("-m 315") != std::string::npos, "upgraded hook must contain -m 315");
    }

    // 1.3 负向用例：含 JSONC 行注释 -> 必须拒写且逐字节保留原文件
    const auto jsoncLineFile = dir / "jsonc_line.json";
    const std::string jsoncLine = "{\n  // user comment\n  \"model\": \"claude-sonnet\"\n}\n";
    writeBytes(jsoncLineFile, jsoncLine);
    {
        const auto res = installHookConfigFileAtomic(jsoncLineFile, claudeEvents, cmd);
        CHECK(!res.ok(), "JSONC // comment file must be refused");
        CHECK(res.status == InstallStatus::RefusedInvalidJson, "JSONC // comment must return RefusedInvalidJson");
        CHECK(readBytes(jsoncLineFile) == jsoncLine, "JSONC // comment file must remain byte-for-byte intact");
    }

    // 1.4 负向用例：含 JSONC 块注释 -> 必须拒写且逐字节保留原文件
    const auto jsoncBlockFile = dir / "jsonc_block.json";
    const std::string jsoncBlock = "{ /* block comment */ \"a\": 1 }";
    writeBytes(jsoncBlockFile, jsoncBlock);
    {
        const auto res = installHookConfigFileAtomic(jsoncBlockFile, claudeEvents, cmd);
        CHECK(!res.ok(), "JSONC /* */ comment file must be refused");
        CHECK(res.status == InstallStatus::RefusedInvalidJson, "JSONC block comment must return RefusedInvalidJson");
        CHECK(readBytes(jsoncBlockFile) == jsoncBlock, "JSONC block comment file must remain byte-for-byte intact");
    }

    // 1.5 负向用例：含 UTF-8 BOM -> 必须拒写且逐字节保留原文件
    const auto bomFile = dir / "bom_settings.json";
    const std::string bomContent = std::string("\xEF\xBB\xBF", 3) + R"({"theme":"light"})";
    writeBytes(bomFile, bomContent);
    {
        const auto res = installHookConfigFileAtomic(bomFile, claudeEvents, cmd);
        CHECK(!res.ok(), "UTF-8 BOM file must be refused");
        CHECK(res.status == InstallStatus::RefusedInvalidJson, "UTF-8 BOM must return RefusedInvalidJson");
        CHECK(readBytes(bomFile) == bomContent, "UTF-8 BOM file must remain byte-for-byte intact");
    }

    // 1.6 负向用例：损坏 JSON、尾逗号、空文件、非 Object 根节点 -> 全部拒写且逐字节保留
    const std::vector<std::pair<std::string, std::string>> badCases = {
        {"corrupt.json", R"({"hooks": [1, 2)"},
        {"trailing_comma.json", R"({"theme": "dark",})"},
        {"empty.json", ""},
        {"array_root.json", R"([1, 2, 3])"},
        {"wrong_hooks_type.json", R"({"hooks": "not-an-object"})"},
    };
    for (const auto& [name, content] : badCases) {
        const auto p = dir / name;
        writeBytes(p, content);
        const auto res = installHookConfigFileAtomic(p, claudeEvents, cmd);
        CHECK(!res.ok(), "malformed/non-object JSON file must be refused");
        CHECK(res.status == InstallStatus::RefusedInvalidJson, "malformed/non-object JSON must return RefusedInvalidJson");
        CHECK(readBytes(p) == content, "malformed/non-object JSON must remain byte-for-byte intact");
    }

    // 1.7 负向用例：目标路径为目录 -> 拒写
    const auto dirTarget = dir / "as_directory";
    std::filesystem::create_directories(dirTarget);
    {
        const auto res = installHookConfigFileAtomic(dirTarget, claudeEvents, cmd);
        CHECK(!res.ok(), "directory target must be refused");
        CHECK(res.status == InstallStatus::RefusedNonRegularFile, "directory target must return RefusedNonRegularFile");
    }

    CHECK(countTempFilesInDir(dir) == 0, "no temp files should remain after error cases");
}

// ---------- 2. AI HTTP Hook 断连探针、原子关闭与审批卡片回收 ----------

void testHttpHookDisconnectProbeAndAtomicClose() {
    using namespace island::ai_session;
    using namespace island::ai_session::hooks;

    constexpr int kWouldBlock = 10035; // WSAEWOULDBLOCK
    constexpr int kIntr = 10004;       // WSAEINTR
    constexpr int kConnReset = 10054;  // WSAECONNRESET

    // 2.1 断连探针边界矩阵
    CHECK(!evaluatePeerDisconnectProbe(0, false, false, 1, 0, kWouldBlock, kIntr),
          "select timeout (0) must not report disconnect");
    CHECK(evaluatePeerDisconnectProbe(-1, false, false, 1, 0, kWouldBlock, kIntr),
          "select SOCKET_ERROR (-1) must immediately report disconnect");
    CHECK(evaluatePeerDisconnectProbe(1, false, true, 1, 0, kWouldBlock, kIntr),
          "exceptfds set must immediately report disconnect");
    CHECK(evaluatePeerDisconnectProbe(1, true, false, 0, 0, kWouldBlock, kIntr),
          "recv MSG_PEEK == 0 (FIN) must report disconnect");
    CHECK(evaluatePeerDisconnectProbe(1, true, false, -1, kConnReset, kWouldBlock, kIntr),
          "recv MSG_PEEK SOCKET_ERROR with WSAECONNRESET (TCP RST) must report disconnect");
    CHECK(!evaluatePeerDisconnectProbe(1, true, false, -1, kWouldBlock, kWouldBlock, kIntr),
          "recv MSG_PEEK with WSAEWOULDBLOCK must NOT false-disconnect");
    CHECK(!evaluatePeerDisconnectProbe(1, true, false, -1, kIntr, kWouldBlock, kIntr),
          "recv MSG_PEEK with WSAEINTR must NOT false-disconnect");
    CHECK(!evaluatePeerDisconnectProbe(1, true, false, 1, 0, kWouldBlock, kIntr),
          "recv MSG_PEEK > 0 must NOT report disconnect");

    // 2.2 并发持锁原子关闭压力测试：确保同一槽位句柄绝不被二次关闭
    constexpr uintptr_t kInvalidSock = ~static_cast<uintptr_t>(0);
    for (int round = 0; round < 64; ++round) {
        std::mutex mtx;
        uintptr_t slotSock = static_cast<uintptr_t>(1000 + round);
        std::atomic<int> closeCount{0};
        std::atomic<bool> start{false};

        auto worker = [&]() {
            while (!start.load(std::memory_order_acquire)) {}
            closeSlotSocketAtomically(mtx, slotSock, kInvalidSock, [&](uintptr_t raw) {
                CHECK(raw == static_cast<uintptr_t>(1000 + round), "closed socket handle must match original");
                closeCount.fetch_add(1, std::memory_order_relaxed);
            });
        };

        std::thread t1(worker);
        std::thread t2(worker);
        start.store(true, std::memory_order_release);
        t1.join();
        t2.join();
        CHECK(closeCount.load() == 1, "concurrent closeSlotSocketAtomically must close handle exactly once");
        CHECK(slotSock == kInvalidSock, "slotSock must be reset to invalid sentinel after close");
    }

    // 2.3 审批挂起后客户端异常断开：disconnectPendingHook 必须立即清理审批卡片
    AiSessionTracker tracker;
    Config cfg;
    cfg.enabled = true;
    cfg.claude = true;
    cfg.allowApproval = true;
    tracker.setConfig(cfg);

    const std::string payload =
        R"({"hook_event_name":"PermissionRequest","session_id":"sess-rst-1","tool_name":"Bash","tool_input":{"command":"rm -rf /tmp/demo"},"cwd":"C:/repo"})";
    std::string immediateReply;
    const auto token = tracker.ingestHookPayload(payload, 1735000000, &immediateReply);
    CHECK(token.has_value() && !token->empty(), "PermissionRequest must create a pending approval token");
    {
        const auto s = tracker.findSession("claude-sess-rst-1");
        CHECK(s.has_value() && s->hookWaiting, "session must be waiting for approval before disconnect");
    }
    CHECK(tracker.disconnectPendingHook("claude-sess-rst-1", *token, 1735000005),
          "disconnectPendingHook must remove pending approval on peer disconnect");
    {
        const auto s = tracker.findSession("claude-sess-rst-1");
        CHECK(s.has_value() && !s->hookWaiting, "session hookWaiting must be cleared immediately after disconnect");
    }
    CHECK(!tracker.disconnectPendingHook("claude-sess-rst-1", *token, 1735000006),
          "duplicate disconnectPendingHook must return false");
}

// ---------- 3. 退出看门狗与托管子进程紧急回收 ----------

void testExitWatchdogReapsManagedChildrenBeforeExit() {
    using namespace island::managed_process;

    // 3.1 正常退出：signalDone() 立即唤醒取消，不触发紧急清理与强制退出
    {
        ManagedCleanupRegistry reg;
        ExitWatchdogCoordinator wd;
        std::atomic<int> childCleaned{0};
        std::atomic<int> forceExited{0};
        ScopedCleanup child1(reg, [&]() { childCleaned.fetch_add(1); });

        std::thread wdThread([&]() {
            wd.waitAndHandleTimeout(std::chrono::milliseconds(500), reg, [&]() {
                forceExited.fetch_add(1);
            });
        });

        const auto t0 = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        wd.signalDone();
        wdThread.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        CHECK(elapsedMs < 300, "signalDone must wake watchdog promptly without waiting full timeout");
        CHECK(childCleaned.load() == 0, "normal exit must not invoke emergency cleanup");
        CHECK(forceExited.load() == 0, "normal exit must not invoke force exit");
        child1.reset();
        CHECK(reg.activeCount() == 0, "resetting ScopedCleanup must unregister from registry");
    }

    // 3.2 阻塞超时：必须先执行全部活跃托管子进程清理，再执行强制退出回调，且已注销子进程不被重复调用
    {
        ManagedCleanupRegistry reg;
        ExitWatchdogCoordinator wd;
        std::vector<int> order;
        std::mutex orderMu;
        std::atomic<int> unregisteredCalled{0};

        ScopedCleanup activeChild(reg, [&]() {
            std::lock_guard<std::mutex> lk(orderMu);
            order.push_back(1);
        });
        ScopedCleanup goneChild(reg, [&]() {
            unregisteredCalled.fetch_add(1);
        });
        goneChild.reset();

        const bool timedOut = wd.waitAndHandleTimeout(std::chrono::milliseconds(25), reg, [&]() {
            std::lock_guard<std::mutex> lk(orderMu);
            order.push_back(2);
        });

        CHECK(timedOut, "un-signalled watchdog must report timeout");
        CHECK(unregisteredCalled.load() == 0, "unregistered child cleanup must not be invoked");
        CHECK(order.size() == 2 && order[0] == 1 && order[1] == 2,
              "watchdog must reap managed child processes BEFORE invoking force exit");
        CHECK(reg.runAllOnce() == 0, "subsequent runAllOnce must be idempotent (0 remaining)");
    }
}

// ---------- 4. BLE 电池轮询预算、Cancel 与 RAII Close 守卫 ----------

void testBlePollBudgetCancelAndCloseGuards() {
    using namespace island::battery_poll;

    // 4.1 预算边界验证：单步不超过 stepCap，整体不超过 totalBudget
    {
        const auto t0 = PollBudget::Clock::now();
        PollBudget budget(std::chrono::milliseconds(1000), t0);
        CHECK(budget.nextStepBudget(std::chrono::milliseconds(350), t0).count() == 350,
              "initial step budget must cap at 350ms");
        CHECK(budget.nextStepBudget(std::chrono::milliseconds(350), t0 + std::chrono::milliseconds(800)).count() == 200,
              "remaining step budget must clamp to remaining total budget (200ms)");
        CHECK(budget.expired(t0 + std::chrono::milliseconds(1000)),
              "budget must report expired at deadline");
        CHECK(budget.nextStepBudget(std::chrono::milliseconds(350), t0 + std::chrono::milliseconds(1000)).count() == 0,
              "expired budget must return 0ms");
    }

    // 4.2 超时必调 Cancel()，且 RAII ScopeCloseGuard 在异常/早退路径必调 Close()
    {
        std::atomic<int> cancelCount{0};
        std::atomic<bool> cancelled{false};
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = waitOperationCancellable(
            std::chrono::milliseconds(30),
            &cancelled,
            [](std::chrono::milliseconds slice) -> WaitStepStatus {
                std::this_thread::sleep_for(slice);
                return WaitStepStatus::Pending;
            },
            [&]() { cancelCount.fetch_add(1); },
            std::chrono::milliseconds(10));
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        CHECK(!ok, "stalled BLE op must return false on timeout");
        CHECK(cancelCount.load() == 1, "timed-out BLE op must invoke Cancel() exactly once");
        CHECK(elapsedMs < 250, "timed-out BLE op must return promptly within budget");
    }

    // 4.3 外部取消信号即时中止并调用 Cancel()
    {
        std::atomic<int> cancelCount{0};
        std::atomic<bool> cancelled{true};
        const bool ok = waitOperationCancellable(
            std::chrono::milliseconds(500),
            &cancelled,
            [](std::chrono::milliseconds) -> WaitStepStatus {
                return WaitStepStatus::Completed;
            },
            [&]() { cancelCount.fetch_add(1); },
            std::chrono::milliseconds(10));
        CHECK(!ok, "pre-cancelled BLE op must abort immediately");
        CHECK(cancelCount.load() == 1, "pre-cancelled BLE op must invoke Cancel()");
    }

    // 4.4 异常路径 RAII Close() 守卫验证（ble + svc 均不泄漏）
    {
        int bleClosed = 0;
        int svcClosed = 0;
        try {
            auto bleGuard = makeScopeCloseGuard([&]() { ++bleClosed; });
            auto svcGuard = makeScopeCloseGuard([&]() { ++svcClosed; });
            throw std::runtime_error("simulated WinRT GATT exception");
        } catch (const std::runtime_error&) {
        }
        CHECK(bleClosed == 1, "ble handle must be closed on exception path");
        CHECK(svcClosed == 1, "svc handle must be closed on exception path");
    }
}

// ---------- 5. 日历 RRULE CPU 100% DoS 防护与取消信号 ----------

void testCalendarRruleDosAndCancellation() {
    using namespace island::calendar;

    // 5.1 恶意高基数重复 BYDAY / BYMONTHDAY / BYMONTH：必须在毫秒级完成且不打满 CPU
    {
        std::string hugeByDay;
        hugeByDay.reserve(160000);
        for (int i = 0; i < 40000; ++i) {
            if (i > 0) hugeByDay.push_back(',');
            hugeByDay.append("MO");
        }
        std::string hugeByMonthDay;
        hugeByMonthDay.reserve(100000);
        for (int i = 0; i < 40000; ++i) {
            if (i > 0) hugeByMonthDay.push_back(',');
            hugeByMonthDay.append("15");
        }
        std::string hugeByMonth;
        hugeByMonth.reserve(100000);
        for (int i = 0; i < 40000; ++i) {
            if (i > 0) hugeByMonth.push_back(',');
            hugeByMonth.append("6");
        }
        // 含非法大序数 BYDAY=100MO,101MO,... 攻击向量
        std::string bogusOrdinals;
        for (int i = 100; i < 5000; ++i) {
            if (i > 100) bogusOrdinals.push_back(',');
            bogusOrdinals.append(std::to_string(i)).append("MO");
        }

        const std::string maliciousIcs =
            "BEGIN:VCALENDAR\r\n"
            "VERSION:2.0\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:dos-dup-byday\r\n"
            "DTSTART:20260601T090000Z\r\n"
            "DTEND:20260601T100000Z\r\n"
            "RRULE:FREQ=YEARLY;BYMONTH=" + hugeByMonth + ";BYDAY=" + hugeByDay + "\r\n"
            "SUMMARY:DoS Test 1\r\n"
            "END:VEVENT\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:dos-dup-bymonthday\r\n"
            "DTSTART:20260601T110000Z\r\n"
            "DTEND:20260601T120000Z\r\n"
            "RRULE:FREQ=MONTHLY;BYMONTHDAY=" + hugeByMonthDay + "\r\n"
            "SUMMARY:DoS Test 2\r\n"
            "END:VEVENT\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:dos-bogus-ord\r\n"
            "DTSTART:20260601T130000Z\r\n"
            "DTEND:20260601T140000Z\r\n"
            "RRULE:FREQ=YEARLY;BYDAY=" + bogusOrdinals + "\r\n"
            "SUMMARY:DoS Test 3\r\n"
            "END:VEVENT\r\n"
            "END:VCALENDAR\r\n";

        // 窗口：2026-06-01 ~ 2026-07-01 (UTC)
        constexpr int64_t winStart = 1780272000LL; // 2026-06-01T00:00:00Z
        constexpr int64_t winEnd = 1782864000LL;   // 2026-07-01T00:00:00Z
        const auto t0 = std::chrono::steady_clock::now();
        std::string err;
        const auto events = parseIcsEvents(maliciousIcs, "src-dos", "DoS", winStart, winEnd, &err);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        CHECK(err.empty(), "malicious RRULE ICS should parse without error");
        CHECK(elapsedMs < 500, "high-cardinality duplicate RRULE must finish rapidly (<500ms)");
        // 2026-06 有 5 个周一 (1, 8, 15, 22, 29) + 1 个 6月15日（DoS Test 2）+ 1 个退化回 DTSTART（DoS Test 3 非法序数被全部剔除）= 7 条事件
        CHECK(events.size() == 7, "deduplicated malicious RRULE must yield exact 7 bounded events");
        int countDupByDay = 0;
        int countDupByMonthDay = 0;
        int countBogusOrd = 0;
        for (const auto& ev : events) {
            if (ev.summary == "DoS Test 1") ++countDupByDay;
            else if (ev.summary == "DoS Test 2") ++countDupByMonthDay;
            else if (ev.summary == "DoS Test 3") ++countBogusOrd;
        }
        CHECK(countDupByDay == 5, "DoS Test 1 must deduplicate to exact 5 Mondays in June 2026");
        CHECK(countDupByMonthDay == 1, "DoS Test 2 must deduplicate to exact 1 occurrence on June 15");
        CHECK(countBogusOrd == 1, "DoS Test 3 must reject bogus ordinals and fall back to DTSTART once");
    }

    // 5.2 取消信号：预先置位 cancelled=true 时必须立即中止展开并返回空集合
    {
        const std::string normalIcs =
            "BEGIN:VCALENDAR\r\n"
            "VERSION:2.0\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:cancel-test\r\n"
            "DTSTART:20260601T090000Z\r\n"
            "DTEND:20260601T100000Z\r\n"
            "RRULE:FREQ=DAILY;COUNT=100\r\n"
            "SUMMARY:Cancel Test\r\n"
            "END:VEVENT\r\n"
            "END:VCALENDAR\r\n";
        std::atomic<bool> cancelled{true};
        const auto events = parseIcsEvents(normalIcs, "src-cancel", "Cancel", 1780272000LL, 1782864000LL, nullptr, &cancelled);
        CHECK(events.empty(), "parseIcsEvents must immediately abort when cancelled=true");
    }

    // 5.3 合法复杂 RRULE 回归：BYDAY=1MO,-1FR 与 BYMONTHDAY=1,15,-1
    {
        const std::string validIcs =
            "BEGIN:VCALENDAR\r\n"
            "VERSION:2.0\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:valid-rrule-1\r\n"
            "DTSTART:20260601T090000Z\r\n"
            "DTEND:20260601T100000Z\r\n"
            "RRULE:FREQ=MONTHLY;BYDAY=1MO,-1FR;BYMONTH=6\r\n"
            "SUMMARY:First Mon and Last Fri\r\n"
            "END:VEVENT\r\n"
            "END:VCALENDAR\r\n";
        const auto events = parseIcsEvents(validIcs, "src-valid", "Valid", 1780272000LL, 1782864000LL);
        CHECK(events.size() == 2, "valid MONTHLY BYDAY=1MO,-1FR;BYMONTH=6 must produce 2 events in June 2026");
    }
}

} // namespace

int main() {
    testHookCurlTimeoutAlignment();
    testHookInstallerMergeUpgradeAndRefuseInvalid();
    testHttpHookDisconnectProbeAndAtomicClose();
    testExitWatchdogReapsManagedChildrenBeforeExit();
    testBlePollBudgetCancelAndCloseGuards();
    testCalendarRruleDosAndCancellation();

    if (g_failed != 0) {
        std::fprintf(stderr, "v6_batch2_ai_hook_stability_test: FAILED (%d failed, %d passed)\n", g_failed, g_passed);
        return 1;
    }
    std::printf("v6_batch2_ai_hook_stability_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
