#pragma once

#include "worker_lifecycle_guard.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace island::media_async {

struct NeteaseCoverLoaderConfig {
    std::size_t maxCacheEntries = 16u;
    std::uint64_t failureCooldownMs = 30'000ULL;
};

struct NeteaseCoverLoaderStats {
    std::uint64_t fetchCalls = 0;
    std::uint64_t cacheHits = 0;
    std::uint64_t completedCount = 0;
    std::uint64_t failedCount = 0;
    std::uint64_t staleDiscards = 0;
};

/// 网易云专辑封面异步下载与解码调度器（纯 C++23 跨平台核心）：
/// - 媒体轮询线程调用 request() / poll() / cancel() 严格非阻塞，先发布曲目与歌词；
/// - 单后台线程串行拉取并解码封面，支持最新请求覆盖（快速切歌不堆积队列）；
/// - 通过 trackGen 代际号防止慢网络回包乱序覆盖新曲目封面；
/// - 内置有界 URL LRU 缓存与失败冷却，析构/shutdown() 安全唤醒并 join。
template <typename ArtworkPtr>
class NeteaseCoverAsyncLoader {
public:
    using FetchFn = std::function<ArtworkPtr(std::wstring_view url)>;
    using WakeFn = std::function<void()>;
    using ThreadHookFn = std::function<void()>;

    explicit NeteaseCoverAsyncLoader(NeteaseCoverLoaderConfig cfg,
                                     FetchFn fetcher,
                                     WakeFn onReady = {},
                                     ThreadHookFn onThreadStart = {},
                                     ThreadHookFn onThreadExit = {})
        : cfg_(cfg),
          fetcher_(std::move(fetcher)),
          onReady_(std::move(onReady)),
          onThreadStart_(std::move(onThreadStart)),
          onThreadExit_(std::move(onThreadExit)) {
        if (cfg_.maxCacheEntries == 0) cfg_.maxCacheEntries = 1u;
    }

    ~NeteaseCoverAsyncLoader() {
        shutdown();
    }

    NeteaseCoverAsyncLoader(const NeteaseCoverAsyncLoader&) = delete;
    NeteaseCoverAsyncLoader& operator=(const NeteaseCoverAsyncLoader&) = delete;

    void setWakeCallback(WakeFn cb) {
        std::lock_guard lk(mu_);
        onReady_ = std::move(cb);
    }

    /// 非阻塞发起封面异步拉取；若命中 URL 缓存则立即写入当前代际的就绪槽并返回 true。
    bool request(std::uint64_t generation, std::wstring url, std::uint64_t nowMs = steadyNowMs()) {
        if (url.empty()) return false;
        std::unique_lock lk(mu_);
        if (stopped_ || !lifecycle_.canAcceptWorkLocked()) return false;
        activeGeneration_ = generation;

        if (auto cached = lookupCacheLocked(url)) {
            ++stats_.cacheHits;
            completed_ = CompletedItem{generation, url, std::move(*cached)};
            return true;
        }

        if (auto failIt = failedUntil_.find(url); failIt != failedUntil_.end()) {
            if (nowMs < failIt->second) {
                return false;
            }
            failedUntil_.erase(failIt);
        }

        // 去重：同代际同 URL 已在拉取、已排队或已就绪时直接跳过
        if (inFlight_ && inFlightGeneration_ == generation && inFlightUrl_ == url) {
            return false;
        }
        if (pending_ && pending_->generation == generation && pending_->url == url) {
            return false;
        }
        if (completed_ && completed_->generation == generation && completed_->url == url) {
            return false;
        }

        ensureWorkerStartedLocked(lk);
        pending_ = PendingJob{generation, std::move(url)};
        cv_.notify_one();
        return false;
    }

    /// 非阻塞拉取当前代际的已完成封面；旧代际结果自动丢弃防乱序覆盖。
    std::optional<ArtworkPtr> poll(std::uint64_t expectedGeneration) {
        std::lock_guard lk(mu_);
        if (!completed_) return std::nullopt;
        if (completed_->generation != expectedGeneration) {
            if (completed_->generation < expectedGeneration) {
                completed_.reset();
                ++stats_.staleDiscards;
            }
            return std::nullopt;
        }
        ArtworkPtr out = std::move(completed_->artwork);
        completed_.reset();
        return out;
    }

    /// 切歌或待机时非阻塞推进代际号并丢弃过期排队/完成项。
    void cancel(std::uint64_t newGeneration) {
        std::lock_guard lk(mu_);
        activeGeneration_ = newGeneration;
        pending_.reset();
        if (completed_ && completed_->generation != newGeneration) {
            completed_.reset();
        }
    }

