#include "devices.h"
#include "usb_system_core.h"
#include "usb_system_win32.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <dbt.h>
#include <wrl.h>

namespace island {
using namespace Microsoft::WRL;
using enum DeviceKind;
static constexpr struct { DeviceKind kind; View key, title, setting; } kinds[]{
    {headphones,L"headphones",L"耳机",L"HeadphoneConnectionRemindersEnabled"},
    {speaker,L"speaker",L"音响",L"SpeakerConnectionRemindersEnabled"},
    {gamepad,L"gamepad",L"手柄",L"GamepadConnectionRemindersEnabled"},
    {mouse,L"mouse",L"鼠标",L"MouseConnectionRemindersEnabled"},
    {keyboard,L"keyboard",L"键盘",L"KeyboardConnectionRemindersEnabled"},
    {phone,L"phone",L"手机 / 便携设备",{}},{volume,L"volume",L"移动磁盘",{}},{usb,L"usb",L"USB 设备",{}}};

DeviceKind previewKind(View key) {
    for (auto item : kinds) if (item.key==key) return item.kind;
    return usb;
}

Activity deviceCard(DeviceKind kind,View label,bool connected,View driveRoot) {
    Activity card;
    card.card = Card::notice;
    card.device = kind;
    for (auto item : kinds) if (item.kind==kind) {
        card.title = item.title;
        card.id = item.key;
    }
    card.detail = label.empty() ? L"设备状态" : label;
    card.value = connected ? L"已连接" : L"已断开";
    card.running = connected;
    if (kind == volume && connected) {
        const Text candidateId = driveRoot.empty() ? card.id : (Text(L"volume:") + Text(driveRoot));
        const auto binding = usb_system::resolveVolumeNoticeActions(
            true, true, candidateId, card.detail, usb_system::querySystemDriveContextWin32());
        if (binding.canOpen) {
            card.id = L"volume:" + binding.driveRoot;
            card.primary = L"usbOpen";
            if (binding.canEject) {
                card.auxiliary = L"usbEject";
            }
        }
    }
    return card;
}

void DeviceQueue::reconcile(Devices current,bool disconnect) {
    device_hotplug::reconcileSnapshots(baseline,std::move(current),disconnect,[&](const Text& key,const DeviceEntry& item,bool connected) {
        if (alerts.size()>=8) alerts.pop_front();
        alerts.push_back(deviceCard(item.kind,item.label,connected,item.kind==volume ? View(key) : View{}));
    });
}

static Text identifier(const GUID& guid) {
    wchar_t value[40]{};
    if (guid==GUID_NULL) return {};
    StringFromGUID2(guid,value,ARRAYSIZE(value));
    return value;
}

static Text friendlyNameOf(const wchar_t* path) {
    wchar_t instance[MAX_DEVICE_ID_LEN]{};
    ULONG size = sizeof(instance);
    DEVPROPTYPE type{};
    DEVINST node{};
    if (CM_Get_Device_Interface_PropertyW(path,&DEVPKEY_Device_InstanceId,&type,reinterpret_cast<PBYTE>(instance),&size,0)!=CR_SUCCESS ||
        type!=DEVPROP_TYPE_STRING || CM_Locate_DevNodeW(&node,instance,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS) return {};
    for (const DEVPROPKEY* key : {&DEVPKEY_Device_FriendlyName,&DEVPKEY_Device_DeviceDesc}) {
        wchar_t buf[256]{};
        ULONG len = sizeof(buf);
        if (CM_Get_DevNode_PropertyW(node,key,&type,reinterpret_cast<PBYTE>(buf),&len,0)==CR_SUCCESS && type==DEVPROP_TYPE_STRING && buf[0]) {
            return buf;
        }
    }
    return {};
}

static Text container(const wchar_t* path) {
    wchar_t instance[MAX_DEVICE_ID_LEN]{};
    ULONG size = sizeof(instance);
    DEVPROPTYPE type{};
    DEVINST node{};
    GUID id{};
    if (CM_Get_Device_Interface_PropertyW(path,&DEVPKEY_Device_InstanceId,&type,reinterpret_cast<PBYTE>(instance),&size,0)!=CR_SUCCESS ||
        type!=DEVPROP_TYPE_STRING || CM_Locate_DevNodeW(&node,instance,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS) return {};
    size = sizeof(id);
    if (CM_Get_DevNode_PropertyW(node,&DEVPKEY_Device_ContainerId,&type,reinterpret_cast<PBYTE>(&id),&size,0)!=CR_SUCCESS || type!=DEVPROP_TYPE_GUID) return {};
    return identifier(id);
}

struct EndpointSignal final : RuntimeClass<RuntimeClassFlags<ClassicCom>,IMMNotificationClient> {
    std::atomic<HWND> window{};
    HRESULT signal() {
        if (auto target = window.load()) PostMessageW(target,Settings::deviceChanged,0,0);
        return S_OK;
    }
    IFACEMETHODIMP OnDeviceStateChanged(LPCWSTR,DWORD) override { return signal(); }
    IFACEMETHODIMP OnDeviceAdded(LPCWSTR) override { return signal(); }
    IFACEMETHODIMP OnDeviceRemoved(LPCWSTR) override { return signal(); }
    IFACEMETHODIMP OnDefaultDeviceChanged(EDataFlow,ERole,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP OnPropertyValueChanged(LPCWSTR,const PROPERTYKEY) override { return S_OK; }
};

static constexpr GUID portable{0x6ac27878,0xa6fa,0x4155,{0xba,0x85,0xf9,0x8f,0x49,0x1d,0x4f,0x33}};
static constexpr GUID hid{0x4d1e55b2,0xf16f,0x11cf,{0x88,0xcb,0x00,0x11,0x11,0x00,0x00,0x30}};
static constexpr GUID render{0xe6327cad,0xdcec,0x4949,{0xae,0x8a,0x99,0x1e,0x97,0x6a,0x79,0xd2}};
static constexpr GUID usbDevice{0xa5dcbf10,0x6530,0x11d2,{0x90,0x1f,0x00,0xc0,0x4f,0xb9,0x51,0xed}};

struct ScanConfig {
    std::array<bool,9> enabled{};
    bool inputs{};
    bool audioEnabled{};
    bool allows(DeviceKind kind) const { return enabled[static_cast<unsigned>(kind)]; }
};

static thread_local bool workerComInitialized = false;

static void workerThreadStart() {
    DWORD oldMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &oldMode);
    workerComInitialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
}

static void workerThreadExit() {
    if (workerComInitialized) {
        CoUninitialize();
        workerComInitialized = false;
    }
}

static bool scanEndpoints(const ScanConfig& config, const std::atomic<bool>& cancelled, Devices& result) {
    if (!config.audioEnabled) return true;
    if (cancelled.load(std::memory_order_acquire)) return false;
    ComPtr<IMMDeviceEnumerator> audio;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&audio))) || !audio) {
        return true;
    }
    ComPtr<IMMDeviceCollection> devices;
    UINT count{};
    if (FAILED(audio->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices)) || FAILED(devices->GetCount(&count))) return false;
    for (UINT index=0; index<count; ++index) {
        if (cancelled.load(std::memory_order_acquire)) return false;
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> store;
        if (FAILED(devices->Item(index,&device)) || FAILED(device->OpenPropertyStore(STGM_READ,&store))) continue;
        struct Property : PROPVARIANT {
            Property() : PROPVARIANT{} {}
            ~Property() { PropVariantClear(this); }
        } form, group, name;
        if (FAILED(store->GetValue(PKEY_AudioEndpoint_FormFactor,&form)) || (form.vt!=VT_UI4 && form.vt!=VT_I4)) continue;
        DeviceKind kind = form.ulVal==Headphones || form.ulVal==Headset ? headphones : form.ulVal==Speakers ? speaker : none;
        if (!config.allows(kind)) continue;
        Text id, label;
        if (SUCCEEDED(store->GetValue(PKEY_Device_ContainerId,&group)) && group.vt==VT_CLSID && group.puuid) id = identifier(*group.puuid);
        if (id.empty()) {
            LPWSTR raw{};
            if (FAILED(device->GetId(&raw))) continue;
            std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> endpoint(raw,CoTaskMemFree);
            id = endpoint.get();
        }
        if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName,&name)) && name.vt==VT_LPWSTR && name.pwszVal) label = name.pwszVal;
        if (!result.contains(L"pad:"+id)) result.try_emplace(L"audio:"+id,DeviceEntry{kind,std::move(label)});
    }
    return true;
}

