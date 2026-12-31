#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace island::async_cache {

inline constexpr std::uint32_t kMaxDecodedImageDim = 4096u;
inline constexpr std::size_t kMaxDecodedImageBytes =
    static_cast<std::size_t>(kMaxDecodedImageDim) * static_cast<std::size_t>(kMaxDecodedImageDim) * 4u;

/// 后台解码完成的 32bpp 预乘 BGRA 位图数据（纯 CPU 内存，可安全跨线程传递并在渲染线程上传至 D2D）。
struct DecodedBgraImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;

    bool valid() const noexcept {
        if (width == 0 || height == 0 || width > kMaxDecodedImageDim || height > kMaxDecodedImageDim) {
            return false;
        }
        const std::size_t expected =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
        return expected <= kMaxDecodedImageBytes && pixels.size() == expected;
    }

    std::size_t byteSize() const noexcept {
        return pixels.size();
    }
};

/// 相册解码结果（附带覆盖绘制尺寸，保持与原有 paintPhoto 完全一致的纵横比裁剪输出）。
struct DecodedPhotoFrame {
    DecodedBgraImage image;
    float drawWidth = 0.f;
    float drawHeight = 0.f;
    std::wstring sourcePath;
    std::uint64_t sourceSize = 0;
    std::uint64_t sourceMtime = 0;

    bool valid() const noexcept {
        return image.valid() && drawWidth > 0.f && drawHeight > 0.f;
    }

    std::size_t byteSize() const noexcept {
        return image.byteSize();
    }
};

/// 通用有界 LRU 缓存（支持条目数上限与可选字节数上限，O(1) 查找/提升/淘汰）。
template <typename Key, typename Value, typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
class BoundedLruCache {
public:
    explicit BoundedLruCache(std::size_t maxEntries = 64, std::size_t maxBytes = 0) noexcept
        : maxEntries_(maxEntries == 0 ? 1 : maxEntries), maxBytes_(maxBytes) {}

    bool contains(const Key& key) const {
        return index_.find(key) != index_.end();
    }

    std::optional<Value> get(const Key& key) {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return std::nullopt;
        }
        entries_.splice(entries_.begin(), entries_, it->second);
        ++hits_;
        return it->second->value;
    }

    Value* getMutablePtr(const Key& key) {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return nullptr;
        }
        entries_.splice(entries_.begin(), entries_, it->second);
        ++hits_;
        return &it->second->value;
    }

    void put(const Key& key, Value value, std::size_t itemBytes = 0) {
        if (maxBytes_ > 0 && itemBytes > maxBytes_) {
            // 单条超过总预算时直接拒绝写入，不破坏已有热缓存
            return;
        }
        if (auto it = index_.find(key); it != index_.end()) {
            totalBytes_ -= it->second->bytes;
            it->second->value = std::move(value);
            it->second->bytes = itemBytes;
            totalBytes_ += itemBytes;
            entries_.splice(entries_.begin(), entries_, it->second);
            evictIfNeeded();
            return;
        }
        entries_.push_front(Entry{key, std::move(value), itemBytes});
        index_.emplace(entries_.front().key, entries_.begin());
        totalBytes_ += itemBytes;
        evictIfNeeded();
    }

    bool erase(const Key& key) {
        auto it = index_.find(key);
        if (it == index_.end()) return false;
        totalBytes_ -= it->second->bytes;
        entries_.erase(it->second);
        index_.erase(it);
        return true;
    }

    void clear() noexcept {
        index_.clear();
        entries_.clear();
        totalBytes_ = 0;
    }

    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t capacity() const noexcept { return maxEntries_; }
    std::size_t totalBytes() const noexcept { return totalBytes_; }
    std::uint64_t hits() const noexcept { return hits_; }
    std::uint64_t misses() const noexcept { return misses_; }
    std::uint64_t evictions() const noexcept { return evictions_; }

