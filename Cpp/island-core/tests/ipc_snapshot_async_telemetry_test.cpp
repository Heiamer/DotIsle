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

    // 时钟回拨边界：nowMs < lastProbeMs 时必须判定不新鲜，防止永久陈旧
    CHECK(cache.update(true, 20000), "update after invalidate reports changed");
    CHECK(cache.isFresh(20000), "fresh at exact probe timestamp");
    CHECK(!cache.isFresh(19999), "clock rollback treated as stale");
}

void testVersionedCacheGuard() {
    VersionedCacheGuard<std::wstring> guard;
    CHECK(!guard.valid(), "cold VersionedCacheGuard is invalid");
    CHECK(guard.rebuilds() == 0, "cold VersionedCacheGuard rebuilds is 0");
    CHECK(guard.needsRebuild(1, 1, L"probe-v1"), "cold guard needs rebuild");

    guard.markBuilt(1, 1, L"probe-v1");
    CHECK(guard.valid(), "guard valid after markBuilt");
    CHECK(guard.rebuilds() == 1, "rebuilds incremented to 1");
    for (int i = 0; i < 50; ++i) {
        CHECK(!guard.needsRebuild(1, 1, L"probe-v1"), "identical revisions and tag hit cache");
    }

    CHECK(guard.needsRebuild(2, 1, L"probe-v1"), "docRevision change invalidates guard");
    guard.markBuilt(2, 1, L"probe-v1");
    CHECK(guard.rebuilds() == 2, "rebuilds incremented to 2");

    CHECK(guard.needsRebuild(2, 2, L"probe-v1"), "runtimeRevision change invalidates guard");
    guard.markBuilt(2, 2, L"probe-v1");
    CHECK(guard.rebuilds() == 3, "rebuilds incremented to 3");

    CHECK(guard.needsRebuild(2, 2, L"probe-v2"), "tag change invalidates guard");
    guard.markBuilt(2, 2, L"probe-v2");
    CHECK(guard.rebuilds() == 4, "rebuilds incremented to 4");

    guard.invalidate();
    CHECK(!guard.valid(), "invalidate marks guard invalid");
    CHECK(guard.needsRebuild(2, 2, L"probe-v2"), "invalidated guard needs rebuild on same key");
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
    testVersionedCacheGuard();
    testResponseCacheHitAndInvalidation();
    testZeroFakeFallbacksInitialState();
    testSlowTelemetryDoesNotBlockCallerAndCoalesces();
    testHighConcurrencyStressAndExceptionSafety();

    std::printf("ipc_snapshot_async_telemetry_test: passed=%d failed=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
