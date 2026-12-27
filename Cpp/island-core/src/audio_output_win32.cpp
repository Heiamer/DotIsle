#include "audio_output_win32.h"
#include "utf8_util.h"

#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>

namespace island::audio_output {
namespace {

using Microsoft::WRL::ComPtr;

// Windows 未公开但长期稳定的音频策略配置 COM 接口（IPolicyConfig / IPolicyConfigVista）。
// 严格使用显式 CLSID/IID 与标准虚表槽位顺序，确保 MSVC x64 与 MinGW-w64 行为一致。
struct DeviceShareModePlaceholder;

// {870AF99C-171D-4F9E-AF0D-E63DF40C2BC9}
constexpr GUID kClsidPolicyConfigClient = {
    0x870AF99C, 0x171D, 0x4F9E, {0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9}};
// {F8679F50-850A-41CF-9C72-430F290290C8}
constexpr GUID kIidPolicyConfig = {
    0xF8679F50, 0x850A, 0x41CF, {0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8}};

// {294935CE-F637-4E7C-A41B-AB255460B862}
constexpr GUID kClsidPolicyConfigVistaClient = {
    0x294935CE, 0xF637, 0x4E7C, {0xA4, 0x1B, 0xAB, 0x25, 0x54, 0x60, 0xB8, 0x62}};
// {568B9108-44BF-40B4-9006-86AFE5B5A620}
constexpr GUID kIidPolicyConfigVista = {
    0x568B9108, 0x44BF, 0x40B4, {0x90, 0x06, 0x86, 0xAF, 0xE5, 0xB5, 0xA6, 0x20}};

struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, DeviceShareModePlaceholder*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, DeviceShareModePlaceholder*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

struct IPolicyConfigVista : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, DeviceShareModePlaceholder*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, DeviceShareModePlaceholder*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

struct ScopedComInit {
    bool shouldUninit = false;
    HRESULT hr = S_OK;

    ScopedComInit() {
        hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            // 调用线程已处于 STA/MTA，继续使用现有套间且不越权反初始化
            hr = S_OK;
        }
    }
    ~ScopedComInit() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }
};

struct OwnedPropVariant : PROPVARIANT {
    OwnedPropVariant() : PROPVARIANT{} { PropVariantInit(this); }
    ~OwnedPropVariant() { PropVariantClear(this); }
};

std::string formatHresultHex(HRESULT hr) {
    char buf[24]{};
    std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

std::string formFactorToString(ULONG ff) {
    switch (ff) {
        case Headphones: return "headphones";
        case Headset: return "headset";
        case Speakers: return "speakers";
        case LineLevel: return "line";
        case SPDIF: return "spdif";
        case DigitalAudioDisplayDevice: return "hdmi";
        default: return "unknown";
    }
}

std::string queryDefaultEndpointId(IMMDeviceEnumerator* enumerator, ERole role) {
    if (!enumerator) return {};
    ComPtr<IMMDevice> dev;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, role, &dev)) || !dev) {
        return {};
    }
    LPWSTR rawId = nullptr;
    if (FAILED(dev->GetId(&rawId)) || !rawId) {
        return {};
    }
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard(rawId, CoTaskMemFree);
    return island::utf8::wideToUtf8(guard.get());
}

AudioOutputListResult enumerateWin32RenderDevices() {
    AudioOutputListResult res{};
    ScopedComInit com;
    if (FAILED(com.hr)) {
        res.ok = false;
        res.errorCode = "COM_INIT_FAILED";
        res.hresult = static_cast<int32_t>(com.hr);
        res.messageZh = "音频 COM 初始化失败（" + formatHresultHex(com.hr) + "）";
        return res;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        res.ok = false;
        res.errorCode = "ENUMERATOR_FAILED";
        res.hresult = static_cast<int32_t>(hr);
        res.messageZh = "创建 Windows 音频设备枚举器失败（" + formatHresultHex(hr) + "）";
        return res;
    }

    const std::string defConsole = queryDefaultEndpointId(enumerator.Get(), eConsole);
    const std::string defMultimedia = queryDefaultEndpointId(enumerator.Get(), eMultimedia);
    const std::string defComm = queryDefaultEndpointId(enumerator.Get(), eCommunications);

    ComPtr<IMMDeviceCollection> collection;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(hr) || !collection) {
        res.ok = false;
        res.errorCode = "ENUM_ENDPOINTS_FAILED";
        res.hresult = static_cast<int32_t>(hr);
        res.messageZh = "枚举活跃音频输出设备失败（" + formatHresultHex(hr) + "）";
        return res;
    }

    UINT count = 0;
    hr = collection->GetCount(&count);
    if (FAILED(hr)) {
        res.ok = false;
        res.errorCode = "ENUM_COUNT_FAILED";
        res.hresult = static_cast<int32_t>(hr);
        res.messageZh = "读取音频输出设备数量失败（" + formatHresultHex(hr) + "）";
        return res;
    }

    res.devices.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev)) || !dev) continue;

        LPWSTR rawId = nullptr;
        if (FAILED(dev->GetId(&rawId)) || !rawId) continue;
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> idGuard(rawId, CoTaskMemFree);

        AudioOutputDevice info{};
        info.id = island::utf8::wideToUtf8(idGuard.get());
        if (info.id.empty()) continue;

        ComPtr<IPropertyStore> store;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
            OwnedPropVariant friendlyName;
            if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &friendlyName)) &&
                friendlyName.vt == VT_LPWSTR && friendlyName.pwszVal) {
                info.name = island::utf8::wideToUtf8(friendlyName.pwszVal);
            }
            OwnedPropVariant formFactor;
            if (SUCCEEDED(store->GetValue(PKEY_AudioEndpoint_FormFactor, &formFactor)) &&
                (formFactor.vt == VT_UI4 || formFactor.vt == VT_I4)) {
                info.formFactor = formFactorToString(formFactor.ulVal);
            }
        }
        if (info.name.empty()) {
            info.name = info.id;
        }
        info.isDefaultConsole = (!defConsole.empty() && info.id == defConsole);
        info.isDefaultMultimedia = (!defMultimedia.empty() && info.id == defMultimedia);
        info.isDefaultCommunications = (!defComm.empty() && info.id == defComm);
        info.isDefault = info.isDefaultConsole || info.isDefaultMultimedia;
        res.devices.push_back(std::move(info));
    }

    res.ok = true;
    res.defaultDeviceId = !defConsole.empty() ? defConsole : defMultimedia;
    return res;
}