static bool scanPeripherals(const ScanConfig& config, const std::atomic<bool>& cancelled, Devices& result) {
    if (!config.inputs) return true;
    if (cancelled.load(std::memory_order_acquire)) return false;
    UINT count{};
    constexpr UINT stride = sizeof(RAWINPUTDEVICELIST);
    if (GetRawInputDeviceList(nullptr,&count,stride)==UINT_MAX || count>1024) return false;
    std::vector<RAWINPUTDEVICELIST> devices(count);
    auto read = GetRawInputDeviceList(devices.data(),&count,stride);
    if (read==UINT_MAX || read>devices.size()) return false;
    for (unsigned index=0; index<read; ++index) {
        if (cancelled.load(std::memory_order_acquire)) return false;
        auto [handle,type] = devices[index];
        auto kind = type==RIM_TYPEMOUSE ? mouse : type==RIM_TYPEKEYBOARD ? keyboard : gamepad;
        if (!config.allows(kind)) continue;
        if (kind==gamepad) {
            RID_DEVICE_INFO info{};
            UINT length = info.cbSize = sizeof(info);
            if (GetRawInputDeviceInfoW(handle,RIDI_DEVICEINFO,&info,&length)==UINT_MAX || info.hid.usUsagePage!=1 ||
                (info.hid.usUsage!=4 && info.hid.usUsage!=5 && info.hid.usUsage!=8)) continue;
        }
        wchar_t path[1024]{};
        UINT length = ARRAYSIZE(path)-1;
        if (GetRawInputDeviceInfoW(handle,RIDI_DEVICENAME,path,&length)==UINT_MAX || !path[0]) continue;
        auto id = container(path);
        if (id.empty()) id = path;
        result.try_emplace((kind==gamepad ? L"pad:" : kind==mouse ? L"mouse:" : L"key:")+id,DeviceEntry{kind,friendlyNameOf(path)});
    }
    return true;
}