    void shutdown() noexcept {
        lifecycle_.stop(
            mu_,
            /*permanent=*/true,
            [this]() {
                stopped_ = true;
                pending_.reset();
                completed_.reset();
            },
            [this]() { cv_.notify_all(); });
    }

    NeteaseCoverLoaderStats stats() const {
        std::lock_guard lk(mu_);
        return stats_;
    }

private:
    struct PendingJob {
        std::uint64_t generation = 0;
        std::wstring url;
    };

    struct CompletedItem {
        std::uint64_t generation = 0;
        std::wstring url;
        ArtworkPtr artwork;
    };

    struct CacheEntry {
        std::wstring url;
        ArtworkPtr artwork;
    };

    static std::uint64_t steadyNowMs() noexcept {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
    }

    void ensureWorkerStartedLocked(std::unique_lock<std::mutex>& lk) {
        if (!stopped_) {
            lifecycle_.startLocked(lk, [this]() { workerLoop(); });
        }
    }

    std::optional<ArtworkPtr> lookupCacheLocked(const std::wstring& url) {
        auto it = cacheIndex_.find(url);
        if (it == cacheIndex_.end()) return std::nullopt;
        cacheList_.splice(cacheList_.begin(), cacheList_, it->second);
        return it->second->artwork;
    }

    void putCacheLocked(const std::wstring& url, ArtworkPtr artwork) {
        if (auto it = cacheIndex_.find(url); it != cacheIndex_.end()) {
            it->second->artwork = std::move(artwork);
            cacheList_.splice(cacheList_.begin(), cacheList_, it->second);
            return;
        }
        cacheList_.push_front(CacheEntry{url, std::move(artwork)});
        cacheIndex_.emplace(cacheList_.front().url, cacheList_.begin());
        while (cacheList_.size() > cfg_.maxCacheEntries) {
            const auto& victim = cacheList_.back();
            cacheIndex_.erase(victim.url);
            cacheList_.pop_back();
        }
    }

    void workerLoop() {
        if (onThreadStart_) {
            try {
                onThreadStart_();
            } catch (...) {}
        }
        for (;;) {
            PendingJob job{};
            FetchFn fetchCopy;
            {
                std::unique_lock lk(mu_);
                cv_.wait(lk, [this]() { return stopped_ || pending_.has_value(); });
                if (stopped_) break;
                job = std::move(*pending_);
                pending_.reset();
                inFlight_ = true;
                inFlightGeneration_ = job.generation;
                inFlightUrl_ = job.url;
                fetchCopy = fetcher_;
                ++stats_.fetchCalls;
            }

            ArtworkPtr fetched{};
            try {
                if (fetchCopy) {
                    fetched = fetchCopy(job.url);
                }
            } catch (...) {
                fetched = ArtworkPtr{};
            }

            WakeFn wakeCopy;
            {
                std::lock_guard lk(mu_);
                inFlight_ = false;
                inFlightGeneration_ = 0;
                inFlightUrl_.clear();
                if (stopped_) break;

                if (fetched) {
                    failedUntil_.erase(job.url);
                    putCacheLocked(job.url, fetched);
                    ++stats_.completedCount;
                    if (job.generation == activeGeneration_) {
                        completed_ = CompletedItem{job.generation, job.url, std::move(fetched)};
                        wakeCopy = onReady_;
                    } else {
                        ++stats_.staleDiscards;
                    }
                } else {
                    if (failedUntil_.size() >= 64u) {
                        failedUntil_.clear();
                    }
                    failedUntil_[job.url] = steadyNowMs() + cfg_.failureCooldownMs;
                    ++stats_.failedCount;
                }
            }

            if (wakeCopy) {
                try {
                    wakeCopy();
                } catch (...) {}
            }
        }
        if (onThreadExit_) {
            try {
                onThreadExit_();
            } catch (...) {}
        }
    }

    NeteaseCoverLoaderConfig cfg_;
    FetchFn fetcher_;
    WakeFn onReady_;
    ThreadHookFn onThreadStart_;
    ThreadHookFn onThreadExit_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    island::worker_lifecycle::SingleWorkerGuard lifecycle_;
    bool stopped_ = false;
    std::uint64_t activeGeneration_ = 0;
    bool inFlight_ = false;
    std::uint64_t inFlightGeneration_ = 0;
    std::wstring inFlightUrl_;
    std::optional<PendingJob> pending_;
    std::optional<CompletedItem> completed_;
    std::list<CacheEntry> cacheList_;
    std::unordered_map<std::wstring, typename std::list<CacheEntry>::iterator> cacheIndex_;
    std::unordered_map<std::wstring, std::uint64_t> failedUntil_;
    NeteaseCoverLoaderStats stats_{};
};

} // namespace island::media_async
