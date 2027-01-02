#pragma once
#include "workbench_audio.h"
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace island::workbench_audio {
inline std::wstring ownedText(LPWSTR raw) {
    const std::wstring result = raw ? raw : L"";
    CoTaskMemFree(raw);
    return result;
}
inline std::wstring opaqueId(std::wstring_view device,std::wstring_view session = {}) {
    uint64_t hash=14695981039346656037ull;
    for(const auto unit:device){hash^=static_cast<uint64_t>(unit);hash*=1099511628211ull;}
    hash^=0xffu;hash*=1099511628211ull;
    for(const auto unit:session){hash^=static_cast<uint64_t>(unit);hash*=1099511628211ull;}
    return std::format(L"{:016x}",hash);
}
inline std::wstring processName(DWORD pid, bool* alive = nullptr) {
    if (alive) *alive = false;
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (!process) return L"音频会话";
    DWORD exitCode = 0;
    if (alive && GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE) *alive = true;
    wchar_t name[1024]{};
    DWORD length = ARRAYSIZE(name);
    const bool ok = QueryFullProcessImageNameW(process,0,name,&length)!=FALSE;
    CloseHandle(process);
    if (!ok) return L"音频会话";
    const std::wstring path(name,length);
    const auto start = path.find_last_of(L"/\\");
    auto result = path.substr(start==std::wstring::npos ? 0 : start+1);
    if (const auto dot = result.find_last_of(L'.'); dot!=std::wstring::npos) result.resize(dot);
    return result.empty() ? L"音频会话" : friendlyAppName(result);
}
// 所有 CoreAudio 对象在调用者的后台 COM 线程创建和释放，不跨线程保存接口。
inline void sample(const Request& request, const std::atomic<bool>& cancelled, Snapshot& result) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->GetDefaultAudioEndpoint(eRender,eConsole,&device))) {
        if (!request.edits.empty()) result.error=L"音频输出设备不可用";
        return;
    }
    LPWSTR rawId = nullptr;
    if (FAILED(device->GetId(&rawId))) return;
    result.endpointId = ownedText(rawId);
    if (cancelled.load()) return;
    const bool canEdit = request.endpointId==result.endpointId;
    if (!request.edits.empty() && !canEdit) result.error=L"音频输出设备已变化，请刷新";
    std::vector<std::wstring> applied;
    ComPtr<IAudioEndpointVolume> master;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(master.GetAddressOf())))) {
        const auto masterAction=L"master:"+opaqueId(result.endpointId);
        const auto edit = std::ranges::find(request.edits,masterAction,&Edit::id);
        if (canEdit && edit!=request.edits.end() && !cancelled.load()) {
            if (FAILED(master->SetMasterVolumeLevelScalar(static_cast<float>(edit->level)/100.f,nullptr))) result.error=L"系统音量调整失败";
            else applied.push_back(masterAction);
        }
        float level = 0; BOOL muted = FALSE;
        if (SUCCEEDED(master->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(master->GetMute(&muted)))
            result.rows.push_back({L"master",L"系统音量",static_cast<int>(std::lround(std::clamp(level,0.f,1.f)*100.f)),muted!=FALSE,masterAction});
    }
    // 实时获取当前前台窗口进程，优先呈现正在发声或正在前台使用的应用音频会话
    DWORD fgPid = 0;
    if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &fgPid);
    struct Candidate {
        WorkbenchAudioRow row;
        std::wstring dedupeKey;
        int priority = 0;
        float peak = 0.f;
        int order = 0;
    };
    std::vector<Candidate> candidates;
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(manager.GetAddressOf()))) &&
        SUCCEEDED(manager->GetSessionEnumerator(&sessions))) {
        int count = 0;
        sessions->GetCount(&count);
        for (int index=0; index<std::min(count,128) && !cancelled.load(); ++index) {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> identity;
            ComPtr<ISimpleAudioVolume> volume;
            AudioSessionState state = AudioSessionStateInactive;
            if (FAILED(sessions->GetSession(index,&control)) || FAILED(control->GetState(&state)) ||
                (state!=AudioSessionStateActive && state!=AudioSessionStateInactive) ||
                FAILED(control.As(&identity)) || FAILED(control.As(&volume))) continue;
            LPWSTR raw = nullptr;
            if (FAILED(identity->GetSessionInstanceIdentifier(&raw))) continue;
            const auto instance=ownedText(raw);
            if(instance.empty())continue;
            const auto id=L"session:"+opaqueId(result.endpointId,instance);
            const auto edit = std::ranges::find(request.edits,id,&Edit::id);
            if (canEdit && edit!=request.edits.end() && !cancelled.load()) {
                if (FAILED(volume->SetMasterVolume(static_cast<float>(edit->level)/100.f,nullptr))) result.error=L"应用音量调整失败";
                else applied.push_back(id);
            }
            float level = 0; BOOL muted = FALSE;
            if (FAILED(volume->GetMasterVolume(&level)) || FAILED(volume->GetMute(&muted))) continue;
            DWORD pid = 0;
            identity->GetProcessId(&pid);
            const bool isSystemSounds = (identity->IsSystemSoundsSession() == S_OK) || (pid == 0);
            bool alive = isSystemSounds;
            std::wstring procLabel = isSystemSounds ? L"系统声音" : processName(pid, &alive);
            if (!isSystemSounds && state == AudioSessionStateInactive && !alive) continue;
            float peak = 0.f;
            ComPtr<IAudioMeterInformation> meter;
            if (SUCCEEDED(control.As(&meter))) {
                float p = 0.f;
                if (SUCCEEDED(meter->GetPeakValue(&p)) && std::isfinite(p)) peak = std::clamp(p, 0.f, 1.f);
            }
            raw = nullptr;
            std::wstring name;
            if (SUCCEEDED(control->GetDisplayName(&raw))) name = ownedText(raw);
            if (name.empty() || name.front()==L'@' || name.find(L"%SystemRoot%")!=std::wstring::npos) {
                name = procLabel;
            }
            const bool active = (state == AudioSessionStateActive);
            const bool audible = peak > 0.001f;
            const bool foreground = (fgPid != 0 && pid == fgPid);
            int priority = 0;
            if (isSystemSounds) priority = 0;
            else if (active && audible && foreground) priority = 5;
            else if (active && audible) priority = 4;
            else if (active) priority = 3;
            else if (foreground) priority = 2;
            else priority = 1;
            const std::wstring displayName = request.hideSessionNames ? L"音频会话" : name.substr(0, 80);
            const std::wstring dedupeKey = request.hideSessionNames ? id : (isSystemSounds ? L"__sys__" : name);
            candidates.push_back({
                WorkbenchAudioRow{id, displayName, static_cast<int>(std::lround(std::clamp(level,0.f,1.f)*100.f)), muted!=FALSE, id},
                dedupeKey, priority, peak, index
            });
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        if (std::abs(a.peak - b.peak) > 0.01f) return a.peak > b.peak;
        return a.order < b.order;
    });
    std::vector<std::wstring> seenKeys;
    for (const auto& c : candidates) {
        if (result.rows.size() >= 3) break;
        if (c.priority == 0 && !seenKeys.empty()) continue;
        if (std::ranges::find(seenKeys, c.dedupeKey) != seenKeys.end()) continue;
        seenKeys.push_back(c.dedupeKey);
        result.rows.push_back(c.row);
    }
    if (canEdit) for (const auto& edit : request.edits) {
        if (std::ranges::find(applied,edit.id)==applied.end() && result.error.empty()) result.error=L"音频会话已结束，请刷新";
    }
}
}