template <typename PolicyIface>
HRESULT setAllRoles(PolicyIface* policy, const wchar_t* deviceId, const char** failedRoleOut) {
    constexpr struct { ERole role; const char* name; } kRoles[] = {
        {eConsole, "eConsole"},
        {eMultimedia, "eMultimedia"},
        {eCommunications, "eCommunications"},
    };
    for (const auto& entry : kRoles) {
        HRESULT hr = policy->SetDefaultEndpoint(deviceId, entry.role);
        if (FAILED(hr)) {
            if (failedRoleOut) *failedRoleOut = entry.name;
            return hr;
        }
    }
    return S_OK;
}

AudioOutputSwitchResult applyWin32DefaultEndpoint(std::string_view deviceIdUtf8) {
    AudioOutputSwitchResult res{};
    res.deviceId = std::string(deviceIdUtf8);

    ScopedComInit com;
    if (FAILED(com.hr)) {
        res.ok = false;
        res.errorCode = "COM_INIT_FAILED";
        res.hresult = static_cast<int32_t>(com.hr);
        res.messageZh = "音频 COM 初始化失败（" + formatHresultHex(com.hr) + "）";
        return res;
    }

    const std::wstring wideId = island::utf8::utf8ToWide(deviceIdUtf8);
    if (wideId.empty()) {
        res.ok = false;
        res.errorCode = "INVALID_DEVICE_ID";
        res.messageZh = "音频输出设备 ID 编码无效";
        return res;
    }

    // 优先尝试 IPolicyConfig（Win7/10/11 标准接口）
    ComPtr<IPolicyConfig> policy;
    HRESULT hrCreate = CoCreateInstance(
        kClsidPolicyConfigClient,
        nullptr,
        CLSCTX_ALL,
        kIidPolicyConfig,
        reinterpret_cast<void**>(policy.GetAddressOf()));
    if (SUCCEEDED(hrCreate) && policy) {
        res.policyInterface = "IPolicyConfig";
        const char* failedRole = nullptr;
        HRESULT hrSet = setAllRoles(policy.Get(), wideId.c_str(), &failedRole);
        if (SUCCEEDED(hrSet)) {
            res.ok = true;
            res.hresult = static_cast<int32_t>(S_OK);
            return res;
        }
        res.ok = false;
        res.errorCode = "SET_DEFAULT_FAILED";
        res.hresult = static_cast<int32_t>(hrSet);
        res.messageZh = std::string("切换默认音频输出设备失败（IPolicyConfig/") +
                        (failedRole ? failedRole : "unknown") + "，" + formatHresultHex(hrSet) + "）";
        return res;
    }

    // 回退尝试 IPolicyConfigVista
    ComPtr<IPolicyConfigVista> policyVista;
    HRESULT hrVista = CoCreateInstance(
        kClsidPolicyConfigVistaClient,
        nullptr,
        CLSCTX_ALL,
        kIidPolicyConfigVista,
        reinterpret_cast<void**>(policyVista.GetAddressOf()));
    if (SUCCEEDED(hrVista) && policyVista) {
        res.policyInterface = "IPolicyConfigVista";
        const char* failedRole = nullptr;
        HRESULT hrSet = setAllRoles(policyVista.Get(), wideId.c_str(), &failedRole);
        if (SUCCEEDED(hrSet)) {
            res.ok = true;
            res.hresult = static_cast<int32_t>(S_OK);
            return res;
        }
        res.ok = false;
        res.errorCode = "SET_DEFAULT_FAILED";
        res.hresult = static_cast<int32_t>(hrSet);
        res.messageZh = std::string("切换默认音频输出设备失败（IPolicyConfigVista/") +
                        (failedRole ? failedRole : "unknown") + "，" + formatHresultHex(hrSet) + "）";
        return res;
    }

    res.ok = false;
    res.policyInterface = "none";
    res.errorCode = "POLICY_CONFIG_UNAVAILABLE";
    res.hresult = static_cast<int32_t>(FAILED(hrCreate) ? hrCreate : hrVista);
    res.messageZh = "当前系统不支持 IPolicyConfig / IPolicyConfigVista 音频策略接口（" +
                    formatHresultHex(FAILED(hrCreate) ? hrCreate : hrVista) + "）";
    return res;
}

