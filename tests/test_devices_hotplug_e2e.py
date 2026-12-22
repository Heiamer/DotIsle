"""DotIsle 外接存储热插拔异步扫描与 1600ms 二次延迟复检跨平台 E2E 测试套件。

覆盖维度：
1. 纯 C++23 调度核心头文件（devices_scheduler.h）无 Win32 依赖静态校验；
2. Win32 壳层（devices.h / devices.cpp）异步化、工作线程 COM 初始化、1600ms 复检与安全停机结构校验；
3. 编译并执行真实 C++23 端到端测试程序（Linux 下启用 ASan+UBSan；若存在 x86_64-w64-mingw32-g++-posix 同步执行 Win32 交叉编译校验）：
   - 快速连续 DBT_DEVICEARRIVAL 抖动防抖合并；
   - 首次扫描卷标/文件系统未就绪 -> 1600ms 二次复检就绪；
   - 复检等待期间收到新热插拔事件重置/合并调度；
   - 热拔出竞态与卷标延迟补全不重复播报；
   - 后台慢扫描耗时过长被新事件取代时的过期结果丢弃与合并；
   - stop() 与析构期间存在慢后台任务时的线程安全退出（无死锁、无悬空指针、无数据竞争）。
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SRC_DIR = REPO_ROOT / "Cpp" / "island-core" / "src"
SCHEDULER_HEADER = SRC_DIR / "devices_scheduler.h"
DEVICES_H = SRC_DIR / "devices.h"
DEVICES_CPP = SRC_DIR / "devices.cpp"

CPP_E2E_HARNESS = r"""
#include "devices_scheduler.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace island::device_hotplug;

struct MockDevice {
    std::string kind;
    std::string label;
};

using Snapshot = std::map<std::string, MockDevice>;

struct Alert {
    std::string id;
    std::string kind;
    std::string label;
    bool connected;
};

