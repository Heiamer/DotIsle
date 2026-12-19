#include "system_hud_win32.h"

#include <endpointvolume.h>
#include <highlevelmonitorconfigurationapi.h>
#include <mmdeviceapi.h>
#include <oleauto.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace island::hud {

using Microsoft::WRL::ComPtr;

namespace {

// Custom GUID context to tag volume/mute changes initiated by DotIsle itself.
// {7D8E2193-4A56-4D7E-9B0C-1F2E3D4C5B6A}
constexpr GUID kSelfVolumeContext = {0x7d8e2193, 0x4a56, 0x4d7e, {0x9b, 0x0c, 0x1f, 0x2e, 0x3d, 0x4c, 0x5b, 0x6a}};

struct ScopedBstr {
    BSTR value = nullptr;
    explicit ScopedBstr(const wchar_t* text) : value(text ? SysAllocString(text) : nullptr) {}
    ~ScopedBstr() {
        if (value) SysFreeString(value);
    }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;
};

struct ScopedVariant {
    VARIANT value{};
    ScopedVariant() { VariantInit(&value); }
    ~ScopedVariant() { VariantClear(&value); }
    ScopedVariant(const ScopedVariant&) = delete;
    ScopedVariant& operator=(const ScopedVariant&) = delete;
};

struct PhysicalMonitorGuard {
    std::vector<PHYSICAL_MONITOR> monitors;
    ~PhysicalMonitorGuard() {
        if (!monitors.empty()) {
            DestroyPhysicalMonitors(static_cast<DWORD>(monitors.size()), monitors.data());
        }
    }
};

} // namespace

// ============================================================================
// Win32VolumeController (Core Audio IAudioEndpointVolumeCallback + IMMNotificationClient)
// ============================================================================

struct Win32VolumeController::Impl final : public IAudioEndpointVolumeCallback, public IMMNotificationClient {
    std::atomic<LONG> refCount{1};
    std::mutex lock;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IAudioEndpointVolume> endpoint;
    ChangeCallback onChange;
    bool notificationRegistered = false;
    bool volumeCallbackRegistered = false;
    bool stopped = false;

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refCount); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = static_cast<ULONG>(--refCount);
        if (next == 0) delete this;
        return next;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppvObject = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    // IAudioEndpointVolumeCallback
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (!pNotify) return S_OK;
        ChangeCallback cb;
        {
            std::scoped_lock guard(lock);
            if (stopped) return S_OK;
            cb = onChange;
        }
        if (cb) {
            const int level = std::clamp(static_cast<int>(std::lround(pNotify->fMasterVolume * 100.0f)), 0, 100);
            const bool muted = pNotify->bMuted != FALSE;
            const bool fromSelf = (IsEqualGUID(pNotify->guidEventContext, kSelfVolumeContext) != FALSE);
            cb(level, muted, fromSelf);
        }
        return S_OK;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow != eRender || role != eConsole) return S_OK;
        VolumeReading reading{};
        ChangeCallback cb;
        {
            std::scoped_lock guard(lock);
            if (stopped) return S_OK;
            rebindEndpointLocked();
            reading = readLocked();
            cb = onChange;
        }
        if (cb && reading.supported) {
            cb(reading.level, reading.muted, false);
        }
        return S_OK;
    }

    void detachEndpointLocked() {
        if (endpoint && volumeCallbackRegistered) {
            endpoint->UnregisterControlChangeNotify(this);
            volumeCallbackRegistered = false;
        }
        endpoint.Reset();
    }

    bool rebindEndpointLocked() {
        detachEndpointLocked();
        if (!enumerator) return false;
        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            return false;
        }
        ComPtr<IAudioEndpointVolume> ep;
        if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(ep.GetAddressOf()))) ||
            !ep) {
            return false;
        }
        if (SUCCEEDED(ep->RegisterControlChangeNotify(this))) {
            volumeCallbackRegistered = true;
        }
        endpoint = std::move(ep);
        return true;
    }

    VolumeReading readLocked() {
        VolumeReading out{};
        if (!endpoint) {
            rebindEndpointLocked();
        }
        if (!endpoint) return out;
        float scalar = 0.0f;
        BOOL muted = FALSE;
        if (FAILED(endpoint->GetMasterVolumeLevelScalar(&scalar)) || FAILED(endpoint->GetMute(&muted))) {
            return out;
        }
        out.supported = true;
        out.level = std::clamp(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100);
        out.muted = muted != FALSE;
        return out;
    }
};