class AudioEndpointNotificationClient final : public IMMNotificationClient {
public:
    explicit AudioEndpointNotificationClient(AudioEndpointWatcher::ChangeCallback onChanged)
        : onChanged_(std::move(onChanged)) {}

    void deactivate() noexcept {
        active_.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> lock(cbMutex_);
        onChanged_ = nullptr;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IMMNotificationClient))) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
        }
        return next;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR /*pwstrDeviceId*/, DWORD /*dwNewState*/) override {
        return notify(AudioEndpointChangeKind::DeviceStateChanged);
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR /*pwstrDeviceId*/) override {
        return notify(AudioEndpointChangeKind::DeviceAdded);
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR /*pwstrDeviceId*/) override {
        return notify(AudioEndpointChangeKind::DeviceRemoved);
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(
        EDataFlow flow,
        ERole /*role*/,
        LPCWSTR /*pwstrDefaultDeviceId*/) override {
        if (shouldInvalidateAudioOutputCacheForDefaultChange(static_cast<int>(flow))) {
            return notify(AudioEndpointChangeKind::DefaultRenderDeviceChanged);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(
        LPCWSTR /*pwstrDeviceId*/,
        const PROPERTYKEY /*key*/) override {
        return S_OK;
    }

private:
    ~AudioEndpointNotificationClient() = default;

    HRESULT notify(AudioEndpointChangeKind kind) noexcept {
        if (!active_.load(std::memory_order_acquire)) {
            return S_OK;
        }
        AudioEndpointWatcher::ChangeCallback cbCopy;
        {
            std::lock_guard<std::mutex> lock(cbMutex_);
            if (!active_.load(std::memory_order_relaxed) || !onChanged_) {
                return S_OK;
            }
            cbCopy = onChanged_;
        }
        try {
            cbCopy(kind);
        } catch (...) {
        }
        return S_OK;
    }

    std::atomic<ULONG> refCount_{1};
    std::atomic<bool> active_{true};
    std::mutex cbMutex_;
    AudioEndpointWatcher::ChangeCallback onChanged_;
};

}  // namespace

struct AudioEndpointWatcher::Impl {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<AudioEndpointNotificationClient> client;
    bool registered = false;
    bool comInitialized = false;
    DWORD ownerThreadId = 0;

    void stop() noexcept {
        if (client) {
            client->deactivate();
        }
        if (registered && enumerator && client) {
            (void)enumerator->UnregisterEndpointNotificationCallback(client.Get());
        }
        registered = false;
        client.Reset();
        enumerator.Reset();
        if (comInitialized && GetCurrentThreadId() == ownerThreadId) {
            CoUninitialize();
        }
        comInitialized = false;
        ownerThreadId = 0;
    }

    ~Impl() {
        stop();
    }
};

AudioEndpointWatcher::AudioEndpointWatcher() : impl_(std::make_unique<Impl>()) {}

AudioEndpointWatcher::~AudioEndpointWatcher() {
    stop();
}

bool AudioEndpointWatcher::start(ChangeCallback onChanged) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    impl_->stop();

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hrCom == S_OK || hrCom == S_FALSE) {
        impl_->comInitialized = true;
        impl_->ownerThreadId = GetCurrentThreadId();
    } else if (hrCom != RPC_E_CHANGED_MODE) {
        return false;
    }

    const HRESULT hrEnum = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&impl_->enumerator));
    if (FAILED(hrEnum) || !impl_->enumerator) {
        impl_->stop();
        return false;
    }

    auto* rawClient = new (std::nothrow) AudioEndpointNotificationClient(std::move(onChanged));
    if (!rawClient) {
        impl_->stop();
        return false;
    }
    impl_->client.Attach(rawClient);

    const HRESULT hrReg = impl_->enumerator->RegisterEndpointNotificationCallback(impl_->client.Get());
    if (FAILED(hrReg)) {
        impl_->stop();
        return false;
    }
    impl_->registered = true;
    return true;
}

void AudioEndpointWatcher::stop() noexcept {
    if (impl_) {
        impl_->stop();
    }
}

bool AudioEndpointWatcher::isRunning() const noexcept {
    return impl_ && impl_->registered;
}

AudioOutputDispatcher makeWin32AudioOutputDispatcher() {
    AudioOutputBackendAdapter adapter{};
    adapter.enumerateRenderDevices = []() { return enumerateWin32RenderDevices(); };
    adapter.applyDefaultEndpoint = [](std::string_view deviceId) {
        return applyWin32DefaultEndpoint(deviceId);
    };
    return AudioOutputDispatcher(std::move(adapter));
}

}  // namespace island::audio_output
