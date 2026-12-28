#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace island::ipc_cache {

enum class SnapshotDomain : uint8_t {
    Settings = 0,
    Todos,
    Rules,
    Timers,
    Notifications,
    PluginCards,
    AiQuota,
    Calendar,
    Telemetry,
    Media,
    Environment,
    Dynamic,
    Count
};

inline constexpr size_t kDomainCount = static_cast<size_t>(SnapshotDomain::Count);

struct CacheDiagnostics {
    uint64_t modelRevision = 0;
    uint64_t fullHits = 0;
    uint64_t fullMisses = 0;
    std::array<uint64_t, kDomainCount> domainRevisions{};
    std::array<uint64_t, kDomainCount> domainRebuilds{};
};

// 纯 C++23 分域脏标记与版本号跟踪器：
// - 每个域维护单调递增的 revision 与已构建缓存版本 cachedRevision；
// - 任一域标脏时同时推进全局 modelRevision，驱动顶层 state 响应缓存失效；
// - 仅当对应域 revision != cachedRevision 时触发该域重建，避免 90ms 轮询无谓深拷贝。
class SnapshotCacheTracker {
public:
    SnapshotCacheTracker() {
        revisions_.fill(1);
        cachedRevisions_.fill(0);
        rebuilds_.fill(0);
    }

    void markDirty(SnapshotDomain domain) noexcept {
        const size_t idx = static_cast<size_t>(domain);
        if (idx >= kDomainCount) return;
        ++revisions_[idx];
        ++modelRevision_;
    }

    void markAllDirty() noexcept {
        for (size_t i = 0; i < kDomainCount; ++i) {
            ++revisions_[i];
        }
        ++modelRevision_;
    }

    bool needsRebuild(SnapshotDomain domain) const noexcept {
        const size_t idx = static_cast<size_t>(domain);
        if (idx >= kDomainCount) return true;
        return revisions_[idx] != cachedRevisions_[idx];
    }

    void markBuilt(SnapshotDomain domain) noexcept {
        const size_t idx = static_cast<size_t>(domain);
        if (idx >= kDomainCount) return;
        cachedRevisions_[idx] = revisions_[idx];
        ++rebuilds_[idx];
    }

    uint64_t domainRevision(SnapshotDomain domain) const noexcept {
        const size_t idx = static_cast<size_t>(domain);
        return idx < kDomainCount ? revisions_[idx] : 0;
    }

    uint64_t domainRebuilds(SnapshotDomain domain) const noexcept {
        const size_t idx = static_cast<size_t>(domain);
        return idx < kDomainCount ? rebuilds_[idx] : 0;
    }

    uint64_t modelRevision() const noexcept { return modelRevision_; }

    void recordFullHit() noexcept { ++fullHits_; }
    void recordFullMiss() noexcept { ++fullMisses_; }

    uint64_t fullHits() const noexcept { return fullHits_; }
    uint64_t fullMisses() const noexcept { return fullMisses_; }

    CacheDiagnostics diagnostics() const noexcept {
        CacheDiagnostics out{};
        out.modelRevision = modelRevision_;
        out.fullHits = fullHits_;
        out.fullMisses = fullMisses_;
        out.domainRevisions = revisions_;
        out.domainRebuilds = rebuilds_;
        return out;
    }

private:
    std::array<uint64_t, kDomainCount> revisions_{};
    std::array<uint64_t, kDomainCount> cachedRevisions_{};
    std::array<uint64_t, kDomainCount> rebuilds_{};
    uint64_t modelRevision_ = 1;
    uint64_t fullHits_ = 0;
    uint64_t fullMisses_ = 0;
};

// 带 TTL 与显式失效的轻量探针缓存（用于热路径中避免每 90ms 执行文件系统 stat 或注册表读取）。
template<class T>
class TimedValueCache {
public:
    explicit TimedValueCache(uint64_t ttlMs = 5000) noexcept : ttlMs_(ttlMs) {}

    bool isFresh(uint64_t nowMs) const noexcept {
        return valid_ && nowMs >= lastProbeMs_ && (nowMs - lastProbeMs_) < ttlMs_;
    }

    bool hasValue() const noexcept { return valid_; }

    const T& value() const noexcept { return value_; }

    // 更新缓存值；若值发生变化（或首次写入）返回 true。
    bool update(T next, uint64_t nowMs) {
        const bool changed = !valid_ || !(value_ == next);
        value_ = std::move(next);
        lastProbeMs_ = nowMs;
        valid_ = true;
        ++probeCount_;
        return changed;
    }

    void invalidate() noexcept {
        valid_ = false;
        lastProbeMs_ = 0;
    }

