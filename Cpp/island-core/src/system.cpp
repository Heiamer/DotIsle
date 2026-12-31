#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include "system.h"
#include "telemetry_policy.h"
#include "handles.h"
#include "utf8_util.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <powerbase.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace island {
using Microsoft::WRL::ComPtr;

namespace {
struct ProcessorPowerInfo {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

ComPtr<IAudioEndpointVolume> endpoint(EDataFlow flow, std::wstring* identifier = nullptr) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) return {};
    ERole role = flow == eCapture ? eCommunications : eConsole;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, role, &device))) {
        if (flow != eCapture || FAILED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device))) return {};
    }
    if (identifier) {
        LPWSTR raw = nullptr;
        if (SUCCEEDED(device->GetId(&raw)) && raw) {
            *identifier = raw;
            CoTaskMemFree(raw);
        }
    }
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(volume.GetAddressOf())))) return {};
    return volume;
}

bool readCapStoreInUse(HKEY root, const wchar_t* subkey) {
    UniqueRegKey hKey;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, hKey.put()) != ERROR_SUCCESS) return false;
    bool inUse = false;
    wchar_t name[256]{};
    for (DWORD idx = 0; !inUse; ++idx) {
        DWORD nameLen = ARRAYSIZE(name);
        if (RegEnumKeyExW(hKey.get(), idx, name, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        std::wstring child(name, nameLen);
        if (child == L"NonPackaged") {
            std::wstring sub = std::wstring(subkey) + L"\\NonPackaged";
            if (readCapStoreInUse(root, sub.c_str())) inUse = true;
            continue;
        }
        // 排除点屿自身
        if (child.find(L"LyricIsland") != std::wstring::npos || child.find(L"DotIsle") != std::wstring::npos) continue;
        UniqueRegKey hChild;
        if (RegOpenKeyExW(hKey.get(), name, 0, KEY_READ, hChild.put()) == ERROR_SUCCESS) {
            ULONGLONG start = 0, stop = 0;
            DWORD sz = sizeof(start), type = 0;
            bool hasStart = RegQueryValueExW(hChild.get(), L"LastUsedTimeStart", nullptr, &type, reinterpret_cast<LPBYTE>(&start), &sz) == ERROR_SUCCESS;
            sz = sizeof(stop);
            bool hasStop = RegQueryValueExW(hChild.get(), L"LastUsedTimeStop", nullptr, &type, reinterpret_cast<LPBYTE>(&stop), &sz) == ERROR_SUCCESS;
            if (hasStart && start != 0 && (!hasStop || stop == 0)) inUse = true;
        }
    }
    return inUse;
}

double sampleCpuFreqGhz() {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const DWORD count = std::max<DWORD>(1, si.dwNumberOfProcessors);
    std::vector<ProcessorPowerInfo> info(count);
    LONG st = CallNtPowerInformation(ProcessorInformation, nullptr, 0, info.data(), static_cast<ULONG>(info.size() * sizeof(ProcessorPowerInfo)));
    if (st != 0) return -1.0;
    double sumMhz = 0.0;
    int valid = 0;
    for (const auto& p : info) {
        if (p.CurrentMhz > 0 && p.CurrentMhz < 20000) {
            sumMhz += static_cast<double>(p.CurrentMhz);
            ++valid;
        }
    }
    if (valid <= 0) return -1.0;
    return (sumMhz / valid) / 1000.0;
}

double sumWildcardPdhCounter(PDH_HCOUNTER counter) {
    if (!counter) return -1.0;
    DWORD bufSize = 0, itemCount = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufSize == 0 || itemCount == 0) return -1.0;
    std::vector<BYTE> buf(bufSize);
    auto* items = reinterpret_cast<PPDH_FMT_COUNTERVALUE_ITEM_W>(buf.data());
    if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) != ERROR_SUCCESS) return -1.0;
    double total = 0.0;
    bool any = false;
    for (DWORD i = 0; i < itemCount; ++i) {
        if (items[i].FmtValue.CStatus <= PDH_CSTATUS_NEW_DATA && std::isfinite(items[i].FmtValue.doubleValue)) {
            total += std::max(0.0, items[i].FmtValue.doubleValue);
            any = true;
        }
    }
    return any ? total : -1.0;
}
} // namespace

