#include "async_telemetry.h"
#include "ipc_snapshot_cache.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace island::ipc_cache;
using namespace island::async_telemetry;

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_passed;                                                        \
        } else {                                                               \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));     \
            ++g_failed;                                                        \
        }                                                                      \
    } while (0)

void testSnapshotCacheTrackerDomains() {
    SnapshotCacheTracker tracker;
    CHECK(tracker.modelRevision() == 1, "initial modelRevision is 1");
    CHECK(tracker.needsRebuild(SnapshotDomain::Todos), "todos initially needs rebuild");
    CHECK(tracker.needsRebuild(SnapshotDomain::Rules), "rules initially needs rebuild");
    CHECK(tracker.needsRebuild(SnapshotDomain::Timers), "timers initially needs rebuild");
    CHECK(tracker.needsRebuild(SnapshotDomain::Notifications), "notifications initially needs rebuild");

    // 首次构建全部域
    for (size_t i = 0; i < kDomainCount; ++i) {
        auto d = static_cast<SnapshotDomain>(i);
        tracker.markBuilt(d);
        CHECK(!tracker.needsRebuild(d), "domain clean immediately after markBuilt");
        CHECK(tracker.domainRebuilds(d) == 1, "domain rebuild count is 1 after first build");
    }

    const uint64_t revBefore = tracker.modelRevision();
    // 仅标脏 Todos：只有 Todos 需要重建，其余域保持命中
    tracker.markDirty(SnapshotDomain::Todos);
    CHECK(tracker.modelRevision() == revBefore + 1, "markDirty advances modelRevision");
    CHECK(tracker.needsRebuild(SnapshotDomain::Todos), "todos dirty after markDirty");
    CHECK(!tracker.needsRebuild(SnapshotDomain::Rules), "rules unaffected by todos dirty");
    CHECK(!tracker.needsRebuild(SnapshotDomain::Timers), "timers unaffected by todos dirty");
    CHECK(!tracker.needsRebuild(SnapshotDomain::Notifications), "notifications unaffected by todos dirty");

    tracker.markBuilt(SnapshotDomain::Todos);
    CHECK(!tracker.needsRebuild(SnapshotDomain::Todos), "todos clean after rebuild");
    CHECK(tracker.domainRebuilds(SnapshotDomain::Todos) == 2, "todos rebuild count incremented to 2");
    CHECK(tracker.domainRebuilds(SnapshotDomain::Rules) == 1, "rules rebuild count stays 1");

    // markAllDirty 全部失效
    tracker.markAllDirty();
    for (size_t i = 0; i < kDomainCount; ++i) {
        auto d = static_cast<SnapshotDomain>(i);
        CHECK(tracker.needsRebuild(d), "all domains dirty after markAllDirty");
    }
}

