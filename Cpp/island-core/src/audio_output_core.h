#pragma once

#include <cctype>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::audio_output {

struct AudioOutputDevice {
    std::string id;
    std::string name;
    bool isDefaultConsole = false;
    bool isDefaultMultimedia = false;
    bool isDefaultCommunications = false;
    bool active = true;
};

struct AudioSwitchResult {
    bool ok = false;
    std::string deviceId;
    std::string deviceName;
    std::string errorCode;
    uint32_t hresult = 0;
    std::string messageZh;
    std::string messageEn;
};

inline bool isValidDeviceId(std::string_view raw) noexcept {
    if (raw.empty() || raw.size() > 512u) return false;
    for (unsigned char c : raw) {
        if (c < 0x20u || c == 0x7Fu) return false;
    }
    return true;
}

inline std::string_view trimAscii(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

struct AudioOutputBackendAdapter {
    std::function<std::vector<AudioOutputDevice>()> listDevices;
    std::function<AudioSwitchResult(const std::string& deviceId)> setDefaultDevice;
    std::function<std::optional<std::string>()> queryCurrentDefaultId;
};

class AudioOutputDispatcher {
public:
    explicit AudioOutputDispatcher(AudioOutputBackendAdapter adapter)
        : adapter_(std::move(adapter)) {}

    std::vector<AudioOutputDevice> listOutputDevices() const {
        if (!adapter_.listDevices) return {};
        return adapter_.listDevices();
    }

    AudioSwitchResult switchDefaultOutput(std::string_view rawDeviceId) const {
        AudioSwitchResult res{};
        const std::string_view trimmed = trimAscii(rawDeviceId);
        if (!isValidDeviceId(trimmed)) {
            res.ok = false;
            res.errorCode = "INVALID_DEVICE_ID";
            res.messageZh = "音频输出设备 ID 无效";
            res.messageEn = "Invalid audio output device ID";
            return res;
        }
        const std::string targetId(trimmed);
        res.deviceId = targetId;

        if (!adapter_.listDevices || !adapter_.setDefaultDevice) {
            res.ok = false;
            res.errorCode = "BACKEND_UNAVAILABLE";
            res.messageZh = "系统音频输出切换后端不可用";
            res.messageEn = "Audio output switching backend unavailable";
            return res;
        }

        const auto devices = adapter_.listDevices();
        const AudioOutputDevice* matched = nullptr;
        for (const auto& d : devices) {
            if (d.id == targetId) {
                matched = &d;
                break;
            }
        }
        if (!matched) {
            res.ok = false;
            res.errorCode = "DEVICE_NOT_FOUND";
            res.messageZh = "未找到目标音频输出设备";
            res.messageEn = "Target audio output device not found";
            return res;
        }
        res.deviceName = matched->name;
        if (!matched->active) {
            res.ok = false;
            res.errorCode = "DEVICE_INACTIVE";
            res.messageZh = "目标音频输出设备未处于可用状态";
            res.messageEn = "Target audio output device is inactive";
            return res;
        }

        auto execRes = adapter_.setDefaultDevice(targetId);
        execRes.deviceId = targetId;
        if (execRes.deviceName.empty()) execRes.deviceName = matched->name;
        if (!execRes.ok) {
            if (execRes.errorCode.empty()) execRes.errorCode = "SWITCH_FAILED";
            if (execRes.messageZh.empty()) execRes.messageZh = "切换默认音频输出设备失败";
            if (execRes.messageEn.empty()) execRes.messageEn = "Failed to switch default audio output device";
            return execRes;
        }

        // 严格二次校验：绝不允许底层报告成功但默认输出实际未切换的静默假成功
        if (adapter_.queryCurrentDefaultId) {
            auto observed = adapter_.queryCurrentDefaultId();
            if (!observed.has_value() || *observed != targetId) {
                execRes.ok = false;
                execRes.errorCode = "STATE_VERIFICATION_FAILED";
                execRes.messageZh = "默认音频输出设备切换未生效，请检查系统音频策略";
                execRes.messageEn = "Default audio output device verification failed";
                return execRes;
            }
        }

        if (execRes.messageZh.empty()) {
            execRes.messageZh = "已切换默认音频输出至 " +
                                (execRes.deviceName.empty() ? targetId : execRes.deviceName);
        }
        if (execRes.messageEn.empty()) {
            execRes.messageEn = "Switched default audio output to " +
                                (execRes.deviceName.empty() ? targetId : execRes.deviceName);
        }
        return execRes;
    }

private:
    AudioOutputBackendAdapter adapter_;
};

} // namespace island::audio_output
