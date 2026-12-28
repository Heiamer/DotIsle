#pragma once
#include <atomic>
#include <string>
#include <vector>

namespace island {

/// 无线设备电量快照（只报告系统 PnP 明确提供的真实电量，未知绝不伪造）。
struct WirelessBattery {
    std::wstring id;
    std::wstring name;
    int percent = -1; // 0..100
};

/// 枚举当前已连接且系统上报了 DEVPKEY_Bluetooth_Battery 的无线设备电量（支持外部取消信号即时中止）。
std::vector<WirelessBattery> queryWirelessBatteries(const std::atomic<bool>* cancelled = nullptr);

} // namespace island
