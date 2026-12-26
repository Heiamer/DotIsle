#pragma once

#include "async_asset_cache.h"

#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace island::photo_cache {

inline constexpr std::uint64_t kDefaultValidationTtlMs = 10'000ULL;
inline constexpr std::size_t kDefaultBitmapCacheEntries = 8u;
inline constexpr std::size_t kDefaultLastGoodEntries = 16u;

/// 渲染线程零磁盘 stat 的后台相册源文件校验调度器（10s TTL + in-flight 去重）。
/// - 渲染线程仅做 O(1) 内存时间戳查询，绝不调用 std::filesystem::exists/file_size/last_write_time；
/// - 超过 TTL 后最多派发一次后台校验，校验完成后记录最新验证时间或失效缓存。
class PhotoValidationTracker {
public:
    explicit PhotoValidationTracker(std::uint64_t ttlMs = kDefaultValidationTtlMs,
                                    std::size_t maxEntries = 64u) noexcept
        : ttlMs_(ttlMs == 0 ? 1ULL : ttlMs),
          maxEntries_(maxEntries == 0 ? 1u : maxEntries) {}

    /// 渲染线程调用：若该 key 超过 TTL 且当前无进行中的后台校验，则返回 true 并标记 in-flight。
    bool tryBeginValidation(const island::async_cache::PhotoRequestKey& key, std::uint64_t nowMs) {
        std::lock_guard lk(mu_);
        if (inFlight_.find(key) != inFlight_.end()) {
            return false;
        }
        if (auto it = lastValidatedMs_.find(key); it != lastValidatedMs_.end()) {
            if (nowMs >= it->second && (nowMs - it->second) < ttlMs_) {
                return false;
            }
        }
        inFlight_.insert(key);
        return true;
    }

    /// 后台校验完成时调用：stillCurrent=true 记录最新校验时间；false 清除校验记录以便下次加载后重新计时。
    void finishValidation(const island::async_cache::PhotoRequestKey& key,
                          bool stillCurrent,
                          std::uint64_t nowMs) {
        std::lock_guard lk(mu_);
        inFlight_.erase(key);
        if (stillCurrent) {
            if (lastValidatedMs_.size() >= maxEntries_ &&
                lastValidatedMs_.find(key) == lastValidatedMs_.end()) {
                lastValidatedMs_.clear();
            }
            lastValidatedMs_[key] = nowMs;
        } else {
            lastValidatedMs_.erase(key);
        }
    }

    /// 新解码帧写入缓存时标记为已新鲜校验，避免刚解码完立刻重复触发后台 stat。
    void markFresh(const island::async_cache::PhotoRequestKey& key, std::uint64_t nowMs) {
        std::lock_guard lk(mu_);
        if (lastValidatedMs_.size() >= maxEntries_ &&
            lastValidatedMs_.find(key) == lastValidatedMs_.end()) {
            lastValidatedMs_.clear();
        }
        lastValidatedMs_[key] = nowMs;
    }

    void invalidate(const island::async_cache::PhotoRequestKey& key) {
        std::lock_guard lk(mu_);
        inFlight_.erase(key);
        lastValidatedMs_.erase(key);
    }

    void clear() {
        std::lock_guard lk(mu_);
        inFlight_.clear();
        lastValidatedMs_.clear();
    }

private:
    std::uint64_t ttlMs_;
    std::size_t maxEntries_;
    mutable std::mutex mu_;
    std::unordered_map<island::async_cache::PhotoRequestKey,
                       std::uint64_t,
                       island::async_cache::PhotoRequestKeyHash>
        lastValidatedMs_;
    std::unordered_set<island::async_cache::PhotoRequestKey,
                       island::async_cache::PhotoRequestKeyHash>
        inFlight_;
};

/// 相册平滑过渡缓存：按文件夹保存最近一次成功渲染的解码帧，在分钟槽切换或后台重新解码期间
/// 供实况渲染路径无阻塞沿用上一帧，避免同步等待 800ms 或闪烁回退为“相册待配置”。
class PhotoLastGoodFrameCache {
public:
    explicit PhotoLastGoodFrameCache(std::size_t maxFolders = kDefaultLastGoodEntries) noexcept
        : maxFolders_(maxFolders == 0 ? 1u : maxFolders) {}