private:
    struct Entry {
        Key key;
        Value value;
        std::size_t bytes = 0;
    };

    void evictIfNeeded() noexcept {
        while (!entries_.empty() &&
               (entries_.size() > maxEntries_ || (maxBytes_ > 0 && totalBytes_ > maxBytes_))) {
            const auto& victim = entries_.back();
            totalBytes_ -= victim.bytes;
            index_.erase(victim.key);
            entries_.pop_back();
            ++evictions_;
        }
    }

    std::size_t maxEntries_;
    std::size_t maxBytes_;
    std::size_t totalBytes_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
    std::list<Entry> entries_;
    std::unordered_map<Key, typename std::list<Entry>::iterator, Hash, Equal> index_;
};

enum class AsyncLookupStatus : std::uint8_t {
    Ready = 0,
    Pending,
    FailedCooldown,
};

template <typename Result>
struct AsyncLookup {
    AsyncLookupStatus status = AsyncLookupStatus::Pending;
    std::optional<Result> value;
};

struct AsyncLoaderConfig {
    std::size_t maxCacheEntries = 64;
    std::size_t maxCacheBytes = 16u * 1024u * 1024u;
    std::size_t maxQueueDepth = 64;
    std::size_t maxNegativeEntries = 128;
    std::uint64_t failureCooldownMs = 30'000ULL;
};

struct AsyncLoaderStats {
    std::uint64_t cacheHits = 0;
    std::uint64_t cacheMisses = 0;
    std::uint64_t jobsEnqueued = 0;
    std::uint64_t jobsCompleted = 0;
    std::uint64_t jobsFailed = 0;
    std::uint64_t jobsDropped = 0;
    std::size_t cachedEntries = 0;
    std::size_t cachedBytes = 0;
    std::size_t negativeEntries = 0;
    std::size_t inFlightCount = 0;
};

/// 线程安全的后台异步资源加载器与有界 LRU 缓存。
/// - UI/渲染线程调用 tryGetOrEnqueue() 严格非阻塞（仅 O(1) 内存查询或入队）；
/// - 后台工作线程串行执行加载回调（捕获所有异常，防止工作线程崩溃）；
/// - 失败/空结果绝不写入正向 LRU 缓存，仅记录带 TTL 的负向冷却时间戳，避免每帧重复失败重试；
/// - 析构或 shutdown() 时安全唤醒并 join 后台线程，无死锁、无悬空回调。
template <typename Key, typename Result, typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
class AsyncAssetLoader {
public:
    using LoadFn = std::function<std::optional<Result>(const Key&)>;
    using ValidateFn = std::function<bool(const Result&)>;
    using SizeFn = std::function<std::size_t(const Result&)>;
    using ReadyCallback = std::function<void(const Key&)>;
    using ThreadInitFn = std::function<void()>;
    using ThreadCleanupFn = std::function<void()>;
    using ClockFn = std::function<std::uint64_t()>;

    AsyncAssetLoader(
        AsyncLoaderConfig cfg,
        LoadFn loader,
        ValidateFn validator,
        SizeFn sizer,
        ReadyCallback onReady = {},
        ThreadInitFn onThreadStart = {},
        ThreadCleanupFn onThreadExit = {},
        ClockFn clock = {})
        : cfg_(cfg),
          cache_(cfg.maxCacheEntries, cfg.maxCacheBytes),
          loader_(std::move(loader)),
          validator_(std::move(validator)),
          sizer_(std::move(sizer)),
          onReady_(std::move(onReady)),
          onThreadStart_(std::move(onThreadStart)),
          onThreadExit_(std::move(onThreadExit)),
          clock_(std::move(clock)) {}

    ~AsyncAssetLoader() {
        shutdown();
    }

    AsyncAssetLoader(const AsyncAssetLoader&) = delete;
    AsyncAssetLoader& operator=(const AsyncAssetLoader&) = delete;

