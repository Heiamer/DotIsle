#include "system.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace island {
using Microsoft::WRL::ComPtr;

static ComPtr<IAudioEndpointVolume> endpoint(EDataFlow flow,std::wstring* identifier = nullptr) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->GetDefaultAudioEndpoint(flow,flow==eCapture ? eConsole : eMultimedia,&device)) ||
        FAILED(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_INPROC_SERVER,nullptr,reinterpret_cast<void**>(volume.GetAddressOf())))) return {};
    if (identifier) {
        LPWSTR raw{};
        if (FAILED(device->GetId(&raw))) return {};
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> id(raw,CoTaskMemFree);
        *identifier = id.get();
    }
    return volume;
}

void Volume::apply(int delta,bool toggle) {
    auto volume = endpoint(eRender);
    BOOL silent{};
    float scalar{};
    level = -1;
    if (!volume || FAILED(volume->GetMute(&silent)) || FAILED(volume->GetMasterVolumeLevelScalar(&scalar))) return;
    if (toggle && SUCCEEDED(volume->SetMute(!silent,nullptr))) silent = !silent;
    if (delta) {
        auto adjusted = std::clamp(scalar+delta*0.01f,0.f,1.f);
        if (SUCCEEDED(volume->SetMasterVolumeLevelScalar(adjusted,nullptr))) scalar = adjusted;
    }
    level = static_cast<int>(std::round(scalar*100));
    muted = !!silent;
}

std::wstring SystemState::poll(bool enabled) {
    if (!enabled) {
        microphone.reset();
        touchpad.reset();
        inputDevice.clear();
        next = 0;
        return {};
    }
    auto now = GetTickCount64();
    if (now<next) return {};
    next = now+2000;
    std::wstring event, identifier;
    auto volume = endpoint(eCapture,&identifier);
    BOOL silent{};
    if (volume && SUCCEEDED(volume->GetMute(&silent))) {
        if (microphone && *microphone!=!!silent && identifier==inputDevice) event = L"mic";
        microphone = !!silent;
        inputDevice = std::move(identifier);
    } else {
        microphone.reset();
        inputDevice.clear();
    }
    DWORD value{}, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad\\Status",L"Enabled",RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS) {
        if (touchpad && *touchpad!=!!value) event = L"touchpad";
        touchpad = !!value;
    } else touchpad.reset();
    return event;
}
}
