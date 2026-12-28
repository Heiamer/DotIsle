#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace island::battery_alert {

struct LowBatteryConfig {
    bool enabled = true;
    int hostLowThreshold = 20;
    int hostRecoverThreshold = 25;
    int peripheralLowThreshold = 20;
    int peripheralRecoverThreshold = 25;
    uint64_t debounceMs = 10'000;
    uint64_t cooldownMs = 300'000;

    void clamp() noexcept {
        hostLowThreshold = std::clamp(hostLowThreshold, 5, 50);
        hostRecoverThreshold = std::clamp(hostRecoverThreshold, hostLowThreshold + 3, 95);
        peripheralLowThreshold = std::clamp(peripheralLowThreshold, 5, 50);
        peripheralRecoverThreshold = std::clamp(peripheralRecoverThreshold, peripheralLowThreshold + 3, 95);
        debounceMs = std::clamp<uint64_t>(debounceMs, 0, 120'000);
        cooldownMs = std::clamp<uint64_t>(cooldownMs, 0, 3'600'000);
    }
};

struct BatteryReading {
    std::string deviceId;
    std::string name;
    int percent = -1; // 0..100; <0 表示无效/未知
    bool isHost = false;
    bool charging = false;
};

struct LowBatteryAlert {
    std::string deviceId;
    std::string name;
    int percent = -1;
    int threshold = 20;
    bool isHost = false;
};

// 纯 C++23 带迟滞（hysteresis）+ 防抖（debounce）+ 冷却去重（cooldown）的低电告警状态机。
// 覆盖主机与无线外设：跌破 lowThreshold 且持续达到 debounceMs 后触发并锁存，
// 仅在电量回升 >= recoverThreshold 或开始充电后解除锁存，杜绝边界抖动反复弹窗。
class LowBatteryAlertStateMachine {
public:
    std::vector<LowBatteryAlert> evaluate(const std::vector<BatteryReading>& readings,
                                          uint64_t nowMs,
                                          LowBatteryConfig cfg = {}) {
        std::vector<LowBatteryAlert> alerts;
        cfg.clamp();
        if (!cfg.enabled) {
            return alerts;
        }

        std::unordered_set<std::string> seenIds;
        seenIds.reserve(readings.size());

        for (const auto& r : readings) {
            if (r.deviceId.empty() || r.percent < 0 || r.percent > 100) {
                continue;
            }
            seenIds.insert(r.deviceId);
            auto& st = states_[r.deviceId];
            st.lastSeenMs = nowMs;

            const int lowThresh = r.isHost ? cfg.hostLowThreshold : cfg.peripheralLowThreshold;
            const int recoverThresh = r.isHost ? cfg.hostRecoverThreshold : cfg.peripheralRecoverThreshold;

            if (r.charging) {
                st.belowSinceMs.reset();
                st.latched = false;
                continue;
            }

            if (st.latched) {
                if (r.percent >= recoverThresh) {
                    st.latched = false;
                    st.belowSinceMs.reset();
                }
                continue;
            }

            if (r.percent <= lowThresh) {
                if (!st.belowSinceMs.has_value()) {
                    st.belowSinceMs = nowMs;
                }
                const uint64_t belowElapsed =
                    (nowMs >= *st.belowSinceMs) ? (nowMs - *st.belowSinceMs) : 0ULL;
                const bool debounceSatisfied = (belowElapsed >= cfg.debounceMs);
                const bool cooldownSatisfied =
                    (!st.hasAlerted) ||
                    (nowMs >= st.lastAlertMs && (nowMs - st.lastAlertMs) >= cfg.cooldownMs);

                if (debounceSatisfied && cooldownSatisfied) {
                    st.latched = true;
                    st.hasAlerted = true;
                    st.lastAlertMs = nowMs;
                    st.belowSinceMs.reset();
                    alerts.push_back(LowBatteryAlert{
                        .deviceId = r.deviceId,
                        .name = r.name.empty() ? r.deviceId : r.name,
                        .percent = r.percent,
                        .threshold = lowThresh,
                        .isHost = r.isHost,
                    });
                }
            } else {
                // 电量回到低电阈值上方，重置防抖计时，避免偶发单次采样尖峰误报
                st.belowSinceMs.reset();
            }
        }

        // 清理长时间离线的外设状态（保留仍在位或 10 分钟内见过的设备，防止状态表无限增长）
        constexpr uint64_t kStaleDeviceExpiryMs = 600'000ULL;
        for (auto it = states_.begin(); it != states_.end();) {
            if (!seenIds.contains(it->first) &&
                nowMs >= it->second.lastSeenMs &&
                (nowMs - it->second.lastSeenMs) >= kStaleDeviceExpiryMs) {
                it = states_.erase(it);
            } else {
                ++it;
            }
        }

        return alerts;
    }

    bool isLatched(const std::string& deviceId) const noexcept {
        auto it = states_.find(deviceId);
        return it != states_.end() && it->second.latched;
    }

    void reset() noexcept {
        states_.clear();
    }

    size_t trackedDeviceCount() const noexcept {
        return states_.size();
    }

private:
    struct DeviceAlertState {
        bool latched = false;
        bool hasAlerted = false;
        std::optional<uint64_t> belowSinceMs;
        uint64_t lastAlertMs = 0;
        uint64_t lastSeenMs = 0;
    };

    std::unordered_map<std::string, DeviceAlertState> states_;
};

} // namespace island::battery_alert
