#include "battery.h"
#include <windows.h>
#include <objbase.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <bluetoothapis.h>
#include <algorithm>
#include <cwctype>
#include <cstdio>
#include <unordered_set>

namespace island {

// Windows 公共 Bluetooth Battery PnP 属性键: {104EA319-6EE2-4701-BD47-8DDBF425BBE5}, pid=2
static constexpr DEVPROPKEY kBluetoothBatteryKey{
    {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};

// Windows PnP / AEP 连接状态属性键: {83DA6326-97A6-4088-9453-A1923F573B29}, pid=15 (DEVPROP_TYPE_BOOLEAN)
static constexpr DEVPROPKEY kDevPkeyIsConnected{
    {0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};

static std::wstring readDevString(DEVINST node, const DEVPROPKEY& key) {
    DEVPROPTYPE type{};
    ULONG size = 0;
    auto cr = CM_Get_DevNode_PropertyW(node, &key, &type, nullptr, &size, 0);
    if (cr != CR_BUFFER_SMALL || type != DEVPROP_TYPE_STRING || size < sizeof(wchar_t) || size > 2048) return {};
    std::wstring out(size / sizeof(wchar_t), L'\0');
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(out.data()), &size, 0) != CR_SUCCESS)
        return {};
    while (!out.empty() && out.back() == L'\0')
        out.pop_back();
    return out;
}

static int queryNodeConnectedState(DEVINST node) {
    // 返回值：1 = 明确已连接，0 = 明确未连接，-1 = 属性不存在
    DEVINST cur = node;
    for (int depth = 0; depth < 4; ++depth) {
        DEVPROPTYPE type{};
        DEVPROP_BOOLEAN connected = DEVPROP_FALSE;
        ULONG size = sizeof(connected);
        if (CM_Get_DevNode_PropertyW(cur, &kDevPkeyIsConnected, &type, reinterpret_cast<PBYTE>(&connected), &size, 0) ==
                CR_SUCCESS &&
            type == DEVPROP_TYPE_BOOLEAN) {
            return connected == DEVPROP_TRUE ? 1 : 0;
        }
        DEVINST parent{};
        if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == cur) break;
        cur = parent;
    }
    return -1;
}

static std::unordered_set<std::wstring> queryConnectedBluetoothMacs() {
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
            std::swprintf(mac, ARRAYSIZE(mac), L"%02X%02X%02X%02X%02X%02X", info.Address.rgBytes[5],
                          info.Address.rgBytes[4], info.Address.rgBytes[3], info.Address.rgBytes[2],
                          info.Address.rgBytes[1], info.Address.rgBytes[0]);
            macs.emplace(mac);
        }
    } while (BluetoothFindNextDevice(hFind, &info));
    BluetoothFindDeviceClose(hFind);
    return macs;
}

static std::wstring toUpperCopy(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s)
        out.push_back(static_cast<wchar_t>(std::towupper(ch)));
    return out;
}

static bool matchesAnyConnectedMac(const std::wstring& upperInstance, const std::unordered_set<std::wstring>& macs) {
    for (const auto& mac : macs) {
        if (!mac.empty() && upperInstance.find(mac) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

std::vector<WirelessBattery> queryWirelessBatteries() {
    std::vector<WirelessBattery> result;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, nullptr, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS || length == 0 ||
        length > 2 * 1024 * 1024) {
        return result;
    }
    std::vector<wchar_t> buffer(length + 1, L'\0');
    if (CM_Get_Device_ID_ListW(nullptr, buffer.data(), length, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS) {
        return result;
    }

    const auto connectedMacs = queryConnectedBluetoothMacs();
    std::unordered_set<std::wstring> seen;
    for (const wchar_t* instance = buffer.data(); *instance; instance += wcslen(instance) + 1) {
        DEVINST node{};
        if (CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(instance), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
            continue;

        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS) continue;
        if (problem != 0 || (status & DN_STARTED) == 0) continue;

        DEVPROPTYPE type{};
        BYTE level = 0;
        ULONG size = sizeof(level);
        if (CM_Get_DevNode_PropertyW(node, &kBluetoothBatteryKey, &type, &level, &size, 0) != CR_SUCCESS) continue;
        if (type != DEVPROP_TYPE_BYTE || level > 100) continue;

        const std::wstring upperInst = toUpperCopy(instance);
        const bool isBluetooth = upperInst.starts_with(L"BTHENUM\\") || upperInst.starts_with(L"BTH\\") ||
                                 upperInst.starts_with(L"BTHLE\\") || upperInst.starts_with(L"BTHLEDEVICE\\");
        const int connState = queryNodeConnectedState(node);
        if (connState == 0) continue; // 明确离线，直接跳过
        if (isBluetooth) {
            // 蓝牙设备必须真正在线（命中 BluetoothFindFirstDevice 的 fConnected 列表，或 PnP 明确报告 IsConnected=TRUE）
            const bool macOnline = matchesAnyConnectedMac(upperInst, connectedMacs);
            if (!macOnline && connState != 1) continue;
        }

        std::wstring name = readDevString(node, DEVPKEY_Device_FriendlyName);
        if (name.empty()) name = readDevString(node, DEVPKEY_Device_DeviceDesc);
        if (name.empty()) continue;

        GUID container{};
        ULONG guidSize = sizeof(container);
        std::wstring id;
        if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ContainerId, &type, reinterpret_cast<PBYTE>(&container),
                                     &guidSize, 0) == CR_SUCCESS &&
            type == DEVPROP_TYPE_GUID) {
            wchar_t guidStr[40]{};
            if (StringFromGUID2(container, guidStr, ARRAYSIZE(guidStr)) > 0) id = guidStr;
        }
        if (id.empty()) id = instance;
        if (!seen.insert(id).second) continue;
        result.push_back(WirelessBattery{std::move(id), std::move(name), static_cast<int>(level)});
        if (result.size() >= 12) break;
    }
    return result;
}

} // namespace island
