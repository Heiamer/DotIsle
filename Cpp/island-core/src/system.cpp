#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include "system.h"
#include "handles.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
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

ComPtr<IMMDeviceEnumerator> ensureEnumerator(void*& cache) {
    if (cache) {
        ComPtr<IMMDeviceEnumerator> existing;
        auto* raw = reinterpret_cast<IMMDeviceEnumerator*>(cache);
        raw->AddRef();
        existing.Attach(raw);
        return existing;
    }
    ComPtr<IMMDeviceEnumerator> created;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&created)))) return {};
    created->AddRef();
    cache = created.Get();
    return created;
}

void releaseEnumerator(void*& cache) {
    if (cache) {
        reinterpret_cast<IMMDeviceEnumerator*>(cache)->Release();
        cache = nullptr;
    }
}

ComPtr<IAudioEndpointVolume> endpoint(EDataFlow flow, std::wstring* identifier = nullptr, void** cache = nullptr) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (cache) {
        enumerator = ensureEnumerator(*cache);
    } else if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        return {};
    }
    if (!enumerator) return {};
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    ERole role = flow == eCapture ? eCommunications : eConsole;
    HRESULT hr = enumerator->GetDefaultAudioEndpoint(flow, role, &device);
    if (FAILED(hr)) {
        if (flow != eCapture || FAILED(hr = enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device))) {
            if (cache && hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) releaseEnumerator(*cache);
            return {};
        }
    }
    if (identifier) {
        LPWSTR raw = nullptr;
        if (SUCCEEDED(device->GetId(&raw)) && raw) {
            *identifier = raw;
            CoTaskMemFree(raw);
        }
    }
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(volume.GetAddressOf()))))
        return {};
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
            bool hasStart = RegQueryValueExW(hChild.get(), L"LastUsedTimeStart", nullptr, &type,
                                             reinterpret_cast<LPBYTE>(&start), &sz) == ERROR_SUCCESS;
            sz = sizeof(stop);
            bool hasStop = RegQueryValueExW(hChild.get(), L"LastUsedTimeStop", nullptr, &type,
                                            reinterpret_cast<LPBYTE>(&stop), &sz) == ERROR_SUCCESS;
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
    LONG st = CallNtPowerInformation(ProcessorInformation, nullptr, 0, info.data(),
                                     static_cast<ULONG>(info.size() * sizeof(ProcessorPowerInfo)));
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
    if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) != ERROR_SUCCESS)
        return -1.0;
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

void Volume::sample(void*& cachedEnumerator) {
    level = -1;
    auto volume = endpoint(eRender, nullptr, &cachedEnumerator);
    if (!volume) return;
    float scalar = 0;
    BOOL state = FALSE;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&scalar)) || FAILED(volume->GetMute(&state))) return;
    level = static_cast<int>(std::lround(scalar * 100.f));
    muted = state != FALSE;
}

static std::optional<bool> readTouchpad() {
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad\\Status",
                     L"Enabled", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
        return value != 0;
    return std::nullopt;
}

SystemState::~SystemState() {
    releaseAudioCache();
}

void SystemState::releaseAudioCache() {
    releaseEnumerator(audioEnumerator);
}

std::wstring SystemState::poll(bool enabled) {
    if (!enabled) {
        microphone.reset();
        touchpad.reset();
        inputDevice.clear();
        releaseAudioCache();
        return {};
    }
    auto now = GetTickCount64();
    if (now < next) return {};
    next = now + 700;
    std::wstring event;
    std::wstring device;
    if (auto capture = endpoint(eCapture, &device, &audioEnumerator)) {
        BOOL muted = FALSE;
        if (SUCCEEDED(capture->GetMute(&muted))) {
            bool current = muted != FALSE;
            if (microphone && *microphone != current && inputDevice == device)
                event = current ? L"micMuted" : L"micLive";
            microphone = current;
            inputDevice = std::move(device);
        }
    }
    if (auto pad = readTouchpad()) {
        if (touchpad && *touchpad != *pad && event.empty()) event = *pad ? L"touchpadOn" : L"touchpadOff";
        touchpad = *pad;
    }
    return event;
}