    /// 非阻塞查询缓存；未命中且不在失败冷却期内则投递后台任务并立即返回 Pending。
    /// 冷却判定统一使用内部单调时钟（或构造注入的测试时钟），避免跨时钟域混比导致空转或永久冷却。
    AsyncLookup<Result> tryGetOrEnqueue(const Key& key) {
        const std::uint64_t nowMs = currentNowMs();
        std::lock_guard lk(mu_);
        if (auto cached = cache_.get(key)) {
            return AsyncLookup<Result>{AsyncLookupStatus::Ready, std::move(cached)};
        }
        if (auto negIt = failedUntil_.find(key); negIt != failedUntil_.end()) {
            if (nowMs < negIt->second) {
                return AsyncLookup<Result>{AsyncLookupStatus::FailedCooldown, std::nullopt};
            }
            failedUntil_.erase(negIt);
        }
        if (inFlight_.find(key) != inFlight_.end()) {
            return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
        }
        if (stopped_) {
            return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
        }
        if (queue_.size() >= cfg_.maxQueueDepth) {
            // 丢弃最旧未执行请求以保证队列有界且最新视图优先
            const Key dropped = std::move(queue_.front());
            queue_.pop_front();
            inFlight_.erase(dropped);
            ++jobsDropped_;
        }
        ensureWorkerStartedLocked();
        queue_.push_back(key);
        inFlight_.insert(key);
        ++jobsEnqueued_;
        cv_.notify_all(); // The worker and waitFor callers share this condition variable.
        return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
    }

    /// 兼容旧签名的重载：忽略外部异源时间戳，统一委派给内部单调时钟重载以杜绝跨时钟域偏差。
    AsyncLookup<Result> tryGetOrEnqueue(const Key& key, std::uint64_t /*ignoredExternalNowMs*/) {
        return tryGetOrEnqueue(key);
    }

    /// 预览等一次性渲染可等待后台结果；超时仍返回当前状态，不把 Pending 当成永久失败。
    AsyncLookup<Result> waitFor(const Key& key, std::uint64_t timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        std::unique_lock lk(mu_);
        for (;;) {
            if (auto cached = cache_.get(key)) {
                return AsyncLookup<Result>{AsyncLookupStatus::Ready, std::move(cached)};
            }
            if (auto negIt = failedUntil_.find(key); negIt != failedUntil_.end()) {
                if (currentNowMs() < negIt->second) {
                    return AsyncLookup<Result>{AsyncLookupStatus::FailedCooldown, std::nullopt};
                }
                failedUntil_.erase(negIt);
                if (inFlight_.find(key) == inFlight_.end()) {
                    return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
                }
            }
            if (stopped_) {
                return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
            }
            if (cv_.wait_until(lk, deadline) == std::cv_status::timeout) {
                if (auto cached = cache_.get(key)) {
                    return AsyncLookup<Result>{AsyncLookupStatus::Ready, std::move(cached)};
                }
                if (auto negIt = failedUntil_.find(key); negIt != failedUntil_.end()) {
                    if (currentNowMs() < negIt->second) {
                        return AsyncLookup<Result>{AsyncLookupStatus::FailedCooldown, std::nullopt};
                    }
                    failedUntil_.erase(negIt);
                }
                return AsyncLookup<Result>{AsyncLookupStatus::Pending, std::nullopt};
            }
        }
    }

    /// 桌面宿主 stop 之后，同进程预览仍需重新拉起后台线程。
    void ensureRunning() {
        // A concurrent shutdown must finish joining the old worker before we can
        // clear stopped_. Never block a rendering thread on an in-progress decode.
        std::unique_lock lifecycle(lifecycleMu_, std::try_to_lock);
        if (!lifecycle) return;
        std::lock_guard lk(mu_);
        stopped_ = false;
        ensureWorkerStartedLocked();
    }

    /// 仅非阻塞读取缓存，不触发后台任务。
    std::optional<Result> peek(const Key& key) {
        std::lock_guard lk(mu_);
        return cache_.get(key);
    }

    /// 显式失效指定键（包括正向缓存与负向冷却记录）。
    void invalidate(const Key& key) {
        std::lock_guard lk(mu_);
        cache_.erase(key);
        failedUntil_.erase(key);
    }

    /// 清空全部缓存与负向冷却记录（不中断正在运行的工作线程）。
    void clearCache() {
        std::lock_guard lk(mu_);
        cache_.clear();
        failedUntil_.clear();
    }