static Text removableVolumeLabel(const wchar_t* root) {
    wchar_t volumeName[MAX_PATH + 1]{};
    if (GetVolumeInformationW(root, volumeName, ARRAYSIZE(volumeName), nullptr, nullptr, nullptr, nullptr, 0) && volumeName[0]) {
        return Text(volumeName) + L" (" + root + L")";
    }
    return root;
}

static bool scanDevices(const ScanConfig& config, const std::atomic<bool>& cancelled, Devices& result) {
    if (!scanPeripherals(config, cancelled, result) || !scanEndpoints(config, cancelled, result)) return false;
    if (cancelled.load(std::memory_order_acquire)) return false;

    ULONG length{};
    auto category = portable;
    if (CM_Get_Device_Interface_List_SizeW(&length,&category,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS || length>65536) return false;
    std::vector<wchar_t> paths(length+1);
    if (CM_Get_Device_Interface_ListW(&category,nullptr,paths.data(),length,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS) return false;
    for (auto path=paths.data(); *path; path+=wcslen(path)+1) {
        if (cancelled.load(std::memory_order_acquire)) return false;
        auto id = container(path);
        result.try_emplace(L"wpd:"+(id.empty() ? Text(path) : id),DeviceEntry{phone,friendlyNameOf(path)});
    }

    // 通用 USB 设备枚举（跳过已被音频/HID/便携设备归类的容器，避免重复提醒）
    ULONG usbLen{};
    auto usbCat = usbDevice;
    if (CM_Get_Device_Interface_List_SizeW(&usbLen,&usbCat,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)==CR_SUCCESS && usbLen>0 && usbLen<=65536) {
        std::vector<wchar_t> usbPaths(usbLen+1);
        if (CM_Get_Device_Interface_ListW(&usbCat,nullptr,usbPaths.data(),usbLen,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)==CR_SUCCESS) {
            for (auto path=usbPaths.data(); *path; path+=wcslen(path)+1) {
                if (cancelled.load(std::memory_order_acquire)) return false;
                auto id = container(path);
                if (id.empty()) continue;
                if (result.contains(L"audio:"+id) || result.contains(L"pad:"+id) || result.contains(L"mouse:"+id) ||
                    result.contains(L"key:"+id) || result.contains(L"wpd:"+id)) continue;
                auto name = friendlyNameOf(path);
                if (!name.empty()) result.try_emplace(L"usb:"+id,DeviceEntry{usb,std::move(name)});
            }
        }
    }

    if (cancelled.load(std::memory_order_acquire)) return false;
    DWORD drives = GetLogicalDrives();
    if (!drives) return false;
    for (int index=0; index<26; ++index) if (drives&(1u<<index)) {
        if (cancelled.load(std::memory_order_acquire)) return false;
        wchar_t root[]{static_cast<wchar_t>(L'A'+index),L':',L'\\',0};
        if (GetDriveTypeW(root)==DRIVE_REMOVABLE) {
            result.emplace(root,DeviceEntry{volume,removableVolumeLabel(root)});
        }
    }
    return true;
}

struct DeviceWatch::Listener {
    ComPtr<IMMDeviceEnumerator> audio;
    ComPtr<EndpointSignal> callback;
    std::array<HDEVNOTIFY,4> handles{};
    ScanConfig config{};

    Listener(HWND window,const Object& settings) {
        for (auto item : kinds) config.enabled[static_cast<unsigned>(item.kind)] = item.setting.empty() || settings.GetNamedBoolean(item.setting);
        auto watch = [&](size_t index,const GUID& category) {
            DEV_BROADCAST_DEVICEINTERFACE_W filter{};
            filter.dbcc_size = sizeof(filter);
            filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            filter.dbcc_classguid = category;
            handles[index] = RegisterDeviceNotificationW(window,&filter,DEVICE_NOTIFY_WINDOW_HANDLE);
        };
        watch(0,portable);
        config.inputs = config.allows(gamepad) || config.allows(mouse) || config.allows(keyboard);
        if (config.inputs) watch(1,hid);
        config.audioEnabled = config.allows(headphones) || config.allows(speaker);
        if (config.audioEnabled) {
            watch(2,render);
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&audio)))) {
                callback = Make<EndpointSignal>();
                if (callback) {
                    callback->window = window;
                    if (FAILED(audio->RegisterEndpointNotificationCallback(callback.Get()))) callback.Reset();
                }
            }
        }
        watch(3,usbDevice);
    }
    ~Listener() {
        if (callback) {
            callback->window = nullptr;
            audio->UnregisterEndpointNotificationCallback(callback.Get());
        }
        for (auto handle : handles) if (handle) UnregisterDeviceNotification(handle);
    }
    bool matchesConfig(const Object& settings) const {
        for (auto item : kinds) {
            bool want = item.setting.empty() || settings.GetNamedBoolean(item.setting);
            if (config.enabled[static_cast<unsigned>(item.kind)] != want) return false;
        }
        return true;
    }
};

