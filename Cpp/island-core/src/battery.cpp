#include "battery.h"
#include "battery_poll_guard.h"
#include <windows.h>
#include <objbase.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <bluetoothapis.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4265 4996)
#endif
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace island {

namespace {

// Windows 公共 Bluetooth Battery PnP 属性键: {104EA319-6EE2-4701-BD47-8DDBF425BBE5}, pid=2
constexpr DEVPROPKEY kBluetoothBatteryKey{
    {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}},
    2
};

// Windows PnP / AEP 连接状态属性键: {83DA6326-97A6-4088-9453-A1923F573B29}, pid=15 (DEVPROP_TYPE_BOOLEAN)
constexpr DEVPROPKEY kDevPkeyIsConnected{
    {0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}},
    15
};

// 经典蓝牙与低功耗蓝牙（BLE）AssociationEndpoint 协议 GUID（参考开源 WinRT AEP 双协议方案）
constexpr wchar_t kProtocolClassicBt[] = L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}";
constexpr wchar_t kProtocolBle[]       = L"{bb7bb05e-5972-42b5-94fc-76eaa7084d49}";

std::wstring toUpperCopy(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) out.push_back(static_cast<wchar_t>(std::towupper(ch)));
    return out;
}

std::wstring guidToUpperString(const GUID& guid) {
    if (guid == GUID_NULL) return {};
    wchar_t buf[40]{};
    if (StringFromGUID2(guid, buf, ARRAYSIZE(buf)) <= 0) return {};
    return toUpperCopy(buf);
}

std::wstring winrtGuidToUpperString(const winrt::guid& g) {
    GUID raw{};
    static_assert(sizeof(winrt::guid) == sizeof(GUID));
    std::memcpy(&raw, &g, sizeof(GUID));
    return guidToUpperString(raw);
}

std::wstring normalizeMacHex(std::wstring_view raw) {
    std::wstring out;
    out.reserve(12);
    for (wchar_t ch : raw) {
        if ((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F')) {
            out.push_back(static_cast<wchar_t>(std::towupper(ch)));
        }
    }
    return out;
}

std::wstring readDevString(DEVINST node, const DEVPROPKEY& key) {
    DEVPROPTYPE type{};
    ULONG size = 0;
    auto cr = CM_Get_DevNode_PropertyW(node, &key, &type, nullptr, &size, 0);
    if (cr != CR_BUFFER_SMALL || type != DEVPROP_TYPE_STRING || size < sizeof(wchar_t) || size > 2048) return {};
    std::wstring out(size / sizeof(wchar_t), L'\0');
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(out.data()), &size, 0) != CR_SUCCESS) return {};
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

// 同时兼容 BYTE 与 UINT32 两种驱动上报格式，避免部分新蓝牙/2.4G 驱动写入 UINT32 被旧逻辑漏掉
int readDevBatteryPercent(DEVINST node) {
    DEVPROPTYPE type{};
    ULONG size = 0;
    if (CM_Get_DevNode_PropertyW(node, &kBluetoothBatteryKey, &type, nullptr, &size, 0) != CR_BUFFER_SMALL) {
        return -1;
    }
    if (type == DEVPROP_TYPE_BYTE && size == sizeof(BYTE)) {
        BYTE level = 0;
        if (CM_Get_DevNode_PropertyW(node, &kBluetoothBatteryKey, &type, &level, &size, 0) == CR_SUCCESS && level <= 100) {
            return static_cast<int>(level);
        }
    } else if ((type == DEVPROP_TYPE_UINT32 || type == DEVPROP_TYPE_INT32) && size == sizeof(uint32_t)) {
        uint32_t level = 0;
        if (CM_Get_DevNode_PropertyW(node, &kBluetoothBatteryKey, &type, reinterpret_cast<PBYTE>(&level), &size, 0) == CR_SUCCESS && level <= 100) {
            return static_cast<int>(level);
        }
    }
    return -1;
}