    /// 更新就绪通知回调（例如窗口句柄重建时切换）。
    void setReadyCallback(ReadyCallback cb) {
        std::lock_guard lk(mu_);
        onReady_ = std::move(cb);
    }

    AsyncLoaderStats stats() const {
        std::lock_guard lk(mu_);
        return AsyncLoaderStats{
            cache_.hits(),
            cache_.misses(),
            jobsEnqueued_,
            jobsCompleted_,
            jobsFailed_,
            jobsDropped_,
            cache_.size(),
            cache_.totalBytes(),
            failedUntil_.size(),
            inFlight_.size(),
        };
    }

    /// 停止并 join 后台线程（幂等，可重复调用；调用后可安全析构）。
    void shutdown() noexcept {
        stopWorker(false);
    }

    /// 重置停止状态以支持跨生命周期重启（例如 dotisle_desktop_run 多轮启停）。
    void restart() {
        stopWorker(true);
    }

private:
    void stopWorker(bool restartAfterJoin) noexcept {
        std::lock_guard lifecycle(lifecycleMu_);
        std::thread workerToJoin;
        {
            std::lock_guard lk(mu_);
            stopped_ = true;
            queue_.clear();
            inFlight_.clear();
            cache_.clear();
            failedUntil_.clear();
            workerToJoin = std::move(worker_);
        }
        cv_.notify_all();
        if (workerToJoin.joinable()) workerToJoin.join();
        if (restartAfterJoin) {
            std::lock_guard lk(mu_);
            stopped_ = false;
        }
    }

    static std::uint64_t steadyNowMs() noexcept {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
    }

    std::uint64_t currentNowMs() const noexcept {
        if (clock_) {
            try {
                return clock_();
            } catch (...) {}
        }
        return steadyNowMs();
    }

    void ensureWorkerStartedLocked() {
        if (!worker_.joinable() && !stopped_) {
            worker_ = std::thread([this]() { workerLoop(); });
        }
    }

    void workerLoop() {
        if (onThreadStart_) {
            try {
                onThreadStart_();
            } catch (...) {}
        }
        for (;;) {
            Key key{};
            LoadFn loadCopy;
            ValidateFn validateCopy;
            SizeFn sizeCopy;
            {
                std::unique_lock lk(mu_);
                cv_.wait(lk, [this]() { return stopped_ || !queue_.empty(); });
                if (stopped_) break;
                key = std::move(queue_.front());
                queue_.pop_front();
                loadCopy = loader_;
                validateCopy = validator_;
                sizeCopy = sizer_;
            }

            std::optional<Result> loaded;
            bool ok = false;
            std::size_t itemBytes = 0;
            try {
                if (loadCopy) {
                    loaded = loadCopy(key);
                    if (loaded.has_value() && (!validateCopy || validateCopy(*loaded))) {
                        itemBytes = sizeCopy ? sizeCopy(*loaded) : 0u;
                        // An uncacheable result must not trigger an endless ready/reload loop.
                        ok = cfg_.maxCacheBytes == 0 || itemBytes <= cfg_.maxCacheBytes;
                    }
                }
            } catch (...) {
                loaded.reset();
                ok = false;
            }

            ReadyCallback notifyCb;
            {
                std::lock_guard lk(mu_);
                inFlight_.erase(key);
                if (stopped_) break;
                if (ok && loaded.has_value()) {
                    failedUntil_.erase(key);
                    cache_.put(key, std::move(*loaded), itemBytes);
                    ++jobsCompleted_;
                    notifyCb = onReady_;
                } else {
                    if (cfg_.failureCooldownMs > 0) {
                        if (failedUntil_.size() >= cfg_.maxNegativeEntries) {
                            failedUntil_.clear();
                        }
                        failedUntil_[key] = currentNowMs() + cfg_.failureCooldownMs;
                    } else {
                        failedUntil_.erase(key);
                    }
                    ++jobsFailed_;
                }
            }

            cv_.notify_all();
            if (notifyCb) {
                try {
                    notifyCb(key);
                } catch (...) {}
            }
        }
        if (onThreadExit_) {
            try {
                onThreadExit_();
            } catch (...) {}
        }
    }