    void put(const std::wstring& folder, island::async_cache::DecodedPhotoFrame frame) {
        if (folder.empty() || !frame.valid()) return;
        std::lock_guard lk(mu_);
        if (frames_.size() >= maxFolders_ && frames_.find(folder) == frames_.end()) {
            frames_.clear();
        }
        frames_[folder] = std::move(frame);
    }

    std::optional<island::async_cache::DecodedPhotoFrame> get(const std::wstring& folder) const {
        if (folder.empty()) return std::nullopt;
        std::lock_guard lk(mu_);
        auto it = frames_.find(folder);
        if (it == frames_.end() || !it->second.valid()) return std::nullopt;
        return it->second;
    }

    void erase(const std::wstring& folder) {
        if (folder.empty()) return;
        std::lock_guard lk(mu_);
        frames_.erase(folder);
    }

    void clear() {
        std::lock_guard lk(mu_);
        frames_.clear();
    }

private:
    std::size_t maxFolders_;
    mutable std::mutex mu_;
    std::unordered_map<std::wstring, island::async_cache::DecodedPhotoFrame> frames_;
};

/// D2D 位图缓存键：按 (sourcePath, sourceSize, sourceMtime, deviceEpoch) 唯一标识上传后的 GPU 位图。
struct PhotoBitmapCacheKey {
    std::wstring sourcePath;
    std::uint64_t sourceSize = 0;
    std::uint64_t sourceMtime = 0;
    std::uint64_t deviceEpoch = 0;

    bool operator==(const PhotoBitmapCacheKey&) const noexcept = default;
};

struct PhotoBitmapCacheKeyHash {
    std::size_t operator()(const PhotoBitmapCacheKey& k) const noexcept {
        std::size_t h = std::hash<std::wstring>{}(k.sourcePath);
        auto mix = [&](std::uint64_t v) noexcept {
            h ^= static_cast<std::size_t>(v) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        };
        mix(k.sourceSize);
        mix(k.sourceMtime);
        mix(k.deviceEpoch);
        return h;
    }
};

/// 渲染线程专用的有界 LRU D2D 位图缓存（跨平台模板，可在 Linux 单测中用整数/句柄验证）。
template <typename BitmapHandle>
class PhotoBitmapCache {
public:
    explicit PhotoBitmapCache(std::size_t maxEntries = kDefaultBitmapCacheEntries) noexcept
        : maxEntries_(maxEntries == 0 ? 1u : maxEntries) {}

    BitmapHandle* find(const PhotoBitmapCacheKey& key) {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return nullptr;
        }
        entries_.splice(entries_.begin(), entries_, it->second);
        ++hits_;
        return &it->second->handle;
    }

    void put(const PhotoBitmapCacheKey& key, BitmapHandle handle) {
        if (auto it = index_.find(key); it != index_.end()) {
            it->second->handle = std::move(handle);
            entries_.splice(entries_.begin(), entries_, it->second);
            return;
        }
        entries_.push_front(Entry{key, std::move(handle)});
        index_.emplace(entries_.front().key, entries_.begin());
        while (entries_.size() > maxEntries_) {
            const auto& victim = entries_.back();
            index_.erase(victim.key);
            entries_.pop_back();
            ++evictions_;
        }
    }

    /// 设备丢失或 RenderTarget 重建时清理所有旧 deviceEpoch 条目。
    void onDeviceReset(std::uint64_t newEpoch) noexcept {
        if (newEpoch != currentEpoch_) {
            clear();
            currentEpoch_ = newEpoch;
        }
    }

    void clear() noexcept {
        index_.clear();
        entries_.clear();
    }

    std::size_t size() const noexcept { return entries_.size(); }
    std::uint64_t hits() const noexcept { return hits_; }
    std::uint64_t misses() const noexcept { return misses_; }
    std::uint64_t evictions() const noexcept { return evictions_; }

private:
    struct Entry {
        PhotoBitmapCacheKey key;
        BitmapHandle handle;
    };

    std::size_t maxEntries_;
    std::uint64_t currentEpoch_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
    std::list<Entry> entries_;
    std::unordered_map<PhotoBitmapCacheKey, typename std::list<Entry>::iterator, PhotoBitmapCacheKeyHash> index_;
};

} // namespace island::photo_cache