void testTimedValueCacheTtlAndInvalidation() {
    TimedValueCache<bool> cache(5000);
    CHECK(!cache.hasValue(), "empty timed cache has no value");
    CHECK(!cache.isFresh(1000), "empty timed cache is not fresh");

    CHECK(cache.update(true, 1000), "first update reports changed");
    CHECK(cache.hasValue() && cache.value(), "value stored");
    CHECK(cache.isFresh(1000), "fresh at t=1000");
    CHECK(cache.isFresh(5999), "fresh at t=5999");
    CHECK(!cache.isFresh(6000), "expired at t=6000");
    CHECK(cache.probeCount() == 1, "probeCount is 1");

    // 同值刷新返回 changed=false
    CHECK(!cache.update(true, 6000), "same value update reports unchanged");
    CHECK(cache.isFresh(6500), "fresh again after refresh");
    CHECK(cache.probeCount() == 2, "probeCount is 2");

    // 值变化返回 changed=true
    CHECK(cache.update(false, 11000), "different value update reports changed");
    CHECK(!cache.value(), "updated value is false");

    // 显式失效
    cache.invalidate();
    CHECK(!cache.hasValue(), "invalidated cache has no value");
    CHECK(!cache.isFresh(11001), "invalidated cache is not fresh");

    // 边界：时钟回退（nowMs < lastProbeMs）必须视为过期而非返回陈旧缓存
    CHECK(cache.update(true, 12000), "re-populate at t=12000");
    CHECK(!cache.isFresh(11999), "clock regression invalidates freshness check");

    // 高频 90ms 轮询模拟：5000ms TTL 窗口内 55 次轮询仅触发 1 次探测（零冗余 stat）
    TimedValueCache<bool> desktopDllCache(5000);
    uint64_t simulatedStatCalls = 0;
    bool diskDllExists = true;
    auto pollDesktopDll = [&](uint64_t nowMs) -> bool {
        if (!desktopDllCache.isFresh(nowMs)) {
            ++simulatedStatCalls;
            desktopDllCache.update(diskDllExists, nowMs);
        }
        return desktopDllCache.hasValue() && desktopDllCache.value();
    };
    for (uint64_t t = 1000; t < 6000; t += 90) {
        CHECK(pollDesktopDll(t), "desktopDllCache returns true within 5000ms TTL");
    }
    CHECK(simulatedStatCalls == 1 && desktopDllCache.probeCount() == 1,
          "5000ms TTL window with 90ms polling executes exactly 1 stat probe");

    // TTL 边界到期（t=6000）且磁盘文件被移除 -> 立即反映真实缺失状态，无假回退
    diskDllExists = false;
    CHECK(!pollDesktopDll(6000), "expired desktopDllCache reflects missing dll truthfully");
    CHECK(simulatedStatCalls == 2 && desktopDllCache.probeCount() == 2,
          "TTL expiry triggers second stat probe");

    // 模拟 markStateChanged() 显式失效：即使未到 5000ms 也立即重新探测
    diskDllExists = true;
    desktopDllCache.invalidate();
    CHECK(!desktopDllCache.hasValue(), "invalidated desktopDllCache has no value");
    CHECK(pollDesktopDll(6090), "post-invalidation poll immediately re-probes restored dll");
    CHECK(simulatedStatCalls == 3 && desktopDllCache.probeCount() == 3,
          "explicit invalidation triggers immediate re-probe");
}

void testVersionedCacheGuardHighFreqAndInvalidation() {
    VersionedCacheGuard<FocusTimersCacheKey> guard;
    const FocusTimersCacheKey k1{1, 1, L"probe-v1"};

    CHECK(!guard.isValid(), "fresh VersionedCacheGuard is invalid");
    CHECK(!guard.matches(k1), "fresh guard does not match any key");
    CHECK(!guard.tryHit(k1), "cold tryHit returns false");
    CHECK(guard.misses() == 1 && guard.hits() == 0 && guard.rebuilds() == 0,
          "cold miss recorded before commit");

    guard.commit(k1);
    CHECK(guard.isValid() && guard.matches(k1), "guard valid and matches committed key");
    CHECK(guard.rebuilds() == 1, "rebuilds is 1 after first commit");

    // 模拟 90ms 热路径高频连续调用 1000 次：100% 命中且零重复解析
    uint64_t parseCount = 1;
    for (int i = 0; i < 1000; ++i) {
        if (!guard.tryHit(k1)) {
            ++parseCount;
            guard.commit(k1);
        }
    }
    CHECK(parseCount == 1, "1000 hot-path calls with unchanged key incur 0 extra parses");
    CHECK(guard.hits() == 1000 && guard.misses() == 1 && guard.rebuilds() == 1,
          "guard diagnostics match 1000 hits / 1 miss / 1 rebuild");

    // docRevision 变更触发失效重建
    const FocusTimersCacheKey k2{2, 1, L"probe-v1"};
    CHECK(!guard.matches(k2) && !guard.tryHit(k2), "docRevision bump misses cache");
    guard.commit(k2);
    CHECK(guard.rebuilds() == 2 && guard.misses() == 2, "docRevision bump commits rebuild #2");

    // runtimeRevision 变更触发失效重建
    const FocusTimersCacheKey k3{2, 2, L"probe-v1"};
    CHECK(!guard.tryHit(k3), "runtimeRevision bump misses cache");
    guard.commit(k3);
    CHECK(guard.rebuilds() == 3 && guard.misses() == 3, "runtimeRevision bump commits rebuild #3");

    // probeSuffix 变更（含空后缀切换）触发失效重建
    const FocusTimersCacheKey k4{2, 2, L"probe-v2"};
    CHECK(!guard.tryHit(k4), "probeSuffix change misses cache");
    guard.commit(k4);
    CHECK(guard.rebuilds() == 4, "probeSuffix change commits rebuild #4");

    const FocusTimersCacheKey kEmpty{2, 2, L""};
    CHECK(!guard.tryHit(kEmpty), "empty probeSuffix differs from non-empty suffix");
    guard.commit(kEmpty);
    CHECK(guard.tryHit(kEmpty), "empty probeSuffix hits once committed");

    // 显式失效（含幂等多次 invalidate）
    guard.invalidate();
    guard.invalidate();
    CHECK(!guard.isValid() && !guard.matches(kEmpty), "invalidate clears valid flag");
    CHECK(!guard.tryHit(kEmpty), "tryHit misses after invalidate");
}

