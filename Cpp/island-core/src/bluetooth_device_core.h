#pragma once

#include <cctype>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::bluetooth_device {

struct BluetoothDeviceInfo {
    std::string id;
    std::string name;
    std::string address; // 12位大写十六进制 MAC（可选）
    bool paired = true;
    bool connected = false;
    bool isAudio = false;
    bool isBle = false;
    int batteryPercent = -1; // -1 表示未知
};

enum class BluetoothDeviceAction : uint8_t {
    Connect = 0,
    Disconnect = 1,
    Toggle = 2,
};

inline std::optional<BluetoothDeviceAction> parseAction(std::string_view raw) noexcept {
    std::string lower;
    lower.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    if (lower.empty() || lower == "toggle") return BluetoothDeviceAction::Toggle;
    if (lower == "connect" || lower == "on" || lower == "enable") return BluetoothDeviceAction::Connect;
    if (lower == "disconnect" || lower == "off" || lower == "disable") return BluetoothDeviceAction::Disconnect;
    return std::nullopt;
}

struct BluetoothDeviceResult {
    bool ok = false;
    std::string deviceId;
    std::string deviceName;
    bool previousConnected = false;
    bool currentConnected = false;
    std::string errorCode;
    uint32_t systemError = 0;
    std::string messageZh;
    std::string messageEn;
};

struct BluetoothDeviceBackendAdapter {
    std::function<std::vector<BluetoothDeviceInfo>()> listPairedDevices;
    std::function<BluetoothDeviceResult(const BluetoothDeviceInfo& device, bool connect)> setConnected;
};

class BluetoothDeviceDispatcher {
public:
    explicit BluetoothDeviceDispatcher(BluetoothDeviceBackendAdapter adapter)
        : adapter_(std::move(adapter)) {}

    std::vector<BluetoothDeviceInfo> listPairedDevices() const {
        if (!adapter_.listPairedDevices) return {};
        return adapter_.listPairedDevices();
    }

    BluetoothDeviceResult execute(std::string_view rawDeviceId, std::string_view rawAction) const {
        BluetoothDeviceResult res{};
        while (!rawDeviceId.empty() && (rawDeviceId.front() == ' ' || rawDeviceId.front() == '\t')) {
            rawDeviceId.remove_prefix(1);
        }
        while (!rawDeviceId.empty() && (rawDeviceId.back() == ' ' || rawDeviceId.back() == '\t')) {
            rawDeviceId.remove_suffix(1);
        }
        if (rawDeviceId.empty() || rawDeviceId.size() > 512u) {
            res.ok = false;
            res.errorCode = "INVALID_DEVICE_ID";
            res.messageZh = "蓝牙设备 ID 无效";
            res.messageEn = "Invalid Bluetooth device ID";
            return res;
        }
        for (unsigned char c : rawDeviceId) {
            if (c < 0x20u || c == 0x7Fu) {
                res.ok = false;
                res.errorCode = "INVALID_DEVICE_ID";
                res.messageZh = "蓝牙设备 ID 包含非法字符";
                res.messageEn = "Bluetooth device ID contains control characters";
                return res;
            }
        }
        res.deviceId = std::string(rawDeviceId);

        auto action = parseAction(rawAction);
        if (!action) {
            res.ok = false;
            res.errorCode = "INVALID_ACTION";
            res.messageZh = "不支持的蓝牙设备动作：" + std::string(rawAction);
            res.messageEn = "Unsupported Bluetooth device action";
            return res;
        }

        if (!adapter_.listPairedDevices || !adapter_.setConnected) {
            res.ok = false;
            res.errorCode = "BACKEND_UNAVAILABLE";
            res.messageZh = "蓝牙单设备控制后端不可用";
            res.messageEn = "Bluetooth device control backend unavailable";
            return res;
        }

        const auto devices = adapter_.listPairedDevices();
        const BluetoothDeviceInfo* matched = nullptr;
        for (const auto& dev : devices) {
            if (dev.id == res.deviceId || (!dev.address.empty() && dev.address == res.deviceId)) {
                matched = &dev;
                break;
            }
        }
        if (!matched) {
            res.ok = false;
            res.errorCode = "DEVICE_NOT_FOUND";
            res.messageZh = "未找到对应的已配对蓝牙设备";
            res.messageEn = "Paired Bluetooth device not found";
            return res;
        }
        res.deviceId = matched->id;
        res.deviceName = matched->name;
        res.previousConnected = matched->connected;
        res.currentConnected = matched->connected;

        if (!matched->paired) {
            res.ok = false;
            res.errorCode = "DEVICE_NOT_PAIRED";
            res.messageZh = "目标蓝牙设备尚未配对，无法直接连接或断开";
            res.messageEn = "Target Bluetooth device is not paired";
            return res;
        }

        const bool desiredConnect =
            (*action == BluetoothDeviceAction::Connect)      ? true
            : (*action == BluetoothDeviceAction::Disconnect) ? false
                                                             : !matched->connected;

        auto execRes = adapter_.setConnected(*matched, desiredConnect);
        execRes.deviceId = matched->id;
        if (execRes.deviceName.empty()) execRes.deviceName = matched->name;
        execRes.previousConnected = matched->connected;

        if (!execRes.ok) {
            if (execRes.errorCode.empty()) {
                execRes.errorCode = desiredConnect ? "CONNECT_FAILED" : "DISCONNECT_FAILED";
            }
            if (execRes.messageZh.empty()) {
                execRes.messageZh = (desiredConnect ? "连接蓝牙设备失败：" : "断开蓝牙设备失败：") +
                                    execRes.deviceName;
            }
            if (execRes.messageEn.empty()) {
                execRes.messageEn = desiredConnect ? "Failed to connect Bluetooth device"
                                                   : "Failed to disconnect Bluetooth device";
            }
            return execRes;
        }

        if (execRes.currentConnected != desiredConnect) {
            execRes.ok = false;
            execRes.errorCode = "STATE_VERIFICATION_FAILED";
            execRes.messageZh = "蓝牙设备连接状态切换未生效";
            execRes.messageEn = "Bluetooth device connection state did not reach requested state";
            return execRes;
        }

        if (execRes.messageZh.empty()) {
            execRes.messageZh = (desiredConnect ? "已连接蓝牙设备：" : "已断开蓝牙设备：") +
                                execRes.deviceName;
        }
        if (execRes.messageEn.empty()) {
            execRes.messageEn = (desiredConnect ? "Connected Bluetooth device: " : "Disconnected Bluetooth device: ") +
                                execRes.deviceName;
        }
        return execRes;
    }

private:
    BluetoothDeviceBackendAdapter adapter_;
};

} // namespace island::bluetooth_device