    uint64_t probeCount() const noexcept { return probeCount_; }
    uint64_t ttlMs() const noexcept { return ttlMs_; }
    void setTtlMs(uint64_t ttlMs) noexcept { ttlMs_ = ttlMs; }

private:
    T value_{};
    uint64_t ttlMs_ = 5000;
    uint64_t lastProbeMs_ = 0;
    uint64_t probeCount_ = 0;
    bool valid_ = false;
};

// 纯 C++23 版本化缓存守卫：
// - 以复合版本键判定派生快照是否可 O(1) 复用，避免 90ms 热路径重复 JSON 往返解析；
// - 支持显式失效与 hits / misses / rebuilds 统计。
template<class Key>
class VersionedCacheGuard {
public:
    bool isValid() const noexcept { return valid_; }

    bool matches(const Key& key) const noexcept(noexcept(cachedKey_ == key)) {
        return valid_ && cachedKey_ == key;
    }

    // 尝试命中缓存：有效且键一致时累加 hits 并返回 true；否则累加 misses 并返回 false。
    bool tryHit(const Key& key) noexcept(noexcept(cachedKey_ == key)) {
        if (valid_ && cachedKey_ == key) {
            ++hits_;
            return true;
        }
        ++misses_;
        return false;
    }

    // 提交已重建的缓存键并记录重建次数。
    void commit(Key key) {
        cachedKey_ = std::move(key);
        valid_ = true;
        ++rebuilds_;
    }

    void invalidate() noexcept {
        valid_ = false;
    }

    uint64_t hits() const noexcept { return hits_; }
    uint64_t misses() const noexcept { return misses_; }
    uint64_t rebuilds() const noexcept { return rebuilds_; }

private:
    Key cachedKey_{};
    bool valid_ = false;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
    uint64_t rebuilds_ = 0;
};

// Focus 计时器列表带探针后缀时的复合版本键（纯 C++23，零 Win32 依赖）。
struct FocusTimersCacheKey {
    uint64_t docRevision = 0;
    uint64_t runtimeRevision = 0;
    std::wstring probeSuffix;

    bool operator==(const FocusTimersCacheKey&) const = default;
};

// 判断当前 state 快照是否实际使用渲染线程实时测量的 compactTarget/compactWidth。
// 与 Model::snapshot 的名义宽度/实测宽度分流保持单一真相源：
// 当返回 false 时，state 输出固定名义宽度（nominal），不应将渲染线程每帧弹簧步进的
// compactWidth / compactTarget 纳入 StateResponseKey，避免无谓顶层缓存失效。
inline constexpr bool usesMeasuredCompactWidth(bool isMusicCard, bool hasLiveMedia, bool autoCompact) noexcept {
    return isMusicCard && (hasLiveMedia || !autoCompact);
}

// 顶层 "state" IPC 响应完整指纹键：
// 覆盖 Model 域版本、全部异步子模块版本、服务端原子可见性/全屏/渲染/播放字段与媒体快照指针指纹。
struct StateResponseKey {
    uint64_t modelRevision = 0;
    uint64_t aiQuotaRevision = 0;
    uint64_t calendarRevision = 0;
    uint64_t updaterRevision = 0;
    uint64_t serverGeneration = 0;
    uint64_t renderFrames = 0;
    uint64_t mediaReceipt = 0;
    uintptr_t livePtr = 0;
    uintptr_t activityPtr = 0;
    uintptr_t mediaPolicyPtr = 0;
    uint64_t liveCoverVersion = 0;
    uint64_t livePositionBits = 0;
    uint64_t liveDurationBits = 0;
    uint64_t liveWordFractionBits = 0;
    uint64_t liveLineLen = 0;
    uint64_t compactTargetBits = 0;
    uint64_t compactWidthBits = 0;
    uint64_t fullscreenTriggerWindow = 0;
    uint64_t fullscreenTriggerMonitor = 0;
    uint64_t demoSecondsBits = 0;
    int32_t locks = -1;
    uint32_t tier = 0;
    uint32_t flagsBitmask = 0;

    bool operator==(const StateResponseKey&) const noexcept = default;
};

// 顶层序列化响应缓存：当 Key 完全一致时 O(1) 返回已编码的 UTF-8 JSON 行。
template<class Key = StateResponseKey>
class ResponseCache {
public:
    const std::string* tryGet(const Key& key) noexcept {
        if (valid_ && key == cachedKey_) {
            ++hits_;
            return &cachedPayload_;
        }
        ++misses_;
        return nullptr;
    }

    void store(const Key& key, std::string payload) {
        cachedKey_ = key;
        cachedPayload_ = std::move(payload);
        valid_ = true;
    }

    void invalidate() noexcept {
        valid_ = false;
        cachedPayload_.clear();
    }

    bool valid() const noexcept { return valid_; }
    uint64_t hits() const noexcept { return hits_; }
    uint64_t misses() const noexcept { return misses_; }

private:
    Key cachedKey_{};
    std::string cachedPayload_;
    bool valid_ = false;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

} // namespace island::ipc_cache
