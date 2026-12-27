#pragma once

// 纯 C++23 默认音频输出设备切换核心（零 Win32/COM 依赖，供 Linux ASan/UBSan 单测与 Windows 适配层复用）：
// - 严格校验设备端点 ID，拒绝空值、超长值、控制字符与非法首尾空白；
// - 查询与切换均通过注入适配器直连真实后端，严禁硬编码假设备列表或静默吞错假成功。

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::audio_output {

inline constexpr size_t kMaxAudioDeviceIdChars = 512;

struct AudioOutputDevice {
    std::string id;
    std::string name;
    std::string formFactor = "unknown";  // "headphones" | "headset" | "speakers" | "line" | "spdif" | "hdmi" | "unknown"
    bool isDefaultConsole = false;
    bool isDefaultMultimedia = false;
    bool isDefaultCommunications = false;
    bool isDefault = false;

    bool operator==(const AudioOutputDevice&) const noexcept = default;
};

struct AudioOutputListResult {
    bool ok = false;
    std::string defaultDeviceId;
    std::vector<AudioOutputDevice> devices;
    std::string errorCode;
    int32_t hresult = 0;
    std::string messageZh;
};

struct AudioOutputSwitchResult {
    bool ok = false;
    std::string deviceId;
    std::string deviceName;
    std::string policyInterface = "none";  // "IPolicyConfig" | "IPolicyConfigVista" | "none"
    std::string errorCode;
    int32_t hresult = 0;
    std::string messageZh;
};

[[nodiscard]] inline bool validateAudioDeviceId(
    std::string_view deviceId,
    std::string* errorCodeOut = nullptr,
    std::string* messageZhOut = nullptr) {
    if (deviceId.empty()) {
        if (errorCodeOut) *errorCodeOut = "EMPTY_DEVICE_ID";
        if (messageZhOut) *messageZhOut = "音频输出设备 ID 不能为空";
        return false;
    }
    if (deviceId.size() > kMaxAudioDeviceIdChars) {
        if (errorCodeOut) *errorCodeOut = "INVALID_DEVICE_ID";
        if (messageZhOut) *messageZhOut = "音频输出设备 ID 长度超限";
        return false;
    }
    if (deviceId.front() == ' ' || deviceId.back() == ' ') {
        if (errorCodeOut) *errorCodeOut = "INVALID_DEVICE_ID";
        if (messageZhOut) *messageZhOut = "音频输出设备 ID 包含非法首尾空白";
        return false;
    }
    for (unsigned char ch : deviceId) {
        if (ch < 0x20u || ch == 0x7Fu) {
            if (errorCodeOut) *errorCodeOut = "INVALID_DEVICE_ID";
            if (messageZhOut) *messageZhOut = "音频输出设备 ID 包含非法控制字符";
            return false;
        }
    }
    return true;
}

struct AudioOutputBackendAdapter {
    std::function<AudioOutputListResult()> enumerateRenderDevices;
    std::function<AudioOutputSwitchResult(std::string_view deviceId)> applyDefaultEndpoint;
};

class AudioOutputDispatcher {
public:
    explicit AudioOutputDispatcher(AudioOutputBackendAdapter adapter)
        : adapter_(std::move(adapter)) {}

    [[nodiscard]] AudioOutputListResult listDevices() const {
        if (!adapter_.enumerateRenderDevices) {
            AudioOutputListResult res{};
            res.ok = false;
            res.errorCode = "BACKEND_UNAVAILABLE";
            res.messageZh = "音频输出设备枚举后端不可用";
            return res;
        }
        AudioOutputListResult res = adapter_.enumerateRenderDevices();
        if (!res.ok) {
            res.devices.clear();
            res.defaultDeviceId.clear();
            if (res.errorCode.empty()) res.errorCode = "ENUM_FAILED";
            if (res.messageZh.empty()) res.messageZh = "枚举音频输出设备失败";
            return res;
        }
        res.defaultDeviceId.clear();
        for (auto& d : res.devices) {
            d.isDefault = d.isDefaultConsole || d.isDefaultMultimedia;
            if (res.defaultDeviceId.empty() && d.isDefaultConsole) {
                res.defaultDeviceId = d.id;
            }
        }
        if (res.defaultDeviceId.empty()) {
            for (const auto& d : res.devices) {
                if (d.isDefaultMultimedia) {
                    res.defaultDeviceId = d.id;
                    break;
                }
            }
        }
        return res;
    }

    [[nodiscard]] AudioOutputSwitchResult setDefaultDevice(std::string_view deviceId) const {
        AudioOutputSwitchResult res{};
        if (!validateAudioDeviceId(deviceId, &res.errorCode, &res.messageZh)) {
            res.ok = false;
            return res;
        }
        if (!adapter_.enumerateRenderDevices || !adapter_.applyDefaultEndpoint) {
            res.ok = false;
            res.deviceId = std::string(deviceId);
            res.errorCode = "BACKEND_UNAVAILABLE";
            res.messageZh = "音频输出设备切换后端不可用";
            return res;
        }

        const auto listed = listDevices();
        if (!listed.ok) {
            res.ok = false;
            res.deviceId = std::string(deviceId);
            res.errorCode = listed.errorCode.empty() ? "ENUM_FAILED" : listed.errorCode;
            res.hresult = listed.hresult;
            res.messageZh = listed.messageZh.empty() ? "无法校验目标音频输出设备" : listed.messageZh;
            return res;
        }

        const AudioOutputDevice* matched = nullptr;
        for (const auto& d : listed.devices) {
            if (d.id == deviceId) {
                matched = &d;
                break;
            }
        }
        if (!matched) {
            res.ok = false;
            res.deviceId = std::string(deviceId);
            res.errorCode = "DEVICE_NOT_FOUND";
            res.messageZh = "未找到指定的活跃音频输出设备";
            return res;
        }

        res = adapter_.applyDefaultEndpoint(deviceId);
        res.deviceId = matched->id;
        if (res.deviceName.empty()) {
            res.deviceName = matched->name;
        }
        if (!res.ok) {
            if (res.errorCode.empty()) res.errorCode = "SET_DEFAULT_FAILED";
            if (res.messageZh.empty()) res.messageZh = "切换默认音频输出设备失败";
        } else if (res.messageZh.empty()) {
            res.messageZh = "已切换默认音频输出设备：" + (res.deviceName.empty() ? res.deviceId : res.deviceName);
        }
        return res;
    }

private:
    AudioOutputBackendAdapter adapter_;
};

enum class AudioEndpointChangeKind : uint8_t {
    DefaultRenderDeviceChanged = 0,
    DeviceStateChanged = 1,
    DeviceAdded = 2,
    DeviceRemoved = 3,
    ManualReset = 4,
};

// 判定 CoreAudio OnDefaultDeviceChanged 回调是否应使音频输出缓存失效：
// CoreAudio EDataFlow: eRender = 0, eCapture = 1, eAll = 2。
// 仅放行渲染输出（eRender）与全部流向（eAll），忽略麦克风采集（eCapture）变更噪音。
[[nodiscard]] inline bool shouldInvalidateAudioOutputCacheForDefaultChange(int dataFlow) noexcept {
    return dataFlow == 0 || dataFlow == 2;
}

// 纯 C++23 音频输出快照缓存（线程安全世代号 + 外部默认设备变更自动失效）：
// - 外部 CoreAudio 回调通过 invalidate() 原子置位 dirty 并递增世代号；
// - 读取端在失效或未命中时自动重新枚举，并在并发失效发生时避免 ABA 错清 dirty。
class AudioOutputSnapshotCache {
public:
    void invalidate(AudioEndpointChangeKind reason = AudioEndpointChangeKind::DefaultRenderDeviceChanged) noexcept {
        dirty_.store(true, std::memory_order_release);
        lastReason_.store(static_cast<uint8_t>(reason), std::memory_order_relaxed);
        invalidationCount_.fetch_add(1, std::memory_order_acq_rel);
    }

    [[nodiscard]] bool isDirty() const noexcept {
        return dirty_.load(std::memory_order_acquire);
    }

    [[nodiscard]] uint64_t invalidationCount() const noexcept {
        return invalidationCount_.load(std::memory_order_acquire);
    }

    [[nodiscard]] AudioEndpointChangeKind lastInvalidationReason() const noexcept {
        return static_cast<AudioEndpointChangeKind>(lastReason_.load(std::memory_order_relaxed));
    }

    void storeSnapshot(AudioOutputListResult snapshot) {
        const uint64_t genBefore = invalidationCount_.load(std::memory_order_acquire);
        cached_ = std::move(snapshot);
        hasCache_ = true;
        if (invalidationCount_.load(std::memory_order_acquire) == genBefore) {
            dirty_.store(false, std::memory_order_release);
        }
    }

    [[nodiscard]] bool hasValidCache() const noexcept {
        return hasCache_ && !isDirty();
    }

    [[nodiscard]] const AudioOutputListResult* cached() const noexcept {
        return hasValidCache() ? &cached_ : nullptr;
    }

    [[nodiscard]] AudioOutputListResult getOrRefresh(const AudioOutputDispatcher& dispatcher) {
        if (hasValidCache()) {
            return cached_;
        }
        const uint64_t genBefore = invalidationCount_.load(std::memory_order_acquire);
        AudioOutputListResult fresh = dispatcher.listDevices();
        if (fresh.ok) {
            cached_ = fresh;
            hasCache_ = true;
            if (invalidationCount_.load(std::memory_order_acquire) == genBefore) {
                dirty_.store(false, std::memory_order_release);
            }
        } else {
            hasCache_ = false;
            cached_ = {};
        }
        return fresh;
    }

    void clear() noexcept {
        hasCache_ = false;
        cached_ = {};
        invalidate(AudioEndpointChangeKind::ManualReset);
    }

private:
    std::atomic<bool> dirty_{true};
    std::atomic<uint64_t> invalidationCount_{0};
    std::atomic<uint8_t> lastReason_{static_cast<uint8_t>(AudioEndpointChangeKind::ManualReset)};
    bool hasCache_ = false;
    AudioOutputListResult cached_{};
};

}  // namespace island::audio_output