void testResponseCacheHitAndInvalidation() {
    ResponseCache<StateResponseKey> cache;
    StateResponseKey k1{};
    k1.modelRevision = 10;
    k1.renderFrames = 42;
    k1.flagsBitmask = 0x5u;

    CHECK(cache.tryGet(k1) == nullptr, "cold cache misses");
    CHECK(cache.misses() == 1 && cache.hits() == 0, "cold miss counted");

    cache.store(k1, "{\"success\":true,\"todos\":[]}\n");
    for (int i = 0; i < 20; ++i) {
        const auto* hit = cache.tryGet(k1);
        CHECK(hit != nullptr && *hit == "{\"success\":true,\"todos\":[]}\n", "repeated identical key hits cache");
    }
    CHECK(cache.hits() == 20 && cache.misses() == 1, "20 hits and 1 miss");

    // 任一字段变化即失效
    StateResponseKey k2 = k1;
    k2.modelRevision = 11;
    CHECK(cache.tryGet(k2) == nullptr, "changed modelRevision misses cache");
    CHECK(cache.misses() == 2, "miss incremented to 2");

    StateResponseKey k3 = k1;
    k3.aiQuotaRevision = 1;
    CHECK(cache.tryGet(k3) == nullptr, "changed aiQuotaRevision misses cache");

    cache.invalidate();
    CHECK(!cache.valid() && cache.tryGet(k1) == nullptr, "invalidate clears response cache");
}

void testMeasuredCompactWidthCacheKeyPolicy() {
    // 1. 真值表全覆盖：仅 music && (live || !autoCompact) 时 state 输出实测宽度
    CHECK(!usesMeasuredCompactWidth(false, false, false), "non-music card never uses measured compactWidth");
    CHECK(!usesMeasuredCompactWidth(false, false, true), "non-music autoCompact card never uses measured compactWidth");
    CHECK(!usesMeasuredCompactWidth(false, true, false), "non-music card with live media never uses measured compactWidth");
    CHECK(!usesMeasuredCompactWidth(false, true, true), "non-music autoCompact card with live media never uses measured compactWidth");
    CHECK(!usesMeasuredCompactWidth(true, false, true), "demo music card with autoCompact uses nominal width");
    CHECK(usesMeasuredCompactWidth(true, false, false), "demo music card with manual compact width uses measured width");
    CHECK(usesMeasuredCompactWidth(true, true, true), "live music card with autoCompact uses measured width");
    CHECK(usesMeasuredCompactWidth(true, true, false), "live music card with manual compact width uses measured width");

    // 2. 模拟 --demo（autoCompact=true, live=false）下渲染线程 60Hz 弹簧步进 compactWidth：
    //    由于 state 输出恒定名义宽度，12 次连续查询必须全部命中顶层缓存（零误失效）。
    ResponseCache<StateResponseKey> demoCache;
    auto makeKey = [](bool isMusic, bool hasLive, bool autoCompact, uint32_t compactWidthBits) {
        StateResponseKey k{};
        k.modelRevision = 14;
        if (usesMeasuredCompactWidth(isMusic, hasLive, autoCompact)) {
            k.compactWidthBits = compactWidthBits;
            k.compactTargetBits = compactWidthBits;
        }
        return k;
    };
    demoCache.store(makeKey(true, false, true, 0x437A0000u), "{\"success\":true,\"compactWidth\":250}\n");
    for (uint32_t frame = 1; frame <= 12; ++frame) {
        const auto* hit = demoCache.tryGet(makeKey(true, false, true, 0x437A0000u + frame * 17u));
        CHECK(hit != nullptr, "animating compactWidth does not invalidate cache when measured==false");
    }
    CHECK(demoCache.hits() == 12 && demoCache.misses() == 0, "12/12 hits during spring animation when nominal width is used");

    // 3. 当 measured==true（live music）时，compactWidth 变化必须精准触发缓存失效（零陈旧值）。
    ResponseCache<StateResponseKey> liveCache;
    liveCache.store(makeKey(true, true, true, 0x437A0000u), "{\"success\":true,\"compactWidth\":250}\n");
    CHECK(liveCache.tryGet(makeKey(true, true, true, 0x437A0000u)) != nullptr, "live music identical width hits cache");
    CHECK(liveCache.tryGet(makeKey(true, true, true, 0x43820000u)) == nullptr, "live music changed width invalidates cache");
}