Win32VolumeController::~Win32VolumeController() {
    stop();
}

bool Win32VolumeController::start(ChangeCallback onChange) {
    stop();
    auto* impl = new Impl();
    impl->onChange = std::move(onChange);

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        !enumerator) {
        impl->Release();
        return false;
    }

    {
        std::scoped_lock guard(impl->lock);
        impl->enumerator = std::move(enumerator);
        if (SUCCEEDED(impl->enumerator->RegisterEndpointNotificationCallback(impl))) {
            impl->notificationRegistered = true;
        }
        impl->rebindEndpointLocked();
    }
    impl_ = impl;
    return true;
}

void Win32VolumeController::stop() {
    if (!impl_) return;
    Impl* impl = impl_;
    impl_ = nullptr;
    {
        std::scoped_lock guard(impl->lock);
        impl->stopped = true;
        impl->onChange = nullptr;
        impl->detachEndpointLocked();
        if (impl->enumerator && impl->notificationRegistered) {
            impl->enumerator->UnregisterEndpointNotificationCallback(impl);
            impl->notificationRegistered = false;
        }
        impl->enumerator.Reset();
    }
    impl->Release();
}

VolumeReading Win32VolumeController::read() {
    if (!impl_) {
        // Fallback one-shot read if start() was not called
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
            !enumerator)
            return {};
        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) return {};
        ComPtr<IAudioEndpointVolume> ep;
        if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(ep.GetAddressOf()))) ||
            !ep)
            return {};
        float scalar = 0.0f;
        BOOL muted = FALSE;
        if (FAILED(ep->GetMasterVolumeLevelScalar(&scalar)) || FAILED(ep->GetMute(&muted))) return {};
        return VolumeReading{std::clamp(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100), muted != FALSE, true};
    }
    std::scoped_lock guard(impl_->lock);
    return impl_->readLocked();
}

bool Win32VolumeController::setLevel(int level) {
    const float scalar = std::clamp(level, 0, 100) / 100.0f;
    if (!impl_) return false;
    std::scoped_lock guard(impl_->lock);
    if (!impl_->endpoint && !impl_->rebindEndpointLocked()) return false;
    return SUCCEEDED(impl_->endpoint->SetMasterVolumeLevelScalar(scalar, &kSelfVolumeContext));
}

bool Win32VolumeController::setMuted(bool muted) {
    if (!impl_) return false;
    std::scoped_lock guard(impl_->lock);
    if (!impl_->endpoint && !impl_->rebindEndpointLocked()) return false;
    return SUCCEEDED(impl_->endpoint->SetMute(muted ? TRUE : FALSE, &kSelfVolumeContext));
}

// ============================================================================
// Win32BrightnessController (WMI laptop internal panel + Dxva2 DDC/CI fallback)
// ============================================================================

struct Win32BrightnessController::Impl {
    std::mutex lock;
    HWND targetWindow = nullptr;
    bool probed = false;
    BrightnessBackend backend = BrightnessBackend::None;