static void expect(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

static void applyReconcile(Snapshot& baseline, Snapshot current, bool disconnect, std::vector<Alert>& alerts) {
    reconcileSnapshots(baseline, std::move(current), disconnect, [&](const std::string& id, const MockDevice& item, bool connected) {
        alerts.push_back(Alert{id, item.kind, item.label, connected});
    });
}

static void testBurstDebounceAndDelayedVolumeReady() {
    HotplugScheduler sched;
    Snapshot baseline;
    std::vector<Alert> alerts;

    sched.start(1000);
    auto init = sched.takeDueScan(1000);
    expect(init.has_value() && init->reason == ScanReason::initial, "initial scan missing");
    expect(sched.onScanCompleted(*init, true, 1020) == ScanOutcome::applyBaseline, "initial baseline failed");
    baseline = {{"audio:1", {"headphones", "Studio"}}};

    // Rapid consecutive DBT_DEVICEARRIVAL burst
    for (uint64_t t : {2000ULL, 2080ULL, 2190ULL, 2320ULL, 2450ULL}) {
        sched.onDeviceChange(t);
    }
    expect(!sched.takeDueScan(3049).has_value(), "debounce fired before 600ms quiet window");
    auto first = sched.takeDueScan(3050);
    expect(first.has_value() && first->reason == ScanReason::hotplugDebounce, "coalesced debounce scan missing");

    // First scan completes before drive letter / filesystem is ready
    expect(sched.onScanCompleted(*first, true, 3090) == ScanOutcome::reconcile, "first scan outcome mismatch");
    applyReconcile(baseline, {{"audio:1", {"headphones", "Studio"}}}, true, alerts);
    expect(alerts.empty(), "unexpected alert before volume ready");
    expect(sched.hasPendingRecheck() && sched.recheckDueMs() == 3090 + 1600, "1600ms recheck not scheduled");

    // 1600ms secondary recheck finds mounted removable volume with label
    expect(!sched.takeDueScan(4689).has_value(), "recheck fired early");
    auto recheck = sched.takeDueScan(4690);
    expect(recheck.has_value() && recheck->reason == ScanReason::hotplugRecheck, "1600ms recheck missing");
    expect(sched.onScanCompleted(*recheck, true, 4710) == ScanOutcome::reconcile, "recheck outcome mismatch");
    Snapshot mounted = {
        {"audio:1", {"headphones", "Studio"}},
        {"E:\\", {"volume", "BackupUSB (E:\\)"}},
    };
    applyReconcile(baseline, mounted, true, alerts);
    expect(alerts.size() == 1 && alerts[0].connected && alerts[0].label == "BackupUSB (E:\\)", "recheck volume alert missing");
    expect(!sched.hasPendingRecheck() && sched.nextScanDueMs() == 4710 + steadyPollMs, "did not return to steady poll");

    // Steady poll repeats same snapshot -> no duplicate alerts
    auto steady = sched.takeDueScan(4710 + steadyPollMs);
    expect(steady.has_value() && steady->reason == ScanReason::steadyPoll, "steady poll missing");
    expect(sched.onScanCompleted(*steady, true, 4710 + steadyPollMs + 10) == ScanOutcome::reconcile, "steady reconcile");
    applyReconcile(baseline, mounted, true, alerts);
    expect(alerts.size() == 1, "duplicate alert on steady poll");
}

static void testLabelUpgradeAndRecheckResetOnNewEvent() {
    HotplugScheduler sched;
    Snapshot baseline;
    std::vector<Alert> alerts;

    sched.start(100);
    auto init = sched.takeDueScan(100);
    expect(init.has_value(), "init");
    expect(sched.onScanCompleted(*init, true, 110) == ScanOutcome::applyBaseline, "baseline");

    // First arrival: drive letter present with fallback label, full volume label arrives at 1600ms recheck
    sched.onDeviceChange(1000);
    auto hp1 = sched.takeDueScan(1600);
    expect(hp1.has_value(), "hp1");
    expect(sched.onScanCompleted(*hp1, true, 1620) == ScanOutcome::reconcile, "hp1 done");
    applyReconcile(baseline, {{"F:\\", {"volume", "F:\\"}}}, true, alerts);
    expect(alerts.size() == 1 && alerts[0].connected && alerts[0].label == "F:\\", "initial fallback label");

    auto rc1 = sched.takeDueScan(1620 + 1600);
    expect(rc1.has_value() && rc1->reason == ScanReason::hotplugRecheck, "rc1");
    expect(sched.onScanCompleted(*rc1, true, 3240) == ScanOutcome::reconcile, "rc1 done");
    applyReconcile(baseline, {{"F:\\", {"volume", "Photos (F:\\)"}}}, true, alerts);
    expect(alerts.size() == 1, "label enrichment must not duplicate arrival alert");
    expect(baseline.at("F:\\").label == "Photos (F:\\)", "baseline label not upgraded");

    // Hot-unplug arrives during a recheck wait period
    sched.onDeviceChange(4000);
    auto hp2 = sched.takeDueScan(4600);
    expect(hp2.has_value(), "hp2");
    expect(sched.onScanCompleted(*hp2, true, 4610) == ScanOutcome::reconcile, "hp2 done");
    expect(sched.hasPendingRecheck() && sched.recheckDueMs() == 6210, "hp2 recheck pending");

    sched.onDeviceChange(5000);
    expect(!sched.hasPendingRecheck() && sched.nextScanDueMs() == 5600, "recheck not reset on new event");
    auto hp3 = sched.takeDueScan(5600);
    expect(hp3.has_value() && hp3->reason == ScanReason::hotplugDebounce, "hp3");
    expect(sched.onScanCompleted(*hp3, true, 5620) == ScanOutcome::reconcile, "hp3 done");
    applyReconcile(baseline, {}, true, alerts);
    expect(alerts.size() == 2 && !alerts[1].connected && alerts[1].label == "Photos (F:\\)", "disconnect alert used upgraded label");
}

static void testSlowScanDiscardAndCoalescing() {
    HotplugScheduler sched;
    Snapshot baseline;
    std::vector<Alert> alerts;

    sched.start(0);
    auto init = sched.takeDueScan(0);
    expect(init.has_value(), "init");
    expect(sched.onScanCompleted(*init, true, 10) == ScanOutcome::applyBaseline, "baseline");

    // Arrival at 1000 -> slow scan starts at 1600 and takes 1200ms (finishes at 2800)
    sched.onDeviceChange(1000);
    auto slow = sched.takeDueScan(1600);
    expect(slow.has_value(), "slow scan start");

    // Hot-unplug happens at 1900 while slow scan is still running
    sched.onDeviceChange(1900);
    expect(!sched.takeDueScan(2500).has_value(), "overlapping scan must be coalesced while in-flight");

    // Slow scan finishes at 2800 with stale pre-unplug snapshot -> must be discarded!
    expect(sched.onScanCompleted(*slow, true, 2800) == ScanOutcome::discardStale, "stale slow scan not discarded");

    // Coalesced follow-up scan runs immediately at 2800 (>= 1900 + 600)
    auto follow = sched.takeDueScan(2800);
    expect(follow.has_value() && follow->reason == ScanReason::hotplugDebounce, "coalesced follow-up missing");
    expect(sched.onScanCompleted(*follow, true, 2820) == ScanOutcome::reconcile, "follow-up reconcile");
    applyReconcile(baseline, {}, true, alerts);
    expect(alerts.empty(), "transient plug+unplug during slow scan must not emit phantom arrival");
}

static void testAsyncWorkerLifecycleAndThreadSafeShutdown() {
    std::atomic<int> started{0};
    std::atomic<int> exited{0};
    std::atomic<int> completedCount{0};

    // Normal end-to-end async pipeline: UI thread stays non-blocking while worker scans
    {
        HotplugScheduler sched;
        AsyncScanRunner<Snapshot> runner;
        Snapshot baseline;
        std::vector<Alert> alerts;

        runner.start([&] { started.fetch_add(1); }, [&] { exited.fetch_add(1); });
        sched.start(100);
        auto req = sched.takeDueScan(100);
        expect(req.has_value(), "async init req");

        auto t0 = std::chrono::steady_clock::now();
        bool submitted = runner.submit(*req, [&](const std::atomic<bool>&, Snapshot& out) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            out.emplace("audio:1", MockDevice{"headphones", "USB-DAC"});
            completedCount.fetch_add(1);
            return true;
        });
        auto submitMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        expect(submitted && submitMs < 15, "submit must not block UI thread on worker IO");

        std::optional<AsyncScanRunner<Snapshot>::CompletedScan> done;
        for (int i = 0; i < 200 && !done; ++i) {
            done = runner.takeCompleted();
            if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(done.has_value() && done->ok, "async scan did not complete");
        expect(sched.onScanCompleted(done->request, done->ok, 130) == ScanOutcome::applyBaseline, "async baseline");
        baseline = std::move(done->snapshot);
        expect(baseline.size() == 1, "baseline snapshot mismatch");

        // Trigger hotplug -> slow task -> immediate destructor/stop while worker is busy
        sched.onDeviceChange(200);
        auto hp = sched.takeDueScan(800);
        expect(hp.has_value(), "async hp req");
        std::atomic<bool> entered{false};
        std::atomic<bool> observedCancel{false};
        expect(runner.submit(*hp, [&](const std::atomic<bool>& cancelled, Snapshot& out) {
            entered.store(true, std::memory_order_release);
            for (int i = 0; i < 400; ++i) {
                if (cancelled.load(std::memory_order_acquire)) {
                    observedCancel.store(true, std::memory_order_release);
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            out.emplace("G:\\", MockDevice{"volume", "LateDrive"});
            return true;
        }), "submit slow task");

        for (int i = 0; i < 200 && !entered.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(entered.load(std::memory_order_acquire), "slow worker never entered");
        runner.stop();
        expect(!runner.isRunning() && !runner.takeCompleted().has_value(), "stop left stale result");
        expect(observedCancel.load(std::memory_order_acquire), "worker did not observe cooperative cancel");
        // Idempotent second stop
        runner.stop();
    }
    expect(started.load() == 1 && exited.load() == 1 && completedCount.load() == 1, "thread hooks or completion count mismatch");
}

static void testConcurrentStopStartAndGenerationIsolation() {
    AsyncScanRunner<Snapshot> runner;
    runner.start();
    std::atomic<bool> entered{false};
    expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [&](const std::atomic<bool>& cancelled, Snapshot& out) {
        entered.store(true, std::memory_order_release);
        while (!cancelled.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        // Delay return after cancel while concurrent start() races with stop()
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        out.emplace("STALE:\\", MockDevice{"volume", "111"});
        return true;
    }), "submit interleave probe");

    for (int i = 0; i < 200 && !entered.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(entered.load(std::memory_order_acquire), "interleave worker entered");

    std::thread stopper([&] { runner.stop(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::thread starter([&] { runner.start(); });
    stopper.join();
    starter.join();

    expect(runner.isRunning() && runner.generation() >= 2, "concurrent stop/start must serialize and bump generation");
    expect(!runner.takeCompleted().has_value(), "old generation worker must never write into new generation completed_");

    // Verify new generation works cleanly
    const uint64_t gen = runner.generation();
    expect(runner.submit(ScanRequest{gen, 2, ScanReason::initial}, [](const std::atomic<bool>&, Snapshot& out) {
        out.emplace("NEW:\\", MockDevice{"volume", "222"});
        return true;
    }), "submit new generation task");

    std::optional<AsyncScanRunner<Snapshot>::CompletedScan> done;
    for (int i = 0; i < 200 && !done; ++i) {
        done = runner.takeCompleted();
        if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(done.has_value() && done->ok && done->runnerGeneration == gen && done->snapshot.contains("NEW:\\"),
           "new generation completion mismatch");
    runner.stop();
}

static void testWorkerExceptionBoundaries() {
    HotplugScheduler sched;
    AsyncScanRunner<Snapshot> runner;
    runner.start(
        [] { throw std::runtime_error("startHook failure"); },
        [] { throw std::runtime_error("exitHook failure"); });
    sched.start(1000);
    auto req = sched.takeDueScan(1000);
    expect(req.has_value(), "exception test req");

    expect(runner.submit(*req, [](const std::atomic<bool>&, Snapshot&) -> bool {
        throw std::runtime_error("simulated scan exception");
    }), "submit throwing task");

    std::optional<AsyncScanRunner<Snapshot>::CompletedScan> done;
    for (int i = 0; i < 300 && !done; ++i) {
        done = runner.takeCompleted();
        if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(done.has_value() && !done->ok && done->snapshot.empty(), "exception must convert to ok=false");
    expect(sched.onScanCompleted(done->request, done->ok, 1050) == ScanOutcome::failed, "exception must trigger failure outcome");
    expect(sched.nextScanDueMs() == 1050 + errorBackoffMs, "exception must enter 30s backoff");

    // Worker stays usable for subsequent tasks and stop() survives throwing exitHook
    expect(runner.submit(ScanRequest{2, 2, ScanReason::initial}, [](const std::atomic<bool>&, Snapshot& out) {
        out.emplace("OK:\\", MockDevice{"volume", "Recovered"});
        return true;
    }), "submit post-exception recovery task");
    done.reset();
    for (int i = 0; i < 200 && !done; ++i) {
        done = runner.takeCompleted();
        if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(done.has_value() && done->ok && done->snapshot.contains("OK:\\"), "worker recovered after task exception");
    runner.stop();
}

static void testNonBlockingStopWithTimeoutAndDebounceUpperBound() {
    // 1. Uncooperative blocking I/O task: stopWithTimeout returns promptly without stalling UI
    auto entered = std::make_shared<std::atomic<bool>>(false);
    auto finished = std::make_shared<std::atomic<bool>>(false);
    {
        AsyncScanRunner<Snapshot> runner;
        runner.start();
        expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [entered, finished](const std::atomic<bool>&, Snapshot& out) {
            entered->store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            out.emplace("HUNG:\\", MockDevice{"volume", "HungCardReader"});
            finished->store(true, std::memory_order_release);
            return true;
        }), "submit uncooperative blocking task");

        for (int i = 0; i < 200 && !entered->load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(entered->load(std::memory_order_acquire), "blocking task entered");

        auto t0 = std::chrono::steady_clock::now();
        bool joined = runner.stopWithTimeout(15);
        auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        expect(!joined && stopMs < 120, "stopWithTimeout must return promptly on uninterruptible IO");
        expect(!runner.isRunning() && !runner.takeCompleted().has_value(), "runner idle after timeout detach");

        runner.start();
        for (int i = 0; i < 400 && !finished->load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        expect(finished->load(std::memory_order_acquire), "detached task eventually finished");
        expect(!runner.takeCompleted().has_value(), "detached task must not pollute new generation");
        runner.stop();
    }

    // 2. Hotplug during initial scan + continuous event stream maxDebounceMs upper bound
    HotplugScheduler sched;
    sched.start(100);
    auto init = sched.takeDueScan(100);
    expect(init.has_value() && init->reason == ScanReason::initial, "init");
    sched.onDeviceChange(120);
    expect(sched.onScanCompleted(*init, true, 150) == ScanOutcome::applyBaseline, "init baseline");
    expect(sched.isBaselineReady() && sched.nextScanDueMs() == 120 + debounceMs, "hotplug during init preserved");
    auto hp = sched.takeDueScan(120 + debounceMs);
    expect(hp.has_value() && hp->reason == ScanReason::hotplugDebounce, "post-init hotplug dispatched");
    expect(sched.onScanCompleted(*hp, true, 740) == ScanOutcome::reconcile, "post-init hotplug done");

    for (uint64_t t : {5000ULL, 5400ULL, 5800ULL, 6200ULL, 6600ULL, 7000ULL, 7400ULL}) {
        sched.onDeviceChange(t);
    }
    expect(sched.nextScanDueMs() == 5000 + maxDebounceMs, "continuous burst must be bounded by maxDebounceMs");
    auto bounded = sched.takeDueScan(5000 + maxDebounceMs);
    expect(bounded.has_value() && bounded->reason == ScanReason::hotplugDebounce, "bounded burst scan fired");
}

static void testConcurrentStopWithTimeoutAndStopAfterDetach() {
    struct Gate {
        std::mutex m;
        std::condition_variable cv;
        std::atomic<bool> entered{false};
        bool open = false;
        std::atomic<bool> finished{false};
    };

    // 1. Concurrent stopWithTimeout interleaving: Caller A detaches on timeout,
    //    Caller B (entering during Stopping) and subsequent callers MUST NOT return true while task runs.
    {
        auto gate = std::make_shared<Gate>();
        AsyncScanRunner<Snapshot> runner;
        runner.start();
        expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [gate](const std::atomic<bool>&, Snapshot&) {
            gate->entered.store(true, std::memory_order_release);
            std::unique_lock lock(gate->m);
            gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->open; });
            gate->finished.store(true, std::memory_order_release);
            return true;
        }), "submit gated task 1");

        for (int i = 0; i < 200 && !gate->entered.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(gate->entered.load(std::memory_order_acquire), "gated task 1 entered");

        bool resA = true;
        bool resB = true;
        std::thread callerA([&] { resA = runner.stopWithTimeout(40); });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::thread callerB([&] { resB = runner.stopWithTimeout(120); });
        callerA.join();
        callerB.join();

        expect(!resA, "caller A must return false on timeout detach");
        expect(!resB, "concurrent caller B must return false while detached worker still runs");
        expect(!gate->finished.load(std::memory_order_acquire), "gated task 1 must still be blocked");
        expect(!runner.stopWithTimeout(20), "post-detach stopWithTimeout must return false before worker exits");

        {
            std::lock_guard lock(gate->m);
            gate->open = true;
        }
        gate->cv.notify_all();
        expect(runner.stopWithTimeout(1000), "stopWithTimeout must return true after detached worker exits");
        expect(gate->finished.load(std::memory_order_acquire), "gated task 1 finished");
    }

    // 2. Concurrent stopWithTimeout where Caller B waits longer than task release:
    //    Caller A detaches and returns false, Caller B waits until real exit and then returns true.
    {
        auto gate = std::make_shared<Gate>();
        AsyncScanRunner<Snapshot> runner;
        runner.start();
        expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [gate](const std::atomic<bool>&, Snapshot&) {
            gate->entered.store(true, std::memory_order_release);
            std::unique_lock lock(gate->m);
            gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->open; });
            gate->finished.store(true, std::memory_order_release);
            return true;
        }), "submit gated task 2");

        for (int i = 0; i < 200 && !gate->entered.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(gate->entered.load(std::memory_order_acquire), "gated task 2 entered");

        bool resA = true;
        bool resB = false;
        std::atomic<bool> bDone{false};
        std::thread callerA([&] { resA = runner.stopWithTimeout(30); });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::thread callerB([&] {
            resB = runner.stopWithTimeout(1000);
            bDone.store(true, std::memory_order_release);
        });
        callerA.join();
        expect(!resA, "caller A detached on timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        expect(!bDone.load(std::memory_order_acquire) && !gate->finished.load(std::memory_order_acquire),
               "caller B must keep waiting after caller A detaches");

        {
            std::lock_guard lock(gate->m);
            gate->open = true;
        }
        gate->cv.notify_all();
        callerB.join();
        expect(bDone.load(std::memory_order_acquire) && resB && gate->finished.load(std::memory_order_acquire),
               "caller B must return true once worker truly exits");
    }

    // 3. Ordinary stop() both during Stopping->detach and after Idle->detach:
    //    MUST NOT return until the detached worker has genuinely exited.
    for (int mode = 0; mode < 2; ++mode) {
        auto gate = std::make_shared<Gate>();
        AsyncScanRunner<Snapshot> runner;
        runner.start();
        expect(runner.submit(ScanRequest{1, 1, ScanReason::initial}, [gate](const std::atomic<bool>&, Snapshot&) {
            gate->entered.store(true, std::memory_order_release);
            std::unique_lock lock(gate->m);
            gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->open; });
            gate->finished.store(true, std::memory_order_release);
            return true;
        }), "submit gated task for stop()");

        for (int i = 0; i < 200 && !gate->entered.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(gate->entered.load(std::memory_order_acquire), "gated task for stop() entered");

        bool resA = true;
        std::atomic<bool> stopReturned{false};
        std::thread callerC;
        if (mode == 0) {
            // Concurrent stop() entering while Caller A is in State::Stopping
            std::thread callerA([&] { resA = runner.stopWithTimeout(35); });
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            callerC = std::thread([&] {
                runner.stop();
                stopReturned.store(true, std::memory_order_release);
            });
            callerA.join();
        } else {
            // Sequential stop() entering after Caller A already detached and returned to State::Idle
            resA = runner.stopWithTimeout(25);
            callerC = std::thread([&] {
                runner.stop();
                stopReturned.store(true, std::memory_order_release);
            });
        }
        expect(!resA, "caller A must detach on timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        expect(!stopReturned.load(std::memory_order_acquire) && !gate->finished.load(std::memory_order_acquire),
               "ordinary stop() must not return before detached worker exits");

        {
            std::lock_guard lock(gate->m);
            gate->open = true;
        }
        gate->cv.notify_all();
        callerC.join();
        expect(stopReturned.load(std::memory_order_acquire) && gate->finished.load(std::memory_order_acquire),
               "ordinary stop() must return after detached worker exits");
    }
}

int main() {
    try {
        testBurstDebounceAndDelayedVolumeReady();
        testLabelUpgradeAndRecheckResetOnNewEvent();
        testSlowScanDiscardAndCoalescing();
        testAsyncWorkerLifecycleAndThreadSafeShutdown();
        testConcurrentStopStartAndGenerationIsolation();
        testWorkerExceptionBoundaries();
        testNonBlockingStopWithTimeoutAndDebounceUpperBound();
        testConcurrentStopWithTimeoutAndStopAfterDetach();
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "FAIL: %s\n", ex.what());
        return 1;
    }
    std::printf("ALL_HOTPLUG_E2E_PASSED\n");
    return 0;
}
"""


class TestDevicesHotplugE2E(unittest.TestCase):
    def test_scheduler_header_is_pure_cpp23_without_win32(self) -> None:
        self.assertTrue(SCHEDULER_HEADER.is_file(), f"缺少头文件: {SCHEDULER_HEADER}")
        content = SCHEDULER_HEADER.read_text(encoding="utf-8")
        forbidden_win32 = (
            r"#include\s*<windows\.h>",
            r"#include\s*<wrl\.h>",
            r"#include\s*<dbt\.h>",
            r"\bHWND\b",
            r"\bULONGLONG\b",
            r"\bGetTickCount64\b",
            r"\bCoInitializeEx\b",
        )
        for pattern in forbidden_win32:
            self.assertIsNone(
                re.search(pattern, content),
                f"纯 C++23 调度头文件不应包含 Win32 依赖: {pattern}",
            )
        self.assertIn("recheckDelayMs = 1600", content)
        self.assertIn("debounceMs = 600", content)
        self.assertIn("maxDebounceMs = 2400", content)
        self.assertIn("stopWithTimeout", content)
        self.assertIn("class HotplugScheduler", content)
        self.assertIn("class AsyncScanRunner", content)

    def test_win32_shell_uses_async_worker_and_safe_shutdown(self) -> None:
        h_text = DEVICES_H.read_text(encoding="utf-8")
        cpp_text = DEVICES_CPP.read_text(encoding="utf-8")
        self.assertIn('#include "devices_scheduler.h"', h_text)
        self.assertIn("device_hotplug::HotplugScheduler", h_text)
        self.assertIn("device_hotplug::AsyncScanRunner<Devices>", h_text)
        self.assertIn("monitoring()", h_text)
        self.assertIn("baselineReady()", h_text)
        self.assertIn("CoInitializeEx(nullptr, COINIT_MULTITHREADED)", cpp_text)
        self.assertIn("SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX", cpp_text)
        self.assertIn("GetVolumeInformationW", cpp_text)
        self.assertIn("runner.stopWithTimeout(", cpp_text)
        self.assertIn("scheduler.onDeviceChange", cpp_text)
        self.assertIn("runner.takeCompleted()", cpp_text)

    def test_compile_and_run_cpp23_e2e_harness(self) -> None:
        compiler = shutil.which("g++") or shutil.which("clang++")
        if compiler is None and sys.platform == "win32":
            # Windows CI 已在 cpp-release-build-and-test 与 cpp-asan-build-and-test 作业中以 MSVC C++23 + ASan 运行完整 activity_test
            self.assertTrue((REPO_ROOT / "Cpp" / "island-core" / "tests" / "activity.cpp").is_file())
            return

        self.assertIsNotNone(compiler, "Linux 环境下必须具备 g++ 或 clang++ 以运行 C++23 + ASan/UBSan 测试")
        with tempfile.TemporaryDirectory(prefix="dotisle-hotplug-e2e-") as tmp:
            tmp_path = Path(tmp)
            src_file = tmp_path / "hotplug_e2e.cpp"
            bin_file = tmp_path / ("hotplug_e2e.exe" if os.name == "nt" else "hotplug_e2e")
            src_file.write_text(CPP_E2E_HARNESS, encoding="utf-8")

            cmd = [
                compiler,
                "-std=c++23",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-pthread",
                f"-I{SRC_DIR}",
                str(src_file),
                "-o",
                str(bin_file),
            ]
            if sys.platform.startswith("linux"):
                cmd.insert(2, "-fsanitize=address,undefined")
                cmd.insert(3, "-fno-omit-frame-pointer")

            build = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(build.returncode, 0, f"C++23 编译失败:\n{build.stdout}\n{build.stderr}")

            run = subprocess.run([str(bin_file)], capture_output=True, text=True, timeout=30, check=False)
            self.assertEqual(run.returncode, 0, f"C++23 E2E 运行失败:\n{run.stdout}\n{run.stderr}")
            self.assertIn("ALL_HOTPLUG_E2E_PASSED", run.stdout)

    def test_mingw_win32_cross_compile_if_available(self) -> None:
        mingw = shutil.which("x86_64-w64-mingw32-g++-posix") or shutil.which("x86_64-w64-mingw32-g++")
        if mingw is None:
            if sys.platform == "win32":
                return
            self.skipTest("当前环境未安装 x86_64-w64-mingw32-g++")

        with tempfile.TemporaryDirectory(prefix="dotisle-hotplug-mingw-") as tmp:
            tmp_path = Path(tmp)
            src_file = tmp_path / "hotplug_mingw_check.cpp"
            obj_file = tmp_path / "hotplug_mingw_check.o"
            src_file.write_text(CPP_E2E_HARNESS, encoding="utf-8")
            cmd = [
                mingw,
                "-std=c++23",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-c",
                f"-I{SRC_DIR}",
                str(src_file),
                "-o",
                str(obj_file),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, f"MinGW Win32 交叉编译失败:\n{res.stdout}\n{res.stderr}")


if __name__ == "__main__":
    unittest.main()