int queryNodeConnectedState(DEVINST node) {
    // 返回值：1 = 明确已连接，0 = 明确未连接，-1 = 属性不存在
    DEVINST cur = node;
    for (int depth = 0; depth < 4; ++depth) {
        DEVPROPTYPE type{};
        DEVPROP_BOOLEAN connected = DEVPROP_FALSE;
        ULONG size = sizeof(connected);
        if (CM_Get_DevNode_PropertyW(cur, &kDevPkeyIsConnected, &type, reinterpret_cast<PBYTE>(&connected), &size, 0) == CR_SUCCESS
            && type == DEVPROP_TYPE_BOOLEAN) {
            return connected == DEVPROP_TRUE ? 1 : 0;
        }
        DEVINST parent{};
        if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == cur) break;
        cur = parent;
    }
    return -1;
}

// 清理 Windows 内部子设备名冗余后缀（如 "WH-1000XM5 Hands-Free AG Audio" -> "WH-1000XM5"）
std::wstring cleanPeripheralDisplayName(std::wstring name) {
    static constexpr std::wstring_view kSuffixes[] = {
        L" Hands-Free AG Audio",
        L" Hands-Free HF Audio",
        L" Hands-Free",
        L" Stereo",
        L" Avrcp Transport",
        L" 免提 AG 音频",
        L" 免提音频",
        L" 立体声",
    };
    for (auto suf : kSuffixes) {
        if (name.size() > suf.size()) {
            const auto tail = std::wstring_view(name).substr(name.size() - suf.size());
            if (toUpperCopy(tail) == toUpperCopy(suf)) {
                name.resize(name.size() - suf.size());
                break;
            }
        }
    }
    while (!name.empty() && (name.back() == L' ' || name.back() == L'-')) name.pop_back();
    return name;
}

// 判断是否为无意义的通用驱动节点名，便于优先选用同 ContainerId 的真实 AEP 设备名
bool isGenericSubnodeName(std::wstring_view name) {
    const auto up = toUpperCopy(name);
    return up.empty()
        || up.find(L"GATT") != std::wstring::npos
        || up.find(L"HID-COMPLIANT") != std::wstring::npos
        || up.find(L"兼容 HID") != std::wstring::npos
        || up.find(L"符合 HID") != std::wstring::npos
        || up.find(L"HANDS-FREE") != std::wstring::npos
        || up.find(L"免提") != std::wstring::npos
        || up.find(L"BLUETOOTH LE GENERIC") != std::wstring::npos;
}

std::unordered_set<std::wstring> queryConnectedClassicMacs() {
    std::unordered_set<std::wstring> macs;
    BLUETOOTH_DEVICE_SEARCH_PARAMS params{};
    params.dwSize = sizeof(params);
    params.fReturnAuthenticated = FALSE;
    params.fReturnRemembered = FALSE;
    params.fReturnUnknown = FALSE;
    params.fReturnConnected = TRUE;
    params.fIssueInquiry = FALSE;
    params.cTimeoutMultiplier = 0;

    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&params, &info);
    if (!hFind) return macs;
    do {
        if (info.fConnected) {
            wchar_t mac[16]{};
            std::swprintf(mac, ARRAYSIZE(mac), L"%02X%02X%02X%02X%02X%02X",
                          info.Address.rgBytes[5], info.Address.rgBytes[4], info.Address.rgBytes[3],
                          info.Address.rgBytes[2], info.Address.rgBytes[1], info.Address.rgBytes[0]);
            macs.emplace(mac);
        }
    } while (BluetoothFindNextDevice(hFind, &info));
    BluetoothFindDeviceClose(hFind);
    return macs;
}