    ComPtr<IWbemServices> connectWmi() {
        ComPtr<IWbemLocator> locator;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator))) ||
            !locator) {
            return {};
        }
        ScopedBstr ns(L"ROOT\\WMI");
        if (!ns.value) return {};
        ComPtr<IWbemServices> services;
        if (FAILED(locator->ConnectServer(ns.value, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services)) ||
            !services) {
            return {};
        }
        (void)CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                                RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        return services;
    }

    bool tryReadWmi(int& outLevel) {
        auto services = connectWmi();
        if (!services) return false;
        ScopedBstr wql(L"WQL");
        ScopedBstr query(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
        if (!wql.value || !query.value) return false;

        ComPtr<IEnumWbemClassObject> enumerator;
        if (FAILED(services->ExecQuery(wql.value, query.value, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                       nullptr, &enumerator)) ||
            !enumerator) {
            return false;
        }
        ComPtr<IWbemClassObject> obj;
        ULONG returned = 0;
        if (FAILED(enumerator->Next(1500, 1, &obj, &returned)) || returned == 0 || !obj) {
            return false;
        }
        ScopedVariant val;
        if (FAILED(obj->Get(L"CurrentBrightness", 0, &val.value, nullptr, nullptr))) return false;
        int level = -1;
        if (val.value.vt == VT_UI1)
            level = static_cast<int>(val.value.bVal);
        else if (val.value.vt == VT_I4)
            level = static_cast<int>(val.value.lVal);
        else if (val.value.vt == VT_UI4)
            level = static_cast<int>(val.value.ulVal);
        else if (val.value.vt == VT_I2)
            level = static_cast<int>(val.value.iVal);
        else
            return false;
        outLevel = std::clamp(level, 0, 100);
        return true;
    }

    bool trySetWmi(int level) {
        auto services = connectWmi();
        if (!services) return false;
        ScopedBstr wql(L"WQL");
        ScopedBstr query(L"SELECT __PATH FROM WmiMonitorBrightnessMethods");
        ScopedBstr className(L"WmiMonitorBrightnessMethods");
        ScopedBstr methodName(L"WmiSetBrightness");
        if (!wql.value || !query.value || !className.value || !methodName.value) return false;

        ComPtr<IEnumWbemClassObject> enumerator;
        if (FAILED(services->ExecQuery(wql.value, query.value, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                       nullptr, &enumerator)) ||
            !enumerator) {
            return false;
        }
        ComPtr<IWbemClassObject> instance;
        ULONG returned = 0;
        if (FAILED(enumerator->Next(1500, 1, &instance, &returned)) || returned == 0 || !instance) {
            return false;
        }
        ScopedVariant pathVar;
        if (FAILED(instance->Get(L"__PATH", 0, &pathVar.value, nullptr, nullptr)) || pathVar.value.vt != VT_BSTR ||
            !pathVar.value.bstrVal) {
            return false;
        }

        ComPtr<IWbemClassObject> classObj;
        if (FAILED(services->GetObject(className.value, 0, nullptr, &classObj, nullptr)) || !classObj) return false;
        ComPtr<IWbemClassObject> inDef;
        if (FAILED(classObj->GetMethod(L"WmiSetBrightness", 0, &inDef, nullptr)) || !inDef) return false;
        ComPtr<IWbemClassObject> inParams;
        if (FAILED(inDef->SpawnInstance(0, &inParams)) || !inParams) return false;

        ScopedVariant timeoutVar;
        timeoutVar.value.vt = VT_I4;
        timeoutVar.value.lVal = 0;
        if (FAILED(inParams->Put(L"Timeout", 0, &timeoutVar.value, 0))) return false;

        ScopedVariant briVar;
        briVar.value.vt = VT_UI1;
        briVar.value.bVal = static_cast<BYTE>(std::clamp(level, 0, 100));
        if (FAILED(inParams->Put(L"Brightness", 0, &briVar.value, 0))) return false;

        ComPtr<IWbemClassObject> outParams;
        return SUCCEEDED(services->ExecMethod(pathVar.value.bstrVal, methodName.value, 0, nullptr, inParams.Get(),
                                              &outParams, nullptr));
    }

    HMONITOR resolveMonitor() const {
        if (targetWindow && IsWindow(targetWindow)) {
            if (HMONITOR mon = MonitorFromWindow(targetWindow, MONITOR_DEFAULTTONEAREST)) return mon;
        }
        return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }

    bool tryReadDdc(int& outLevel) {
        HMONITOR mon = resolveMonitor();
        if (!mon) return false;
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return false;
        PhysicalMonitorGuard guard;
        guard.monitors.resize(count);
        if (!GetPhysicalMonitorsFromHMONITOR(mon, count, guard.monitors.data())) {
            guard.monitors.clear();
            return false;
        }
        for (const auto& pm : guard.monitors) {
            DWORD minB = 0, curB = 0, maxB = 0;
            if (GetMonitorBrightness(pm.hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
                const double pct = static_cast<double>(curB - minB) * 100.0 / static_cast<double>(maxB - minB);
                outLevel = std::clamp(static_cast<int>(std::lround(pct)), 0, 100);
                return true;
            }
        }
        return false;
    }

    bool trySetDdc(int level) {
        HMONITOR mon = resolveMonitor();
        if (!mon) return false;
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return false;
        PhysicalMonitorGuard guard;
        guard.monitors.resize(count);
        if (!GetPhysicalMonitorsFromHMONITOR(mon, count, guard.monitors.data())) {
            guard.monitors.clear();
            return false;
        }
        bool anySet = false;
        const int clamped = std::clamp(level, 0, 100);
        for (const auto& pm : guard.monitors) {
            DWORD minB = 0, curB = 0, maxB = 0;
            if (GetMonitorBrightness(pm.hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
                const DWORD raw =
                    minB + static_cast<DWORD>(std::lround(static_cast<double>(maxB - minB) * clamped / 100.0));
                if (SetMonitorBrightness(pm.hPhysicalMonitor, std::clamp(raw, minB, maxB))) {
                    anySet = true;
                }
            }
        }
        return anySet;
    }

    BrightnessReading readLocked() {
        int level = -1;
        if (!probed) {
            probed = true;
            if (tryReadWmi(level)) {
                backend = BrightnessBackend::Wmi;
                return BrightnessReading{level, true, backend};
            }
            if (tryReadDdc(level)) {
                backend = BrightnessBackend::DdcCi;
                return BrightnessReading{level, true, backend};
            }
            backend = BrightnessBackend::None;
            return BrightnessReading{-1, false, BrightnessBackend::None};
        }
        if (backend == BrightnessBackend::Wmi) {
            if (tryReadWmi(level)) return BrightnessReading{level, true, backend};
            return BrightnessReading{-1, false, BrightnessBackend::None};
        }
        if (backend == BrightnessBackend::DdcCi) {
            if (tryReadDdc(level)) return BrightnessReading{level, true, backend};
            return BrightnessReading{-1, false, BrightnessBackend::None};
        }
        return BrightnessReading{-1, false, BrightnessBackend::None};
    }
};

Win32BrightnessController::~Win32BrightnessController() {
    delete impl_;
    impl_ = nullptr;
}

void Win32BrightnessController::setTargetWindow(HWND hwnd) noexcept {
    if (!impl_) impl_ = new Impl();
    std::scoped_lock guard(impl_->lock);
    if (impl_->targetWindow != hwnd) {
        impl_->targetWindow = hwnd;
        impl_->probed = false;
    }
}

void Win32BrightnessController::invalidateProbe() {
    if (!impl_) return;
    std::scoped_lock guard(impl_->lock);
    impl_->probed = false;
}

BrightnessReading Win32BrightnessController::read() {
    if (!impl_) impl_ = new Impl();
    std::scoped_lock guard(impl_->lock);
    return impl_->readLocked();
}

bool Win32BrightnessController::setLevel(int level) {
    if (!impl_) impl_ = new Impl();
    std::scoped_lock guard(impl_->lock);
    if (!impl_->probed) {
        (void)impl_->readLocked();
    }
    if (impl_->backend == BrightnessBackend::Wmi) return impl_->trySetWmi(level);
    if (impl_->backend == BrightnessBackend::DdcCi) return impl_->trySetDdc(level);
    return false;
}

} // namespace island::hud