void Volume::apply(int delta, bool toggle) {
    auto volume = endpoint(eRender);
    if (!volume) return;
    float scalar = 0;
    BOOL state = FALSE;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&scalar)) || FAILED(volume->GetMute(&state))) return;
    if (toggle) {
        state = !state;
        volume->SetMute(state, nullptr);
    } else if (delta != 0) {
        scalar = std::clamp(scalar + delta / 100.f, 0.f, 1.f);
        volume->SetMasterVolumeLevelScalar(scalar, nullptr);
        if (scalar > 0 && state) {
            state = FALSE;
            volume->SetMute(FALSE, nullptr);
        }
    }
    level = static_cast<int>(std::lround(scalar * 100.f));
    muted = state != FALSE;
}

bool Volume::setLevel(int levelPct) {
    auto volume = endpoint(eRender);
    if (!volume) return false;
    const int clamped = std::clamp(levelPct, 0, 100);
    const float scalar = static_cast<float>(clamped) / 100.0f;
    if (FAILED(volume->SetMasterVolumeLevelScalar(scalar, nullptr))) return false;
    BOOL state = FALSE;
    if (SUCCEEDED(volume->GetMute(&state))) {
        if (clamped > 0 && state) {
            if (SUCCEEDED(volume->SetMute(FALSE, nullptr))) {
                state = FALSE;
            }
        }
        muted = state != FALSE;
    }
    level = clamped;
    return true;
}

static std::optional<bool> readTouchpad() {
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad\\Status",
        L"Enabled", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) return value != 0;
    return std::nullopt;
}

std::wstring SystemState::poll(bool enabled, bool micEnabled, bool touchpadEnabled) {
    if (!enabled || (!micEnabled && !touchpadEnabled)) {
        microphone.reset();
        touchpad.reset();
        inputDevice.clear();
        next = 0;
        lastChange = 0;
        baselineReady = false;
        return {};
    }
    if (!micEnabled) {
        microphone.reset();
        inputDevice.clear();
    }
    if (!touchpadEnabled) {
        touchpad.reset();
    }
    auto now = GetTickCount64();
    if (now < next) return {};
    std::wstring event;
    if (micEnabled) {
        std::wstring device;
        if (auto capture = endpoint(eCapture, &device)) {
            BOOL muted = FALSE;
            if (SUCCEEDED(capture->GetMute(&muted))) {
                bool current = muted != FALSE;
                if (microphone && *microphone != current && inputDevice == device) event = current ? L"micMuted" : L"micLive";
                microphone = current;
                inputDevice = std::move(device);
            }
        }
    }
    if (touchpadEnabled) {
        if (auto pad = readTouchpad()) {
            if (touchpad && *touchpad != *pad && event.empty()) event = *pad ? L"touchpadOn" : L"touchpadOff";
            touchpad = *pad;
        }
    }
    // 首次采样即建立基线并起算活跃窗口；无麦/无精密触控板机器也能正常退避
    if (!baselineReady) {
        baselineReady = true;
        lastChange = now;
    } else if (!event.empty()) {
        lastChange = now;
    }
    next = now + telemetry::computeOsdPollIntervalMs(now, lastChange, baselineReady);
    return event;
}

SystemMetrics::~SystemMetrics() {
    if (pdhQuery) {
        PdhCloseQuery(reinterpret_cast<PDH_HQUERY>(pdhQuery));
        pdhQuery = nullptr;
    }
}

bool toggleSystemMicMute(bool& outMuted) {
    if (auto capture = endpoint(eCapture)) {
        BOOL muted = FALSE;
        if (SUCCEEDED(capture->GetMute(&muted))) {
            BOOL nextMute = !muted;
            if (SUCCEEDED(capture->SetMute(nextMute, nullptr))) {
                outMuted = nextMute != FALSE;
                return true;
            }
        }
    }
    return false;
}

bool SystemMetrics::toggleMicMute() {
    bool nextMuted = micMuted;
    if (!toggleSystemMicMute(nextMuted)) return false;
    micMuted = nextMuted;
    return true;
}

