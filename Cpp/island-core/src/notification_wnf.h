#pragma once

#include <cstdint>

namespace island {

inline constexpr uint64_t kDefaultWnfReconcileIntervalMs = 15000;

struct WnfStampSample {
  bool available = false;
  uint32_t changeStamp = 0;
};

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
// 4. WNF 不可用或查询失败时诚实降级为常规轮询，绝不伪造状态戳或静默丢弃通知。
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