bool matchesAnyConnectedMac(const std::wstring& upperInstance, const std::unordered_set<std::wstring>& macs) {
    for (const auto& mac : macs) {
        if (!mac.empty() && upperInstance.find(mac) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

struct AepDeviceInfo {
    std::wstring containerId; // 大写 GUID，例如 "{...}"
    std::wstring aepId;       // AssociationEndpoint Id，用于 BLE GATT 直连读取
    std::wstring name;        // 真实用户可读设备名（例如 "AirPods Pro" / "MX Master 3S"）
    std::wstring macUpper;    // 12 位大写 MAC
    bool connected = false;
    bool isBle = false;
    int directBattery = -1;   // AEP 节点本身若已带电量直接复用
};

template <typename AsyncOp>
bool waitWinRtAsyncCancellable(const AsyncOp& op,
                               std::chrono::milliseconds budget,
                               const std::atomic<bool>* cancelled) {
    using winrt::Windows::Foundation::AsyncStatus;
    return battery_poll::waitOperationCancellable(
        budget,
        cancelled,
        [&](std::chrono::milliseconds slice) -> battery_poll::WaitStepStatus {
            const auto st = op.wait_for(slice);
            if (st == AsyncStatus::Completed) return battery_poll::WaitStepStatus::Completed;
            if (st == AsyncStatus::Started) return battery_poll::WaitStepStatus::Pending;
            return battery_poll::WaitStepStatus::Failed;
        },
        [&]() {
            try {
                op.Cancel();
            } catch (...) {
            }
        });
}

// 引擎 1：通过 WinRT AssociationEndpoint 同时扫描经典蓝牙 + 低功耗蓝牙（BLE）所有已配对设备，
// 精准拿到真实设备名称、实时连接状态与 ContainerId。
std::unordered_map<std::wstring, AepDeviceInfo> queryBluetoothAepDevices(const std::atomic<bool>* cancelled) {
    std::unordered_map<std::wstring, AepDeviceInfo> byContainer;
    if (battery_poll::isCancelled(cancelled)) return byContainer;
    try {
        using namespace winrt::Windows::Devices::Enumeration;
        using namespace winrt::Windows::Foundation;

        const std::wstring aqs =
            std::wstring(L"(System.Devices.Aep.ProtocolId:=\"") + kProtocolClassicBt +
            L"\" OR System.Devices.Aep.ProtocolId:=\"" + kProtocolBle +
            L"\") AND System.Devices.Aep.IsPaired:=System.StructuredQueryType.Boolean#True";

        auto props = winrt::single_threaded_vector<winrt::hstring>({
            L"System.Devices.Aep.IsConnected",
            L"System.Devices.Aep.ContainerId",
            L"System.Devices.Aep.ProtocolId",
            L"System.Devices.Aep.DeviceAddress",
            L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2"
        });

        auto op = DeviceInformation::FindAllAsync(aqs, props, DeviceInformationKind::AssociationEndpoint);
        if (!waitWinRtAsyncCancellable(op, std::chrono::milliseconds(battery_poll::kBleAepEnumBudgetMs), cancelled)) {
            return byContainer;
        }
        auto list = op.GetResults();
        for (uint32_t i = 0; i < list.Size(); ++i) {
            auto dev = list.GetAt(i);
            auto pmap = dev.Properties();

            bool connected = false;
            if (auto v = pmap.TryLookup(L"System.Devices.Aep.IsConnected")) {
                if (auto pv = v.try_as<IPropertyValue>()) {
                    if (pv.Type() == PropertyType::Boolean) connected = pv.GetBoolean();
                }
            }

            std::wstring cid;
            if (auto v = pmap.TryLookup(L"System.Devices.Aep.ContainerId")) {
                if (auto pv = v.try_as<IPropertyValue>()) {
                    if (pv.Type() == PropertyType::Guid) cid = winrtGuidToUpperString(pv.GetGuid());
                }
            }
            if (cid.empty()) continue;

            bool isBle = false;
            if (auto v = pmap.TryLookup(L"System.Devices.Aep.ProtocolId")) {
                if (auto pv = v.try_as<IPropertyValue>()) {
                    if (pv.Type() == PropertyType::Guid) {
                        isBle = (winrtGuidToUpperString(pv.GetGuid()) == toUpperCopy(kProtocolBle));
                    } else if (pv.Type() == PropertyType::String) {
                        isBle = (toUpperCopy(pv.GetString()) == toUpperCopy(kProtocolBle));
                    }
                }
            }

            std::wstring mac;
            if (auto v = pmap.TryLookup(L"System.Devices.Aep.DeviceAddress")) {
                if (auto pv = v.try_as<IPropertyValue>()) {
                    if (pv.Type() == PropertyType::String) mac = normalizeMacHex(pv.GetString());
                }
            }

            int bat = -1;
            if (auto v = pmap.TryLookup(L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2")) {
                if (auto pv = v.try_as<IPropertyValue>()) {
                    if (pv.Type() == PropertyType::UInt8) {
                        const auto b = pv.GetUInt8();
                        if (b <= 100) bat = static_cast<int>(b);
                    } else if (pv.Type() == PropertyType::UInt32) {
                        const auto b = pv.GetUInt32();
                        if (b <= 100) bat = static_cast<int>(b);
                    }
                }
            }

            std::wstring name = cleanPeripheralDisplayName(std::wstring(dev.Name()));
            auto& entry = byContainer[cid];
            if (entry.containerId.empty()) entry.containerId = cid;
            if (connected) entry.connected = true;
            if (isBle) {
                entry.isBle = true;
                entry.aepId = std::wstring(dev.Id());
            } else if (entry.aepId.empty()) {
                entry.aepId = std::wstring(dev.Id());
            }
            if (!name.empty() && (entry.name.empty() || isGenericSubnodeName(entry.name))) {
                entry.name = std::move(name);
            }
            if (!mac.empty() && entry.macUpper.empty()) entry.macUpper = std::move(mac);
            if (bat >= 0) entry.directBattery = bat;
        }
    } catch (...) {
        // 蓝牙关闭或无适配器时静默降级至 PnP / XInput 通道
    }
    return byContainer;
}

// 引擎 3：WinRT BLE GATT 标准 Battery Service (UUID 0x180F / Characteristic 0x2A19) 实时补盲
// 带 30 秒节流缓存与单次 1200ms 超时保护，绝不阻塞后台线程也避免频繁唤醒 BLE 射频。
struct BleGattCacheEntry {
    int percent = -1;
    std::chrono::steady_clock::time_point sampledAt{};
};

int readBleGattBatteryCached(const std::wstring& aepId,
                             const std::atomic<bool>* cancelled,
                             const battery_poll::PollBudget& pollBudget) {
    if (aepId.empty() || battery_poll::isCancelled(cancelled)) return -1;
    static std::mutex mu;
    static std::unordered_map<std::wstring, BleGattCacheEntry> cache;
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard lk(mu);
        if (auto it = cache.find(aepId); it != cache.end()) {
            if (now - it->second.sampledAt < std::chrono::seconds(30)) {
                return it->second.percent;
            }
        }
    }

    const auto deviceCap = std::min(
        pollBudget.remaining(),
        std::chrono::milliseconds(battery_poll::kBleGattTotalBudgetMs));
    if (deviceCap <= std::chrono::milliseconds(0)) return -1;
    battery_poll::PollBudget deviceBudget(deviceCap);
    const auto stepCap = std::chrono::milliseconds(battery_poll::kBleGattStepMaxMs);

    int level = -1;
    try {
        using namespace winrt::Windows::Devices::Bluetooth;
        using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
        using namespace winrt::Windows::Foundation;
        using namespace winrt::Windows::Storage::Streams;

        auto devOp = BluetoothLEDevice::FromIdAsync(aepId);
        if (waitWinRtAsyncCancellable(devOp, deviceBudget.nextStepBudget(stepCap), cancelled)) {
            if (auto ble = devOp.GetResults()) {
                auto bleGuard = battery_poll::makeScopeCloseGuard([&]() { ble.Close(); });
                auto svcOp = ble.GetGattServicesForUuidAsync(GattServiceUuids::Battery(), BluetoothCacheMode::Cached);
                if (waitWinRtAsyncCancellable(svcOp, deviceBudget.nextStepBudget(stepCap), cancelled)) {
                    auto svcRes = svcOp.GetResults();
                    if (svcRes.Status() == GattCommunicationStatus::Success && svcRes.Services().Size() > 0) {
                        auto svc = svcRes.Services().GetAt(0);
                        auto svcGuard = battery_poll::makeScopeCloseGuard([&]() { svc.Close(); });
                        auto chOp = svc.GetCharacteristicsForUuidAsync(GattCharacteristicUuids::BatteryLevel(), BluetoothCacheMode::Cached);
                        if (waitWinRtAsyncCancellable(chOp, deviceBudget.nextStepBudget(stepCap), cancelled)) {
                            auto chRes = chOp.GetResults();
                            if (chRes.Status() == GattCommunicationStatus::Success && chRes.Characteristics().Size() > 0) {
                                auto ch = chRes.Characteristics().GetAt(0);
                                auto valOp = ch.ReadValueAsync(BluetoothCacheMode::Cached);
                                if (waitWinRtAsyncCancellable(valOp, deviceBudget.nextStepBudget(stepCap), cancelled)) {
                                    auto valRes = valOp.GetResults();
                                    if (valRes.Status() == GattCommunicationStatus::Success && valRes.Value() && valRes.Value().Length() >= 1) {
                                        auto reader = DataReader::FromBuffer(valRes.Value());
                                        const uint8_t pct = reader.ReadByte();
                                        if (pct <= 100) level = static_cast<int>(pct);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    } catch (...) {
        level = -1;
    }

    if (!battery_poll::isCancelled(cancelled)) {
        std::lock_guard lk(mu);
        if (cache.size() > 32) cache.clear();
        cache[aepId] = BleGattCacheEntry{level, now};
    }
    return level;
}

// 引擎 4：动态加载 xinput1_4.dll 查询已连接的 Xbox / XInput 无线手柄电量
void appendXInputWirelessGamepads(std::vector<WirelessBattery>& out, std::unordered_set<std::wstring>& seen) {
    struct XInputBatteryInfo {
        BYTE BatteryType;
        BYTE BatteryLevel;
    };
    using FnGetBattery = DWORD(WINAPI*)(DWORD, BYTE, XInputBatteryInfo*);
    static HMODULE mod = LoadLibraryW(L"xinput1_4.dll");
    if (!mod) return;
    static auto fn = reinterpret_cast<FnGetBattery>(GetProcAddress(mod, "XInputGetBatteryInformation"));
    if (!fn) return;

    constexpr BYTE kDevTypeGamepad = 0x00;
    constexpr BYTE kBatDisconnected = 0x00;
    constexpr BYTE kBatWired = 0x01;
    for (DWORD i = 0; i < 4 && out.size() < 12; ++i) {
        XInputBatteryInfo info{};
        if (fn(i, kDevTypeGamepad, &info) != ERROR_SUCCESS) continue;
        if (info.BatteryType == kBatDisconnected || info.BatteryType == kBatWired) continue;
        int pct = -1;
        switch (info.BatteryLevel) {
        case 0: pct = 10; break;  // EMPTY
        case 1: pct = 25; break;  // LOW
        case 2: pct = 65; break;  // MEDIUM
        case 3: pct = 100; break; // FULL
        default: break;
        }
        if (pct < 0) continue;
        std::wstring id = L"xinput:gamepad:" + std::to_wstring(i);
        if (!seen.insert(id).second) continue;
        std::wstring name = (i == 0) ? L"Xbox 无线手柄" : (L"Xbox 无线手柄 #" + std::to_wstring(i + 1));
        out.push_back(WirelessBattery{std::move(id), std::move(name), pct});
    }
}

} // namespace

std::vector<WirelessBattery> queryWirelessBatteries(const std::atomic<bool>* cancelled) {
    std::vector<WirelessBattery> result;
    if (battery_poll::isCancelled(cancelled)) return result;
    std::unordered_set<std::wstring> seen;

    // 1) WinRT AEP 双协议表（Classic Bluetooth + BLE）：最权威的真实设备名与在线状态
    const auto aepByContainer = queryBluetoothAepDevices(cancelled);
    if (battery_poll::isCancelled(cancelled)) return result;
    // 2) 经典蓝牙在线 MAC 集合（与 AEP 互为双保险）
    auto connectedMacs = queryConnectedClassicMacs();
    for (const auto& [cid, aep] : aepByContainer) {
        if (aep.connected && !aep.macUpper.empty()) {
            connectedMacs.insert(aep.macUpper);
        }
    }

    // 3) 扫描 PnP 全量在位设备节点，按 ContainerId 聚合 DEVPKEY_Bluetooth_Battery（兼容 BYTE & UINT32）
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, nullptr, CM_GETIDLIST_FILTER_PRESENT) == CR_SUCCESS
        && length > 0 && length <= 2 * 1024 * 1024) {
        std::vector<wchar_t> buffer(length + 1, L'\0');
        if (CM_Get_Device_ID_ListW(nullptr, buffer.data(), length, CM_GETIDLIST_FILTER_PRESENT) == CR_SUCCESS) {
            for (const wchar_t* instance = buffer.data(); *instance; instance += wcslen(instance) + 1) {
                DEVINST node{};
                if (CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(instance), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;

                ULONG status = 0;
                ULONG problem = 0;
                if (CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS) continue;
                if (problem != 0 || (status & DN_STARTED) == 0) continue;

                const int level = readDevBatteryPercent(node);
                if (level < 0 || level > 100) continue;

                DEVPROPTYPE type{};
                GUID container{};
                ULONG guidSize = sizeof(container);
                std::wstring cid;
                if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ContainerId, &type, reinterpret_cast<PBYTE>(&container), &guidSize, 0) == CR_SUCCESS
                    && type == DEVPROP_TYPE_GUID) {
                    cid = guidToUpperString(container);
                }

                const AepDeviceInfo* aepMatch = nullptr;
                if (!cid.empty()) {
                    if (auto it = aepByContainer.find(cid); it != aepByContainer.end()) {
                        aepMatch = &it->second;
                    }
                }

                const std::wstring upperInst = toUpperCopy(instance);
                const bool isBluetooth = upperInst.starts_with(L"BTHENUM\\")
                                      || upperInst.starts_with(L"BTH\\")
                                      || upperInst.starts_with(L"BTHLE\\")
                                      || upperInst.starts_with(L"BTHLEDEVICE\\");
                const int connState = queryNodeConnectedState(node);

                if (aepMatch) {
                    // AEP 明确报告未连接则跳过，彻底杜绝已关机蓝牙设备幽灵残留
                    if (!aepMatch->connected) continue;
                } else {
                    if (connState == 0) continue;
                    if (isBluetooth) {
                        const bool macOnline = matchesAnyConnectedMac(upperInst, connectedMacs);
                        if (!macOnline && connState != 1) continue;
                    }
                }

                std::wstring name;
                if (aepMatch && !aepMatch->name.empty()) {
                    name = aepMatch->name;
                } else {
                    name = cleanPeripheralDisplayName(readDevString(node, DEVPKEY_Device_FriendlyName));
                    if (name.empty() || isGenericSubnodeName(name)) {
                        DEVINST parent{};
                        if (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS) {
                            auto pName = cleanPeripheralDisplayName(readDevString(parent, DEVPKEY_Device_FriendlyName));
                            if (!pName.empty() && !isGenericSubnodeName(pName)) name = std::move(pName);
                        }
                    }
                    if (name.empty()) name = cleanPeripheralDisplayName(readDevString(node, DEVPKEY_Device_DeviceDesc));
                }
                if (name.empty()) continue;

                std::wstring id = !cid.empty() ? cid : std::wstring(instance);
                if (!seen.insert(id).second) continue;
                result.push_back(WirelessBattery{std::move(id), std::move(name), level});
                if (result.size() >= 12) break;
            }
        }
    }

    // 4) 对 WinRT AEP 已连接但 PnP 未直接暴露电量的设备补盲：优先 AEP 自带电量，其次 BLE GATT 0x180F/0x2A19（整轮受 1500ms 总预算约束）
    battery_poll::PollBudget blePollBudget(std::chrono::milliseconds(battery_poll::kBlePollTotalBudgetMs));
    for (const auto& [cid, aep] : aepByContainer) {
        if (result.size() >= 12 || battery_poll::isCancelled(cancelled)) break;
        if (!aep.connected || cid.empty() || aep.name.empty()) continue;
        if (seen.contains(cid)) continue;
        int pct = aep.directBattery;
        if (pct < 0 && aep.isBle && !aep.aepId.empty() && !blePollBudget.expired()) {
            pct = readBleGattBatteryCached(aep.aepId, cancelled, blePollBudget);
        }
        if (pct >= 0 && pct <= 100) {
            seen.insert(cid);
            result.push_back(WirelessBattery{cid, aep.name, pct});
        }
    }

    // 5) Xbox / XInput 无线手柄电量补盲
    appendXInputWirelessGamepads(result, seen);

    return result;
}

} // namespace island