SystemMetrics::~SystemMetrics() {
    releaseAudioCache();
    if (pdhQuery) {
        PdhCloseQuery(reinterpret_cast<PDH_HQUERY>(pdhQuery));
        pdhQuery = nullptr;
    }
}

void SystemMetrics::releaseAudioCache() {
    releaseEnumerator(audioEnumerator);
}

bool SystemMetrics::toggleMicMute() {
    if (auto capture = endpoint(eCapture)) {
        BOOL muted = FALSE;
        if (SUCCEEDED(capture->GetMute(&muted))) {
            BOOL nextMute = !muted;
            if (SUCCEEDED(capture->SetMute(nextMute, nullptr))) {
                micMuted = nextMute != FALSE;
                return true;
            }
        }
    }
    return false;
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
        if (lastKernel || lastUser) {
            ULONGLONG dIdle = idle - lastIdle;
            ULONGLONG dTotal = (kernel - lastKernel) + (user - lastUser);
            if (dTotal > 0 && dTotal >= dIdle) {
                const double pct =
                    std::clamp<double>((dTotal - dIdle) * 100.0 / static_cast<double>(dTotal), 0.0, 100.0);
                cpuPercent = static_cast<int>(std::lround(pct));
                if (cpuPercent == 0 && dTotal > dIdle) cpuPercent = 1;
            }
        }
        lastIdle = idle;
        lastKernel = kernel;
        lastUser = user;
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
            if (lastNetTick != 0 && now > lastNetTick && rx >= lastNetRxBytes && tx >= lastNetTxBytes) {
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
                if (PdhAddEnglishCounterW(q, L"\\GPU Engine(*)\\Utilization Percentage", 0, &cGpu) == ERROR_SUCCESS)
                    pdhGpuUtil = cGpu;
                if (PdhAddEnglishCounterW(q, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &cMem) == ERROR_SUCCESS)
                    pdhGpuMem = cMem;
                PdhCollectQueryData(q);
            }
        }
        if (pdhQuery && collectDisk && !pdhDiskAttached) {
            pdhDiskAttached = true;
            auto q = reinterpret_cast<PDH_HQUERY>(pdhQuery);
            PDH_HCOUNTER idle = nullptr;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\% Idle Time", 0, &idle) == ERROR_SUCCESS)
                pdhIdle = idle;
            PDH_HCOUNTER cR = nullptr, cW = nullptr;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec", 0, &cR) == ERROR_SUCCESS)
                pdhDiskRead = cR;
            if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec", 0, &cW) == ERROR_SUCCESS)
                pdhDiskWrite = cW;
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
                if (pdhIdle &&
                    PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhIdle), PDH_FMT_DOUBLE, nullptr, &v) ==
                        ERROR_SUCCESS &&
                    v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskPercent = static_cast<int>(std::clamp(std::lround(100.0 - v.doubleValue), 0L, 100L));
                }
                if (pdhDiskRead &&
                    PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhDiskRead), PDH_FMT_DOUBLE, nullptr,
                                                &v) == ERROR_SUCCESS &&
                    v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskReadKbps = std::max(0.0, v.doubleValue) / 1024.0;
                }
                if (pdhDiskWrite &&
                    PdhGetFormattedCounterValue(reinterpret_cast<PDH_HCOUNTER>(pdhDiskWrite), PDH_FMT_DOUBLE, nullptr,
                                                &v) == ERROR_SUCCESS &&
                    v.CStatus <= PDH_CSTATUS_NEW_DATA) {
                    diskWriteKbps = std::max(0.0, v.doubleValue) / 1024.0;
                }
            }
        }
    }

    // 6. 麦克风静音状态与使用状态（每 2s 轮询，仅启用 mic 模块时）
    if (collectMic && now >= nextMicCheck) {
        nextMicCheck = now + 2000;
        if (auto capture = endpoint(eCapture, nullptr, &audioEnumerator)) {
            BOOL muted = FALSE;
            if (SUCCEEDED(capture->GetMute(&muted))) micMuted = muted != FALSE;
        }
        micInUse = readCapStoreInUse(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone");
    }
}
} // namespace island
