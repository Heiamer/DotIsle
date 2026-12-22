#pragma once

#include <cstdint>
#include <vector>

namespace island {

inline constexpr uint64_t kDefaultToastFreshnessWindowMs = 10000;
inline constexpr uint64_t kDefaultWnfReconcileIntervalMs = 8000;
inline constexpr uint64_t kWnfReconcileAgeMarginMs = 2000;
inline constexpr uint64_t kMaxReconcileToastAgeMs = 60000;

inline constexpr int32_t kNtStatusSuccess = 0;
inline constexpr int32_t kNtStatusBufferTooSmall =
    static_cast<int32_t>(0xC0000023u);
inline constexpr uint32_t kMaxWnfBufferBytes = 65536u;

struct WnfStateName {
  uint32_t data[2];
};

inline constexpr WnfStateName kWnfShelNotificationsName{
    {0xA3BC1035u, 0x0D83063Eu}};

struct WnfStampSample {
  bool available = false;
  uint32_t changeStamp = 0;
};

// 通用 WNF 状态戳查询与单次有界动态扩缓冲重试（纯 C++23，零 Win32/WinRT
// 依赖）： 首次使用 256 字节栈缓冲，若返回 STATUS_BUFFER_TOO_SMALL
// 且所需字节数在 (0, kMaxWnfBufferBytes] 内则按需扩容重试一次；其他任何非
// STATUS_SUCCESS 均返回 available = false，调用方诚实降级回常规轮询。
template <typename QueryFn>
[[nodiscard]] inline WnfStampSample queryWnfStampWithRetry(
    QueryFn &&queryFn,
    const WnfStateName &stateName = kWnfShelNotificationsName) {
  uint32_t stamp = 0;
  uint8_t stackBuf[256]{};
  uint32_t bufSize = static_cast<uint32_t>(sizeof(stackBuf));
  int32_t status =
      static_cast<int32_t>(queryFn(&stateName, &stamp, stackBuf, &bufSize));
  if (status == kNtStatusBufferTooSmall && bufSize > 0 &&
      bufSize <= kMaxWnfBufferBytes) {
    std::vector<uint8_t> dynBuf(bufSize);
    status = static_cast<int32_t>(
        queryFn(&stateName, &stamp, dynBuf.data(), &bufSize));
  }
  if (status != kNtStatusSuccess) {
    return {};
  }
  return WnfStampSample{true, stamp};
}

enum class WnfEnumerateReason {
  Skip,
  InitialBaseline,
  StampChanged,
  ReconcileInterval,
  WnfUnavailableFallback,
};

struct WnfGateDecision {
  bool shouldEnumerate = true;
  WnfEnumerateReason reason = WnfEnumerateReason::InitialBaseline;
};

// DotIsle 原生 Windows Toast 通知低开销 WNF 状态戳门控状态机（纯 C++23，零
// Win32/WinRT 依赖）：
// 1. 首次启动、重新启用或访问权限恢复后必须至少执行一次基线枚举；
// 2. WNF changeStamp 未变且未到兜底对账周期时跳过昂贵的 WinRT Toast 枚举；
// 3. changeStamp 发生变化（含 uint32_t 回绕）或到达低频对账窗口时立即触发枚举；
// 4. 默认兜底对账周期（8s）严格小于 10s 新鲜度窗口，且兜底枚举时按距上次成功
//    枚举的真实耗时（含安全余量与上限）动态放宽新鲜度阈值，避免漏报后永久吞掉通知；
// 5. WNF 不可用或查询失败时诚实降级为常规轮询，绝不伪造状态戳或静默丢弃通知。
class WnfNotificationGate {
public:
  explicit constexpr WnfNotificationGate(
      uint64_t reconcileIntervalMs = kDefaultWnfReconcileIntervalMs) noexcept
      : reconcileIntervalMs_(reconcileIntervalMs) {}

  [[nodiscard]] constexpr WnfGateDecision
  evaluate(uint64_t nowMs, const WnfStampSample &sample) const noexcept {
    if (!sample.available) {
      return {true, WnfEnumerateReason::WnfUnavailableFallback};
    }
    if (!hasBaseline_) {
      return {true, WnfEnumerateReason::InitialBaseline};
    }
    if (!hasLastStamp_ || sample.changeStamp != lastStamp_) {
      return {true, WnfEnumerateReason::StampChanged};
    }
    if (reconcileIntervalMs_ == 0 || nowMs < lastEnumerateMs_ ||
        (nowMs - lastEnumerateMs_) >= reconcileIntervalMs_) {
      return {true, WnfEnumerateReason::ReconcileInterval};
    }
    return {false, WnfEnumerateReason::Skip};
  }

  [[nodiscard]] constexpr uint64_t
  effectiveMaxToastAgeMs(uint64_t nowMs, WnfEnumerateReason reason,
                         uint64_t baseFreshnessWindowMs =
                             kDefaultToastFreshnessWindowMs) const noexcept {
    if (reason != WnfEnumerateReason::ReconcileInterval || !hasBaseline_ ||
        nowMs < lastEnumerateMs_) {
      return baseFreshnessWindowMs;
    }
    const uint64_t elapsed = nowMs - lastEnumerateMs_;
    const uint64_t needed =
        (elapsed > kMaxReconcileToastAgeMs - kWnfReconcileAgeMarginMs)
            ? kMaxReconcileToastAgeMs
            : (elapsed + kWnfReconcileAgeMarginMs);
    return needed > baseFreshnessWindowMs ? needed : baseFreshnessWindowMs;
  }

  constexpr void
  recordEnumerationCompleted(uint64_t nowMs,
                             const WnfStampSample &sample) noexcept {
    hasBaseline_ = true;
    lastEnumerateMs_ = nowMs;
    if (sample.available) {
      hasLastStamp_ = true;
      lastStamp_ = sample.changeStamp;
    } else {
      hasLastStamp_ = false;
      lastStamp_ = 0;
    }
  }

  constexpr void reset() noexcept {
    hasBaseline_ = false;
    hasLastStamp_ = false;
    lastStamp_ = 0;
    lastEnumerateMs_ = 0;
  }

  [[nodiscard]] constexpr bool hasBaseline() const noexcept {
    return hasBaseline_;
  }
  [[nodiscard]] constexpr bool hasLastStamp() const noexcept {
    return hasLastStamp_;
  }
  [[nodiscard]] constexpr uint32_t lastStamp() const noexcept {
    return lastStamp_;
  }
  [[nodiscard]] constexpr uint64_t lastEnumerateMs() const noexcept {
    return lastEnumerateMs_;
  }
  [[nodiscard]] constexpr uint64_t reconcileIntervalMs() const noexcept {
    return reconcileIntervalMs_;
  }

private:
  uint64_t reconcileIntervalMs_ = kDefaultWnfReconcileIntervalMs;
  bool hasBaseline_ = false;
  bool hasLastStamp_ = false;
  uint32_t lastStamp_ = 0;
  uint64_t lastEnumerateMs_ = 0;
};

} // namespace island
