#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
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

// DotIsle 原生 Windows Toast AUMID -> DisplayName 有界 LRU + TTL 缓存（纯
// C++23，零 Win32/WinRT 依赖）：
// 1. 以 AppUserModelId（AUMID）为键缓存应用显示名，同应用在同轮多条通知或跨轮新
//    通知到达时可直接命中，避免反复跨进程调用
//    info.DisplayInfo().DisplayName()；
// 2. 拒绝空 AUMID 或空 DisplayName 写入，避免无效/异常 AppInfo 污染缓存；
// 3. 严格有界容量（默认 256）按 LRU 淘汰，并带 TTL（默认 5 分钟）防应用改名后
//    长期陈旧。
class AppDisplayNameCache {
public:
  static constexpr size_t kDefaultMaxEntries = 256;
  static constexpr uint64_t kDefaultTtlMs = 300000;

  explicit AppDisplayNameCache(size_t maxEntries = kDefaultMaxEntries,
                               uint64_t ttlMs = kDefaultTtlMs)
      : maxEntries_(maxEntries == 0 ? 1 : maxEntries), ttlMs_(ttlMs) {}

  [[nodiscard]] const std::wstring *find(const std::wstring &aumid,
                                         uint64_t nowMs) {
    auto it = index_.find(aumid);
    if (it == index_.end()) {
      return nullptr;
    }
    const uint64_t cachedAt = it->second->second.cachedAtMs;
    if (ttlMs_ > 0 && (nowMs < cachedAt || (nowMs - cachedAt) >= ttlMs_)) {
      entries_.erase(it->second);
      index_.erase(it);
      return nullptr;
    }
    if (it->second != entries_.begin()) {
      entries_.splice(entries_.begin(), entries_, it->second);
    }
    return &it->second->second.displayName;
  }

  bool put(std::wstring aumid, std::wstring displayName, uint64_t nowMs) {
    if (aumid.empty() || displayName.empty()) {
      return false;
    }

    auto it = index_.find(aumid);
    if (it != index_.end()) {
      it->second->second.displayName = std::move(displayName);
      it->second->second.cachedAtMs = nowMs;
      if (it->second != entries_.begin()) {
        entries_.splice(entries_.begin(), entries_, it->second);
      }
      return true;
    }

    while (index_.size() >= maxEntries_ && !entries_.empty()) {
      const std::wstring &evictKey = entries_.back().first;
      index_.erase(evictKey);
      entries_.pop_back();
    }

    entries_.emplace_front(std::move(aumid),
                           CachedEntry{std::move(displayName), nowMs});
    index_.emplace(entries_.front().first, entries_.begin());
    return true;
  }

  void clear() noexcept {
    index_.clear();
    entries_.clear();
  }

  [[nodiscard]] size_t size() const noexcept { return index_.size(); }
  [[nodiscard]] size_t capacity() const noexcept { return maxEntries_; }
  [[nodiscard]] uint64_t ttlMs() const noexcept { return ttlMs_; }
  [[nodiscard]] bool empty() const noexcept { return index_.empty(); }

private:
  struct CachedEntry {
    std::wstring displayName;
    uint64_t cachedAtMs = 0;
  };

  using EntryList = std::list<std::pair<std::wstring, CachedEntry>>;

  size_t maxEntries_ = kDefaultMaxEntries;
  uint64_t ttlMs_ = kDefaultTtlMs;
  EntryList entries_;
  std::unordered_map<std::wstring, EntryList::iterator> index_;
};

template <typename FetchDisplayNameFn>
[[nodiscard]] inline std::wstring
resolveAppDisplayName(AppDisplayNameCache &cache, const std::wstring &aumid,
                      uint64_t nowMs, FetchDisplayNameFn &&fetchDisplayName) {
  if (aumid.empty()) {
    return {};
  }
  if (const auto *cached = cache.find(aumid, nowMs)) {
    return *cached;
  }
  std::wstring label = fetchDisplayName();
  if (!label.empty()) {
    cache.put(aumid, label, nowMs);
  }
  return label;
}

inline constexpr size_t kMaxNotificationQueueSize = 8;

enum class NotificationFallbackMode {
  WpnDb,
  Denied,
  Unavailable,
};

// 诚实构建降级通道状态文案：仅在 shellHookReady == true 时才宣称已启用任务栏监听，
// 失败时明确汇报失败状态与 Win32 错误码。
[[nodiscard]] inline std::wstring buildNotificationStatusMessage(
    NotificationFallbackMode mode,
    bool shellHookReady,
    uint32_t shellHookErrorCode) {
  auto formatErr = [shellHookErrorCode]() -> std::wstring {
    if (shellHookErrorCode == 0) return L"";
    return L"（错误码 " + std::to_wstring(shellHookErrorCode) + L"）";
  };
  switch (mode) {
    case NotificationFallbackMode::WpnDb:
      if (shellHookReady) {
        return L"便携版已启用本地通知库 + 任务栏实时监听";
      }
      return L"便携版已启用本地通知库（任务栏监听不可用" +
             (shellHookErrorCode ? (L"，错误码 " + std::to_wstring(shellHookErrorCode)) : std::wstring{}) +
             L"）";
    case NotificationFallbackMode::Denied:
      if (shellHookReady) {
        return L"仅启用任务栏消息提醒（Windows 通知未授权）";
      }
      return L"Windows 通知未授权且任务栏监听初始化失败" + formatErr();
    case NotificationFallbackMode::Unavailable:
      if (shellHookReady) {
        return L"便携版已启用任务栏与 IM 监听（系统通知中心需 MSIX 安装）";
      }
      return L"任务栏监听初始化失败" + formatErr() + L"（系统通知中心需 MSIX 安装）";
  }
  return {};
}

enum class NoticeEnqueueOutcome {
  Enqueued,
  EvictedNonOtpForOtp,
  DroppedNormalWhenFull,
  DroppedOtpWhenAllOtp,
};

// 通知队列有界入队策略（纯 C++23）：
// - 队列未满：正常入队；
// - 队列已满且新通知含验证码：淘汰队列中最旧的一条非验证码普通通知，确保验证码不被静默丢弃，同时累计 droppedCount；
// - 队列已满且新通知为普通通知（或队列全为验证码）：丢弃新通知并累计 droppedCount。
template <typename Item, typename IsOtpFn>
inline NoticeEnqueueOutcome enqueueNoticeWithOtpPriority(
    std::deque<Item> &queue,
    Item &&item,
    size_t maxSize,
    uint64_t &droppedCount,
    IsOtpFn &&isOtp) {
  const size_t limit = maxSize == 0 ? 1 : maxSize;
  if (queue.size() < limit) {
    queue.push_back(std::forward<Item>(item));
    return NoticeEnqueueOutcome::Enqueued;
  }
  if (isOtp(item)) {
    for (auto it = queue.begin(); it != queue.end(); ++it) {
      if (!isOtp(*it)) {
        queue.erase(it);
        ++droppedCount;
        queue.push_back(std::forward<Item>(item));
        return NoticeEnqueueOutcome::EvictedNonOtpForOtp;
      }
    }
    ++droppedCount;
    return NoticeEnqueueOutcome::DroppedOtpWhenAllOtp;
  }
  ++droppedCount;
  return NoticeEnqueueOutcome::DroppedNormalWhenFull;
}

} // namespace island