async_telemetry::SystemMetricsSnapshot SystemMetrics::exportSnapshot(ULONGLONG sampledAtMs) const noexcept {
    async_telemetry::SystemMetricsSnapshot out{};
    out.cpuPercent = cpuPercent;
    out.cpuFreqGhz = cpuFreqGhz;
    out.memPercent = memPercent;
    out.memUsedGib = memUsedGib;
    out.memTotalGib = memTotalGib;
    out.diskPercent = diskPercent;
    out.gpuPercent = gpuPercent;
    out.gpuVramUsedGib = gpuVramUsedGib;
    out.netRxKbps = netRxKbps;
    out.netTxKbps = netTxKbps;
    out.diskReadKbps = diskReadKbps;
    out.diskWriteKbps = diskWriteKbps;
    out.hostBatteryPercent = hostBatteryPercent;
    out.hostBatteryCharging = hostBatteryCharging;
    out.micMuted = micMuted;
    out.micInUse = micInUse;
    out.sampledAtMs = sampledAtMs;
    return out;
}

void SystemMetrics::sample(ULONGLONG now, bool collectGpu, bool collectNet, bool collectDisk, bool collectMic) {
    if (now < nextSample) return;
    nextSample = now + 1000;

    // 1. 内存占用与已用容量（GiB）
    MEMORYSTATUSEX mem{sizeof(mem)};
    if (GlobalMemoryStatusEx(&mem)) {
        memPercent = static_cast<int>(std::clamp<DWORD>(mem.dwMemoryLoad, 0, 100));
        if (mem.ullTotalPhys >= mem.ullAvailPhys) {
            memTotalGib = static_cast<double>(mem.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
            memUsedGib = static_cast<double>(mem.ullTotalPhys - mem.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
        }
    }

    // 2. CPU 占用率（四舍五入）与实时频率（GHz）
    FILETIME idleFt{}, kernelFt{}, userFt{};
    if (GetSystemTimes(&idleFt, &kernelFt, &userFt)) {
        auto toU64 = [](FILETIME ft) -> ULONGLONG {
            return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        };
        ULONGLONG idle = toU64(idleFt), kernel = toU64(kernelFt), user = toU64(userFt);
        const bool longGap = lastCpuSampleTick != 0 && now > lastCpuSampleTick && (now - lastCpuSampleTick) > 10000;
        if (!longGap && (lastKernel || lastUser)) {
            ULONGLONG dIdle = idle - lastIdle;
            ULONGLONG dTotal = (kernel - lastKernel) + (user - lastUser);
            if (dTotal > 0 && dTotal >= dIdle) {
                const double pct = std::clamp<double>((dTotal - dIdle) * 100.0 / static_cast<double>(dTotal), 0.0, 100.0);
                cpuPercent = static_cast<int>(std::lround(pct));
                if (cpuPercent == 0 && dTotal > dIdle) cpuPercent = 1;
            }
        }
        lastIdle = idle;
        lastKernel = kernel;
        lastUser = user;
        lastCpuSampleTick = now;
    }
    cpuFreqGhz = sampleCpuFreqGhz();

    // 3. 本机电量（台式机无电池自动隐藏）
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) && (sps.BatteryFlag & 128) == 0 && sps.BatteryLifePercent <= 100) {
        hostBatteryPercent = static_cast<int>(sps.BatteryLifePercent);
        hostBatteryCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
    } else {
        hostBatteryPercent = -1;
        hostBatteryCharging = false;
    }

    // 4. 实时网速（按需采样，使用 GetIfTable2 差分计算）
    if (collectNet) {
        PMIB_IF_TABLE2 table = nullptr;
        if (GetIfTable2(&table) == NO_ERROR && table) {
            ULONGLONG rx = 0, tx = 0;
            for (ULONG i = 0; i < table->NumEntries; ++i) {
                const auto& row = table->Table[i];
                if (row.OperStatus != IfOperStatusUp) continue;
                if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
                if (row.InterfaceAndOperStatusFlags.FilterInterface) continue;
                rx += row.InOctets;
                tx += row.OutOctets;
            }
            FreeMibTable(table);
            const bool longGap = lastNetTick != 0 && now > lastNetTick && (now - lastNetTick) > 10000;
            if (!longGap && lastNetTick != 0 && now > lastNetTick && rx >= lastNetRxBytes && tx >= lastNetTxBytes) {
                double sec = static_cast<double>(now - lastNetTick) / 1000.0;
                if (sec > 0.05) {
                    netRxKbps = static_cast<double>(rx - lastNetRxBytes) / 1024.0 / sec;
                    netTxKbps = static_cast<double>(tx - lastNetTxBytes) / 1024.0 / sec;
                }
            }
            lastNetTick = now;
            lastNetRxBytes = rx;
            lastNetTxBytes = tx;
        }
    }

    // 5. GPU 与磁盘读写（严格按需 PDH 懒加载，未启用 disk 不创建磁盘计数器）
    if (collectGpu || collectDisk) {
        if (!pdhQuery && !pdhInitTried) {
            pdhInitTried = true;
            PDH_HQUERY q = nullptr;
            if (PdhOpenQueryW(nullptr, 0, &q) == ERROR_SUCCESS) {
                pdhQuery = q;
                PDH_HCOUNTER cGpu = nullptr, cMem = nullptr;
                if (PdhAddEnglishCounterW(q, L"\\GPU Engine(*)\\Utilization Percentage", 0, &cGpu) == ERROR_SUCCESS) pdhGpuUtil = cGpu;
                if (PdhAddEnglishCounterW(q, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &cMem) == ERROR_SUCCESS) pdhGpuMem = cMem;
                PdhCollectQueryData(q);
            }
        }
        if (pdhQuery && collectDisk && !pdhDiskAttached) {
            pdhDiskAttached = true;
            auto q = reinterpret_cast<PDH_HQUERY>(pdhQuery);
            PDH_HCOUNTER idle = nullptr;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\% Idle Time", 0, &idle) == ERROR_SUCCESS) pdhIdle = idle;
            PDH_HCOUNTER cR = nullptr, cW = nullptr;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec", 0, &cR) == ERROR_SUCCESS) pdhDiskRead = cR;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec", 0, &cW) == ERROR_SUCCESS) pdhDiskWrite = cW;
            PdhCollectQueryData(q);
        }
        if (collectDisk) {
            diskPercent = -1;
            diskReadKbps = diskWriteKbps = -1;
        }
        if (collectGpu) gpuPercent = -1;
        if (pdhQuery && PdhCollectQueryData(reinterpret_cast<PDH_HQUERY>(pdhQuery)) == ERROR_SUCCESS) {
            if (collectGpu) {
                double u = sumWildcardPdhCounter(reinterpret_cast<PDH_HCOUNTER>(pdhGpuUtil));
                if (u >= 0.0) gpuPercent = static_cast<int>(std::clamp(std::lround(u), 0l, 100l));
                double bytes = sumWildcardPdhCounter(reinterpret_cast<PDH_HCOUNTER>(pdhGpuMem));
                if (bytes >= 0.0) gpuVramUsedGib = bytes / (1024.0 * 1024.0 * 1024.0);
            }
            if (collectDisk) {
                PDH_FMT_COUNTERVALUE v{};
                if (pdhIdle && PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhIdle), PDH_FMT_DOUBLE, nullptr, &v) == ERROR_SUCCESS && v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskPercent = static_cast<int>(std::clamp(std::lround(100.0 - v.doubleValue), 0L, 100L));
                }
                if (pdhDiskRead && PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhDiskRead), PDH_FMT_DOUBLE, nullptr, &v) == ERROR_SUCCESS && v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskReadKbps = std::max(0.0, v.doubleValue) / 1024.0;
                }
                if (pdhDiskWrite && PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhDiskWrite), PDH_FMT_DOUBLE, nullptr, &v) == ERROR_SUCCESS && v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskWriteKbps = std::max(0.0, v.doubleValue) / 1024.0;
                }
            }
        }
    }

    // 6. 麦克风静音状态与使用状态（每 2s 轮询，仅启用 mic 模块时）
    if (collectMic && now >= nextMicCheck) {
        nextMicCheck = now + 2000;
        if (auto capture = endpoint(eCapture)) {
            BOOL muted = FALSE;
            if (SUCCEEDED(capture->GetMute(&muted))) micMuted = muted != FALSE;
        }
        micInUse = readCapStoreInUse(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone");
    }
}