    AsyncLoaderConfig cfg_;
    std::mutex lifecycleMu_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    BoundedLruCache<Key, Result, Hash, Equal> cache_;
    std::unordered_map<Key, std::uint64_t, Hash, Equal> failedUntil_;
    std::unordered_set<Key, Hash, Equal> inFlight_;
    std::deque<Key> queue_;
    LoadFn loader_;
    ValidateFn validator_;
    SizeFn sizer_;
    ReadyCallback onReady_;
    ThreadInitFn onThreadStart_;
    ThreadCleanupFn onThreadExit_;
    ClockFn clock_;
    std::thread worker_;
    bool stopped_ = false;
    std::uint64_t jobsEnqueued_ = 0;
    std::uint64_t jobsCompleted_ = 0;
    std::uint64_t jobsFailed_ = 0;
    std::uint64_t jobsDropped_ = 0;
};

/// 相册请求键（按文件夹路径、目标渲染尺寸与分钟槽位唯一标识）。
struct PhotoRequestKey {
    std::wstring folder;
    std::uint32_t targetW = 0;
    std::uint32_t targetH = 0;
    std::uint64_t minuteBucket = 0;

    bool operator==(const PhotoRequestKey&) const noexcept = default;
};

struct PhotoRequestKeyHash {
    std::size_t operator()(const PhotoRequestKey& k) const noexcept {
        std::size_t h = std::hash<std::wstring>{}(k.folder);
        auto mix = [&](std::uint64_t v) noexcept {
            h ^= static_cast<std::size_t>(v) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        };
        mix(k.targetW);
        mix(k.targetH);
        mix(k.minuteBucket);
        return h;
    }
};

/// 支持的图片扩展名判断（纯 C++23，不依赖 locale）。
inline bool isSupportedPhotoExtension(std::wstring_view ext) noexcept {
    if (ext.size() < 4 || ext.size() > 5 || ext[0] != L'.') return false;
    wchar_t lower[6]{};
    for (std::size_t i = 0; i < ext.size(); ++i) {
        const auto ch = static_cast<std::uint32_t>(ext[i]);
        lower[i] = (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch + (L'a' - L'A')) : ext[i];
    }
    const std::wstring_view sv(lower, ext.size());
    return sv == L".jpg" || sv == L".jpeg" || sv == L".png" || sv == L".bmp";
}

/// 纯 C++23 相册目录列表缓存（带 TTL 与容量上限，供后台工作线程复用目录扫描结果）。
class PhotoFolderCatalogCache {
public:
    explicit PhotoFolderCatalogCache(std::size_t maxFolders = 16, std::uint64_t ttlMs = 60'000ULL) noexcept
        : maxFolders_(maxFolders == 0 ? 1 : maxFolders), ttlMs_(ttlMs) {}

    struct Entry {
        std::vector<std::wstring> files;
        std::uint64_t expiresAtMs = 0;
    };

    std::optional<std::vector<std::wstring>> getValid(const std::wstring& folder, std::uint64_t nowMs) const {
        auto it = entries_.find(folder);
        if (it == entries_.end() || nowMs >= it->second.expiresAtMs) {
            return std::nullopt;
        }
        return it->second.files;
    }

    void put(const std::wstring& folder, std::vector<std::wstring> files, std::uint64_t nowMs) {
        if (entries_.size() >= maxFolders_ && entries_.find(folder) == entries_.end()) {
            entries_.clear();
        }
        entries_[folder] = Entry{std::move(files), nowMs + ttlMs_};
    }

    void erase(const std::wstring& folder) { entries_.erase(folder); }
    void clear() noexcept { entries_.clear(); }
    std::size_t size() const noexcept { return entries_.size(); }

private:
    std::size_t maxFolders_;
    std::uint64_t ttlMs_;
    std::unordered_map<std::wstring, Entry> entries_;
};

} // namespace island::async_cache
