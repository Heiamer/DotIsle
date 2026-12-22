#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>

namespace island {

struct ToastIdentityKey {
  uint32_t notificationId = 0;
  int64_t creationTimeTicks = 0;

  constexpr bool operator==(const ToastIdentityKey &) const noexcept = default;
  constexpr auto operator<=>(const ToastIdentityKey &) const noexcept = default;
};

struct ToastIdentityKeyHash {
  size_t operator()(const ToastIdentityKey &key) const noexcept {
    const uint64_t h1 = std::hash<uint32_t>{}(key.notificationId);
    const uint64_t h2 = std::hash<int64_t>{}(key.creationTimeTicks);
    return static_cast<size_t>(
        h1 ^ (h2 + 0x9E3779B97F4A7C15ULL + (h1 << 6) + (h1 >> 2)));
  }
};

struct CachedAppIdentity {
  std::wstring aumid;
  std::wstring displayName;

  bool operator==(const CachedAppIdentity &) const = default;
};

// DotIsle 原生 Windows Toast (Id, CreationTime) -> AppIdentity 有界 LRU
// 缓存（纯 C++23，零 Win32/WinRT 依赖）：
// 1. 以 (notificationId, creationTimeTicks) 复合键缓存 AUMID 与显示名，防止同
// Id 复用产生串味；
// 2. 拒绝空 AUMID 写入，避免无效/异常 AppInfo 污染缓存；
// 3. 严格有界容量并在超限时按 LRU 淘汰，且支持每次完整枚举后按当前活跃 Toast
// 集合裁剪陈旧项。
class ToastAppIdentityCache {
public:
  static constexpr size_t kDefaultMaxEntries = 256;

  explicit ToastAppIdentityCache(size_t maxEntries = kDefaultMaxEntries)
      : maxEntries_(maxEntries == 0 ? 1 : maxEntries) {}

  [[nodiscard]] const CachedAppIdentity *find(const ToastIdentityKey &key) {
    auto it = index_.find(key);
    if (it == index_.end()) {
      return nullptr;
    }
    if (it->second != entries_.begin()) {
      entries_.splice(entries_.begin(), entries_, it->second);
    }
    return &it->second->second;
  }

  bool put(const ToastIdentityKey &key, std::wstring aumid,
           std::wstring displayName) {
    if (aumid.empty()) {
      return false;
    }

    auto it = index_.find(key);
    if (it != index_.end()) {
      it->second->second.aumid = std::move(aumid);
      it->second->second.displayName = std::move(displayName);
      if (it->second != entries_.begin()) {
        entries_.splice(entries_.begin(), entries_, it->second);
      }
      return true;
    }

    while (index_.size() >= maxEntries_ && !entries_.empty()) {
      const ToastIdentityKey &evictKey = entries_.back().first;
      index_.erase(evictKey);
      entries_.pop_back();
    }

    entries_.emplace_front(
        key, CachedAppIdentity{std::move(aumid), std::move(displayName)});
    index_.emplace(key, entries_.begin());
    return true;
  }

  template <typename ActiveSet>
  size_t pruneToActive(const ActiveSet &activeKeys) {
    size_t removed = 0;
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (!activeKeys.contains(it->first)) {
        index_.erase(it->first);
        it = entries_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }

  void clear() noexcept {
    index_.clear();
    entries_.clear();
  }

  [[nodiscard]] size_t size() const noexcept { return index_.size(); }
  [[nodiscard]] size_t capacity() const noexcept { return maxEntries_; }
  [[nodiscard]] bool empty() const noexcept { return index_.empty(); }

private:
  using EntryList = std::list<std::pair<ToastIdentityKey, CachedAppIdentity>>;

  size_t maxEntries_ = kDefaultMaxEntries;
  EntryList entries_;
  std::unordered_map<ToastIdentityKey, EntryList::iterator,
                     ToastIdentityKeyHash>
      index_;
};

} // namespace island