namespace {

// Windows 未公开但长期稳定的 IPolicyConfig COM 接口，用于切换系统默认音频输出设备。
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

static constexpr CLSID kClsidPolicyConfigClient = {
    0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}
};

struct ScopedComInitAudio {
    bool shouldUninit = false;
    ScopedComInitAudio() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        shouldUninit = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInitAudio() {
        if (shouldUninit) CoUninitialize();
    }
};

std::string queryDefaultRenderEndpointId(IMMDeviceEnumerator* enumerator, ERole role) {
    if (!enumerator) return {};
    ComPtr<IMMDevice> dev;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, role, &dev)) || !dev) return {};
    LPWSTR rawId = nullptr;
    if (FAILED(dev->GetId(&rawId)) || !rawId) return {};
    std::wstring wideId(rawId);
    CoTaskMemFree(rawId);
    return utf8::wideToUtf8(wideId);
}

std::vector<audio_output::AudioOutputDevice> listWin32AudioOutputDevices() {
    ScopedComInitAudio com;
    std::vector<audio_output::AudioOutputDevice> list;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return list;
    }

    const std::string defaultConsole = queryDefaultRenderEndpointId(enumerator.Get(), eConsole);
    const std::string defaultMultimedia = queryDefaultRenderEndpointId(enumerator.Get(), eMultimedia);
    const std::string defaultComms = queryDefaultRenderEndpointId(enumerator.Get(), eCommunications);

    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        return list;
    }
    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) return list;

    list.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev)) || !dev) continue;
        LPWSTR rawId = nullptr;
        if (FAILED(dev->GetId(&rawId)) || !rawId) continue;
        std::wstring wideId(rawId);
        CoTaskMemFree(rawId);

        audio_output::AudioOutputDevice item{};
        item.id = utf8::wideToUtf8(wideId);
        item.active = true;
        item.isDefaultConsole = (!defaultConsole.empty() && item.id == defaultConsole);
        item.isDefaultMultimedia = (!defaultMultimedia.empty() && item.id == defaultMultimedia);
        item.isDefaultCommunications = (!defaultComms.empty() && item.id == defaultComms);

        ComPtr<IPropertyStore> store;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
            PROPVARIANT pv{};
            PropVariantInit(&pv);
            if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                item.name = utf8::wideToUtf8(pv.pwszVal);
            }
            PropVariantClear(&pv);
        }
        if (item.name.empty()) item.name = item.id;
        list.push_back(std::move(item));
    }
    return list;
}