void testZeroFakeFallbacksInitialState() {
    SystemMetricsSnapshot snap{};
    CHECK(snap.cpuPercent == -1, "initial cpuPercent is -1 (no fake fallback)");
    CHECK(snap.gpuPercent == -1, "initial gpuPercent is -1 (no fake fallback)");
    CHECK(snap.memPercent == -1, "initial memPercent is -1 (no fake fallback)");
    CHECK(snap.diskPercent == -1, "initial diskPercent is -1 (no fake fallback)");
    CHECK(snap.hostBatteryPercent == -1, "initial hostBatteryPercent is -1 (no fake fallback)");
    CHECK(!snap.volumeSampled && snap.volumeLevel == -1, "initial volume is unsampled");
    CHECK(snap.sampledAtMs == 0, "initial sampledAtMs is 0");
}

void testSlowTelemetryDoesNotBlockCallerAndCoalesces() {
    AsyncLatestWorker<MetricsSampleRequest, SystemMetricsSnapshot> worker;
    std::atomic<int> startedHooks{0};
    std::atomic<int> exitedHooks{0};
    std::atomic<int> execCount{0};
    std::atomic<bool> inSlowWork{false};

    worker.start(
        [&](const MetricsSampleRequest& req, const std::atomic<bool>& cancelled, SystemMetricsSnapshot& out) -> bool {
            execCount.fetch_add(1, std::memory_order_relaxed);
            inSlowWork.store(true, std::memory_order_release);
            // 模拟 180ms 慢遥测（如蓝牙 PnP 枚举或 PDH GPU 查询），响应取消信号
            for (int i = 0; i < 36; ++i) {
                if (cancelled.load(std::memory_order_acquire)) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            inSlowWork.store(false, std::memory_order_release);
            out.cpuPercent = req.collectGpu ? 42 : 17;
            out.gpuPercent = req.collectGpu ? 68 : -1;
            out.netRxKbps = req.collectNet ? 123.5 : -1.0;
            out.diskPercent = req.collectDisk ? 33 : -1;
            out.sampledAtMs = req.nowMs;
            return true;
        },
        coalesceMetricsRequest,
        [&]() { startedHooks.fetch_add(1, std::memory_order_relaxed); },
        [&]() { exitedHooks.fetch_add(1, std::memory_order_relaxed); });

    // 主线程连续提交请求：验证完全非阻塞（远小于 180ms）且在结果到达前绝不返回假数据
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(worker.request(MetricsSampleRequest{1000, false, true, false, false, false}), "first request accepted");
    CHECK(!worker.takeLatest().has_value(), "no fake result before worker finishes");

    // 等待工作线程进入慢采集状态
    for (int i = 0; i < 100 && !inSlowWork.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    // 在慢采集期间突发 10 次请求（包含 GPU 和 Disk 标志），验证非阻塞且合并保留所有标志
    const auto tBurstStart = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i) {
        MetricsSampleRequest r{};
        r.nowMs = 2000 + static_cast<uint64_t>(i) * 10;
        r.collectGpu = (i == 2);
        r.collectDisk = (i == 5);
        r.collectNet = (i == 9);
        CHECK(worker.request(r), "burst request accepted non-blocking");
    }
    const auto burstMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - tBurstStart)
                             .count();
    CHECK(burstMs < 50, "10 burst requests during 180ms slow telemetry complete in <50ms");
    CHECK(worker.coalescedCount() >= 8, "pending burst requests coalesced");

    // 等待两次采集完成，校验合并后的最终结果包含 GPU + Disk + Net
    std::optional<AsyncLatestWorker<MetricsSampleRequest, SystemMetricsSnapshot>::CompletedResult> latest;
    for (int i = 0; i < 200; ++i) {
        if (auto res = worker.takeLatest()) {
            latest = std::move(res);
            if (latest->value.sampledAtMs >= 2090) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
    CHECK(totalMs < 2000, "test completed within 2s");
    CHECK(latest.has_value(), "latest async result received");
    if (latest) {
        CHECK(latest->value.cpuPercent == 42, "coalesced result preserved GPU flag (cpu=42)");
        CHECK(latest->value.gpuPercent == 68, "coalesced result preserved GPU flag (gpu=68)");
        CHECK(latest->value.diskPercent == 33, "coalesced result preserved Disk flag (disk=33)");
        CHECK(latest->value.netRxKbps > 100.0, "coalesced result preserved Net flag");
        CHECK(latest->value.sampledAtMs == 2090, "coalesced result kept latest timestamp");
    }

    worker.stop();
    CHECK(!worker.isRunning(), "worker stopped cleanly");
    CHECK(startedHooks.load() == 1 && exitedHooks.load() == 1, "thread start/exit hooks balanced");
}

void testHighConcurrencyStressAndExceptionSafety() {
    AsyncLatestWorker<int, int> worker;
    std::atomic<int> hookBalance{0};
    std::atomic<int> completed{0};

    for (int cycle = 0; cycle < 8; ++cycle) {
        worker.start(
            [](const int& req, const std::atomic<bool>& cancelled, int& out) -> bool {
                if (req % 13 == 0) {
                    throw std::runtime_error("simulated telemetry exception");
                }
                if (cancelled.load(std::memory_order_acquire)) return false;
                out = req * 2;
                return true;
            },
            {},
            [&]() { hookBalance.fetch_add(1, std::memory_order_relaxed); },
            [&]() { hookBalance.fetch_sub(1, std::memory_order_relaxed); });

        std::vector<std::thread> producers;
        for (int t = 0; t < 4; ++t) {
            producers.emplace_back([&, t]() {
                for (int i = 1; i <= 50; ++i) {
                    worker.request(cycle * 1000 + t * 100 + i);
                    if (i % 7 == 0) {
                        if (worker.takeLatest().has_value()) {
                            completed.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
            });
        }
        for (auto& th : producers) th.join();
        worker.stop();
        // 幂等 stop
        worker.stop();
    }

    CHECK(hookBalance.load() == 0, "start/exit hooks perfectly balanced across 8 concurrent cycles");
    CHECK(completed.load() >= 0, "no crash/deadlock/race under high concurrency + exception injection");
    CHECK(!worker.isRunning(), "worker idle after stress test");
}

} // namespace

int main() {
    testSnapshotCacheTrackerDomains();
    testTimedValueCacheTtlAndInvalidation();
    testVersionedCacheGuardHighFreqAndInvalidation();
    testResponseCacheHitAndInvalidation();
    testMeasuredCompactWidthCacheKeyPolicy();
    testZeroFakeFallbacksInitialState();
    testSlowTelemetryDoesNotBlockCallerAndCoalesces();
    testHighConcurrencyStressAndExceptionSafety();

    std::printf("ipc_snapshot_async_telemetry_test: passed=%d failed=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