DeviceWatch::DeviceWatch() = default;
DeviceWatch::~DeviceWatch() {
    teardown(true);
}

void DeviceWatch::teardown(bool clearBackoff) {
    scheduler.stop();
    // 始终向工作线程发送取消信号并同步 join，确保 COM 线程完成 CoUninitialize() 后再返回，
    // 杜绝全屏/锁屏/析构时 detach 导致的悬空访问与 COM 线程泄漏。
    runner.stop();
    listener.reset();
    queue.baseline.clear();
    queue.alerts.clear();
    if (clearBackoff) backoffUntil = 0;
}

void DeviceWatch::stop() {
    teardown(true);
}

void DeviceWatch::dirty() {
    if (listener) scheduler.onDeviceChange(GetTickCount64());
}

void DeviceWatch::dispatchDue(ULONGLONG now) {
    if (!listener) return;
    auto req = scheduler.takeDueScan(now);
    if (!req) return;
    ScanConfig cfg = listener->config;
    runner.submit(*req, [cfg](const std::atomic<bool>& cancelled, Devices& out) {
        return scanDevices(cfg, cancelled, out);
    });
}

void DeviceWatch::poll(HWND window,const Object& settings,bool active,ULONGLONG now) {
    if (!active || !settings.GetNamedBoolean(L"DeviceRemindersEnabled")) {
        if (listener || scheduler.isActive()) teardown(false);
        return;
    }
    if (listener && !listener->matchesConfig(settings)) {
        // 设备分类开关变更时热重建监听器与基线
        teardown(false);
    }
    if (!listener) {
        if (now < backoffUntil) return;
        backoffUntil = 0;
        listener = std::make_unique<Listener>(window,settings);
        scheduler.start(now);
        runner.start(workerThreadStart, workerThreadExit);
        dispatchDue(now);
        return;
    }
    if (auto completed = runner.takeCompleted()) {
        switch (scheduler.onScanCompleted(completed->request, completed->ok, now)) {
        case device_hotplug::ScanOutcome::applyBaseline:
            queue.baseline = std::move(completed->snapshot);
            break;
        case device_hotplug::ScanOutcome::reconcile:
            queue.reconcile(std::move(completed->snapshot), settings.GetNamedBoolean(L"DeviceDisconnectRemindersEnabled"));
            break;
        case device_hotplug::ScanOutcome::discardStale:
            break;
        case device_hotplug::ScanOutcome::failed:
            teardown(false);
            backoffUntil = now + device_hotplug::errorBackoffMs;
            return;
        }
    }
    dispatchDue(now);
}
}