std::optional<std::string> queryWin32CurrentDefaultOutputId() {
    ScopedComInitAudio com;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return std::nullopt;
    }
    std::string id = queryDefaultRenderEndpointId(enumerator.Get(), eConsole);
    if (id.empty()) return std::nullopt;
    return id;
}

audio_output::AudioSwitchResult setWin32DefaultAudioOutput(const std::string& deviceId) {
    ScopedComInitAudio com;
    audio_output::AudioSwitchResult res{};
    res.deviceId = deviceId;

    ComPtr<IPolicyConfig> policy;
    HRESULT hr = CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), reinterpret_cast<void**>(policy.GetAddressOf()));
    if (FAILED(hr) || !policy) {
        res.ok = false;
        res.hresult = static_cast<uint32_t>(hr);
        res.errorCode = "POLICY_CONFIG_UNAVAILABLE";
        res.messageZh = "无法初始化系统音频策略配置接口（IPolicyConfig）";
        res.messageEn = "Failed to initialize IPolicyConfig COM interface";
        return res;
    }

    const std::wstring wideId = utf8::utf8ToWide(deviceId);
    HRESULT hrConsole = policy->SetDefaultEndpoint(wideId.c_str(), eConsole);
    HRESULT hrMultimedia = policy->SetDefaultEndpoint(wideId.c_str(), eMultimedia);
    HRESULT hrComms = policy->SetDefaultEndpoint(wideId.c_str(), eCommunications);
    if (FAILED(hrConsole) && FAILED(hrMultimedia)) {
        res.ok = false;
        res.hresult = static_cast<uint32_t>(FAILED(hrConsole) ? hrConsole : hrMultimedia);
        res.errorCode = "SET_DEFAULT_ENDPOINT_FAILED";
        res.messageZh = "设置系统默认音频输出设备失败";
        res.messageEn = "IPolicyConfig::SetDefaultEndpoint failed";
        return res;
    }
    (void)hrComms;
    res.ok = true;
    res.hresult = 0;
    return res;
}

} // namespace

audio_output::AudioOutputDispatcher makeWin32AudioOutputDispatcher() {
    audio_output::AudioOutputBackendAdapter adapter{};
    adapter.listDevices = &listWin32AudioOutputDevices;
    adapter.setDefaultDevice = &setWin32DefaultAudioOutput;
    adapter.queryCurrentDefaultId = &queryWin32CurrentDefaultOutputId;
    return audio_output::AudioOutputDispatcher(std::move(adapter));
}
}
