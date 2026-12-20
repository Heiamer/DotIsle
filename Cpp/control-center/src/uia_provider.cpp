#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include "cc/uia_provider.h"
#include "cc/i18n.h"
#include "utf8_util.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dotisle::cc {

namespace {

using Microsoft::WRL::ComPtr;

using island::utf8ToWide;

CONTROLTYPEID toUiaControlType(UiaRole role) noexcept {
    switch (role) {
    case UiaRole::Window:
        return UIA_WindowControlTypeId;
    case UiaRole::Button:
        return UIA_ButtonControlTypeId;
    case UiaRole::CheckBox:
        return UIA_CheckBoxControlTypeId;
    case UiaRole::Switch:
        return UIA_ButtonControlTypeId;
    case UiaRole::Slider:
        return UIA_SliderControlTypeId;
    case UiaRole::Tab:
        return UIA_TabControlTypeId;
    case UiaRole::TabItem:
        return UIA_TabItemControlTypeId;
    case UiaRole::Text:
        return UIA_TextControlTypeId;
    case UiaRole::Edit:
        return UIA_EditControlTypeId;
    case UiaRole::Group:
        return UIA_GroupControlTypeId;
    case UiaRole::StatusBar:
        return UIA_StatusBarControlTypeId;
    }
    return UIA_CustomControlTypeId;
}

std::wstring localizedControlType(UiaRole role) {
    switch (role) {
    case UiaRole::Window:
        return utf8ToWide(i18n::tr("cc.uia.role.window", "窗口"));
    case UiaRole::Button:
        return utf8ToWide(i18n::tr("cc.uia.role.button", "按钮"));
    case UiaRole::CheckBox:
        return utf8ToWide(i18n::tr("cc.uia.role.checkbox", "复选框"));
    case UiaRole::Switch:
        return utf8ToWide(i18n::tr("cc.uia.role.switch", "开关"));
    case UiaRole::Slider:
        return utf8ToWide(i18n::tr("cc.uia.role.slider", "滑块"));
    case UiaRole::Tab:
        return utf8ToWide(i18n::tr("cc.uia.role.tab", "选项卡"));
    case UiaRole::TabItem:
        return utf8ToWide(i18n::tr("cc.uia.role.tab_item", "导航项"));
    case UiaRole::Text:
        return utf8ToWide(i18n::tr("cc.uia.role.text", "文本"));
    case UiaRole::Edit:
        return utf8ToWide(i18n::tr("cc.uia.role.edit", "输入框"));
    case UiaRole::Group:
        return utf8ToWide(i18n::tr("cc.uia.role.group", "分组"));
    case UiaRole::StatusBar:
        return utf8ToWide(i18n::tr("cc.uia.role.status_bar", "状态栏"));
    }
    return utf8ToWide(i18n::tr("cc.uia.role.control", "控件"));
}

::ToggleState toUiaToggleState(UiaToggleState state) noexcept {
    switch (state) {
    case UiaToggleState::On:
        return ToggleState_On;
    case UiaToggleState::Indeterminate:
        return ToggleState_Indeterminate;
    case UiaToggleState::Off:
    default:
        return ToggleState_Off;
    }
}

LONG toUiaLiveSetting(UiaLiveSetting setting) noexcept {
    switch (setting) {
    case UiaLiveSetting::Polite:
        return Polite;
    case UiaLiveSetting::Assertive:
        return Assertive;
    case UiaLiveSetting::Off:
    default:
        return Off;
    }
}

SAFEARRAY* makeRuntimeId(int prefix, int childId) {
    SAFEARRAY* arr = ::SafeArrayCreateVector(VT_I4, 0, 2);
    if (!arr) return nullptr;
    LONG idx0 = 0;
    LONG idx1 = 1;
    ::SafeArrayPutElement(arr, &idx0, &prefix);
    ::SafeArrayPutElement(arr, &idx1, &childId);
    return arr;
}

UiaRect dipRectToUiaScreen(const Rect& rect, float dpiScale, int originX, int originY) noexcept {
    const double scale = dpiScale > 0.0f ? static_cast<double>(dpiScale) : 1.0;
    return UiaRect{
        static_cast<double>(originX) + static_cast<double>(rect.x) * scale,
        static_cast<double>(originY) + static_cast<double>(rect.y) * scale,
        static_cast<double>(rect.w) * scale,
        static_cast<double>(rect.h) * scale,
    };
}

class SharedUiaState {
public:
    struct SnapshotBundle {
        UiaTreeSnapshot snapshot{};
        float dpiScale = 1.0f;
        int screenOriginX = 0;
        int screenOriginY = 0;
    };

    void update(UiaTreeSnapshot snapshot, float dpiScale, int screenOriginX, int screenOriginY) {
        std::scoped_lock lock(mu_);
        if (!alive_) return;
        bundle_.snapshot = std::move(snapshot);
        bundle_.dpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
        bundle_.screenOriginX = screenOriginX;
        bundle_.screenOriginY = screenOriginY;
    }

    void setCallbacks(ControlCenterUiaCallbacks callbacks) {
        std::scoped_lock lock(mu_);
        callbacks_ = std::move(callbacks);
    }

    SnapshotBundle bundle() const {
        std::scoped_lock lock(mu_);
        return bundle_;
    }

    std::optional<UiaControlNode> findNode(std::string_view id) const {
        std::scoped_lock lock(mu_);
        if (const auto* node = findUiaNodeById(bundle_.snapshot, id)) {
            return *node;
        }
        return std::nullopt;
    }

    std::optional<UiaControlNode> hitTestScreen(double screenX, double screenY) const {
        std::scoped_lock lock(mu_);
        const double scale = bundle_.dpiScale > 0.0f ? static_cast<double>(bundle_.dpiScale) : 1.0;
        const float dipX = static_cast<float>((screenX - static_cast<double>(bundle_.screenOriginX)) / scale);
        const float dipY = static_cast<float>((screenY - static_cast<double>(bundle_.screenOriginY)) / scale);
        if (const auto* node = hitTestUiaNode(bundle_.snapshot, dipX, dipY)) {
            return *node;
        }
        return std::nullopt;
    }

    bool invokeNode(const std::string& id) {
        std::function<bool(const std::string&)> cb;
        {
            std::scoped_lock lock(mu_);
            if (!alive_) return false;
            cb = callbacks_.onInvoke;
        }
        return cb ? cb(id) : false;
    }

    bool toggleNode(const std::string& id) {
        std::function<bool(const std::string&)> cb;
        {
            std::scoped_lock lock(mu_);
            if (!alive_) return false;
            cb = callbacks_.onToggle ? callbacks_.onToggle : callbacks_.onInvoke;
        }
        return cb ? cb(id) : false;
    }

    bool setRangeValue(const std::string& id, double value) {
        std::function<bool(const std::string&, double)> cb;
        {
            std::scoped_lock lock(mu_);
            if (!alive_) return false;
            cb = callbacks_.onSetRangeValue;
        }
        return cb ? cb(id, value) : false;
    }

    bool requestNodeFocus(const std::string& id) {
        std::function<bool(const std::string&)> cb;
        {
            std::scoped_lock lock(mu_);
            if (!alive_) return false;
            cb = callbacks_.onSetFocus;
        }
        return cb ? cb(id) : false;
    }

    void invalidate() noexcept {
        std::scoped_lock lock(mu_);
        alive_ = false;
        callbacks_ = {};
    }

    bool isAlive() const noexcept {
        std::scoped_lock lock(mu_);
        return alive_;
    }

private:
    mutable std::mutex mu_;
    bool alive_ = true;
    SnapshotBundle bundle_{};
    ControlCenterUiaCallbacks callbacks_{};
};

class RootUiaProvider;

class ChildUiaProvider final : public IRawElementProviderSimple,
                               public IRawElementProviderFragment,
                               public IInvokeProvider,
                               public IToggleProvider,
                               public IRangeValueProvider,
                               public IValueProvider {
public:
    ChildUiaProvider(std::weak_ptr<SharedUiaState> state, RootUiaProvider* root, std::string nodeId,
                     std::int32_t runtimeId)
        : state_(std::move(state)), root_(root), nodeId_(std::move(nodeId)), runtimeId_(runtimeId) {}

    ~ChildUiaProvider() = default;

    void detachRoot() noexcept { root_ = nullptr; }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IInvokeProvider)) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else if (riid == __uuidof(IToggleProvider)) {
            *ppv = static_cast<IToggleProvider*>(this);
        } else if (riid == __uuidof(IRangeValueProvider)) {
            *ppv = static_cast<IRangeValueProvider*>(this);
        } else if (riid == __uuidof(IValueProvider)) {
            *ppv = static_cast<IValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++refCount_); }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = static_cast<ULONG>(--refCount_);
        if (count == 0) delete this;
        return count;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }

    IFACEMETHODIMP GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;

        if (patternId == UIA_InvokePatternId && (node->patterns & kUiaPatternInvoke) != 0) {
            *pRetVal = static_cast<IInvokeProvider*>(this);
            AddRef();
        } else if (patternId == UIA_TogglePatternId && (node->patterns & kUiaPatternToggle) != 0) {
            *pRetVal = static_cast<IToggleProvider*>(this);
            AddRef();
        } else if (patternId == UIA_RangeValuePatternId && (node->patterns & kUiaPatternRangeValue) != 0) {
            *pRetVal = static_cast<IRangeValueProvider*>(this);
            AddRef();
        } else if (patternId == UIA_ValuePatternId && (node->patterns & kUiaPatternValue) != 0) {
            *pRetVal = static_cast<IValueProvider*>(this);
            AddRef();
        }
        return S_OK;
    }

    IFACEMETHODIMP GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        ::VariantInit(pRetVal);
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;

        switch (propertyId) {
        case UIA_NamePropertyId: {
            const std::wstring wide = utf8ToWide(node->name);
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = ::SysAllocString(wide.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_AutomationIdPropertyId: {
            const std::wstring wide = utf8ToWide(node->id);
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = ::SysAllocString(wide.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_HelpTextPropertyId:
            if (!node->helpText.empty()) {
                const std::wstring wide = utf8ToWide(node->helpText);
                pRetVal->vt = VT_BSTR;
                pRetVal->bstrVal = ::SysAllocString(wide.c_str());
                return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
            }
            return S_OK;
        case UIA_ControlTypePropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = toUiaControlType(node->role);
            return S_OK;
        case UIA_LocalizedControlTypePropertyId: {
            pRetVal->vt = VT_BSTR;
            const std::wstring ctrlType = localizedControlType(node->role);
            pRetVal->bstrVal = ::SysAllocString(ctrlType.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_IsEnabledPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = node->isEnabled ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = (node->isEnabled && node->isFocusable) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = node->isFocused ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = node->isOffscreen ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsPasswordPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = node->isPassword ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_LiveSettingPropertyId:
            if (node->isLiveRegion) {
                pRetVal->vt = VT_I4;
                pRetVal->lVal = toUiaLiveSetting(node->liveSetting);
            }
            return S_OK;
        default:
            return S_OK;
        }
    }

    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override;

    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = makeRuntimeId(UiaAppendRuntimeId, static_cast<int>(runtimeId_));
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }

    IFACEMETHODIMP get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = {};
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto bundle = state->bundle();
        if (const auto* node = findUiaNodeById(bundle.snapshot, nodeId_)) {
            *pRetVal = dipRectToUiaScreen(node->bounds, bundle.dpiScale, bundle.screenOriginX, bundle.screenOriginY);
            return S_OK;
        }
        return UIA_E_ELEMENTNOTAVAILABLE;
    }

    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP SetFocus() override {
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        return state->requestNodeFocus(nodeId_) ? S_OK : E_FAIL;
    }

    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override;

    // IInvokeProvider
    IFACEMETHODIMP Invoke() override {
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        return state->invokeNode(nodeId_) ? S_OK : S_FALSE;
    }

    // IToggleProvider
    IFACEMETHODIMP Toggle() override {
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        return state->toggleNode(nodeId_) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP get_ToggleState(::ToggleState* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = toUiaToggleState(node->toggleState);
        return S_OK;
    }

    // IRangeValueProvider
    IFACEMETHODIMP SetValue(double val) override {
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        return state->setRangeValue(nodeId_, val) ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP get_Value(double* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = node->rangeValue;
        return S_OK;
    }

    IFACEMETHODIMP get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        if (node->role == UiaRole::Slider || node->role == UiaRole::Edit) {
            *pRetVal = node->isEnabled ? FALSE : TRUE;
        } else {
            *pRetVal = TRUE;
        }
        return S_OK;
    }

    IFACEMETHODIMP get_Maximum(double* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = node->rangeMax;
        return S_OK;
    }

    IFACEMETHODIMP get_Minimum(double* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = node->rangeMin;
        return S_OK;
    }

    IFACEMETHODIMP get_LargeChange(double* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = node->rangeStep * 5.0;
        return S_OK;
    }

    IFACEMETHODIMP get_SmallChange(double* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = node->rangeStep;
        return S_OK;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR) override { return E_NOTIMPL; }

    IFACEMETHODIMP get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        auto node = state->findNode(nodeId_);
        if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
        const std::wstring wide = utf8ToWide(node->value);
        *pRetVal = ::SysAllocString(wide.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }

private:
    std::atomic<long> refCount_{1};
    std::weak_ptr<SharedUiaState> state_;
    RootUiaProvider* root_ = nullptr;
    std::string nodeId_;
    std::int32_t runtimeId_ = 1;
};

class RootUiaProvider final : public IRawElementProviderSimple,
                              public IRawElementProviderFragment,
                              public IRawElementProviderFragmentRoot {
public:
    RootUiaProvider(HWND hwnd, std::weak_ptr<SharedUiaState> state) : hwnd_(hwnd), state_(std::move(state)) {}

    ~RootUiaProvider() { disconnectChildren(); }

    void disconnectChildren() {
        std::vector<ComPtr<ChildUiaProvider>> toDisconnect;
        {
            std::scoped_lock lock(childrenMu_);
            toDisconnect.reserve(children_.size());
            for (auto& [id, child] : children_) {
                if (child) {
                    child->detachRoot();
                    toDisconnect.push_back(child);
                }
            }
            children_.clear();
        }
        for (auto& child : toDisconnect) {
            ::UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(child.Get()));
        }
    }

    ComPtr<ChildUiaProvider> getOrCreateChild(const std::string& id, std::int32_t runtimeId) {
        std::scoped_lock lock(childrenMu_);
        if (auto it = children_.find(id); it != children_.end()) {
            return it->second;
        }
        ComPtr<ChildUiaProvider> child;
        child.Attach(new ChildUiaProvider(state_, this, id, runtimeId));
        children_.emplace(id, child);
        return child;
    }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++refCount_); }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = static_cast<ULONG>(--refCount_);
        if (count == 0) delete this;
        return count;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }

    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        ::VariantInit(pRetVal);
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto bundle = state->bundle();

        switch (propertyId) {
        case UIA_NamePropertyId: {
            const std::wstring wide = utf8ToWide(bundle.snapshot.rootName);
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = ::SysAllocString(wide.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_ControlTypePropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = UIA_WindowControlTypeId;
            return S_OK;
        case UIA_LocalizedControlTypePropertyId: {
            pRetVal->vt = VT_BSTR;
            const std::wstring ctrlType = localizedControlType(UiaRole::Window);
            pRetVal->bstrVal = ::SysAllocString(ctrlType.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_IsEnabledPropertyId:
        case UIA_IsKeyboardFocusablePropertyId:
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal =
                (hwnd_ && ::GetFocus() == hwnd_ && bundle.snapshot.focusedId.empty()) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_LiveSettingPropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = Polite;
            return S_OK;
        default:
            return S_OK;
        }
    }

    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (!hwnd_ || !::IsWindow(hwnd_)) {
            *pRetVal = nullptr;
            return S_OK;
        }
        return ::UiaHostProviderFromHwnd(hwnd_, pRetVal);
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto bundle = state->bundle();
        if (bundle.snapshot.nodes.empty()) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            const auto& first = bundle.snapshot.nodes.front();
            auto child = getOrCreateChild(first.id, first.runtimeId);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
        } else if (direction == NavigateDirection_LastChild) {
            const auto& last = bundle.snapshot.nodes.back();
            auto child = getOrCreateChild(last.id, last.runtimeId);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
        }
        return S_OK;
    }

    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = {};
        RECT rc{};
        if (hwnd_ && ::GetWindowRect(hwnd_, &rc)) {
            pRetVal->left = static_cast<double>(rc.left);
            pRetVal->top = static_cast<double>(rc.top);
            pRetVal->width = static_cast<double>(rc.right - rc.left);
            pRetVal->height = static_cast<double>(rc.bottom - rc.top);
        }
        return S_OK;
    }

    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP SetFocus() override {
        if (hwnd_ && ::IsWindow(hwnd_)) {
            ::SetFocus(hwnd_);
        }
        return S_OK;
    }

    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(this);
        AddRef();
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        if (auto node = state->hitTestScreen(x, y)) {
            auto child = getOrCreateChild(node->id, node->runtimeId);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
            return S_OK;
        }
        *pRetVal = static_cast<IRawElementProviderFragment*>(this);
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto bundle = state->bundle();
        if (const auto* focused = findFocusedUiaNode(bundle.snapshot)) {
            auto child = getOrCreateChild(focused->id, focused->runtimeId);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
            return S_OK;
        }
        return S_OK;
    }

private:
    std::atomic<long> refCount_{1};
    HWND hwnd_ = nullptr;
    std::weak_ptr<SharedUiaState> state_;
    std::mutex childrenMu_;
    std::unordered_map<std::string, ComPtr<ChildUiaProvider>> children_;
};

IFACEMETHODIMP ChildUiaProvider::Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    auto state = state_.lock();
    if (!state || !state->isAlive() || !root_) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_Parent) {
        *pRetVal = static_cast<IRawElementProviderFragment*>(root_);
        root_->AddRef();
        return S_OK;
    }
    const auto bundle = state->bundle();
    const auto& nodes = bundle.snapshot.nodes;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].id == nodeId_) {
            if (direction == NavigateDirection_NextSibling && i + 1 < nodes.size()) {
                auto sibling = root_->getOrCreateChild(nodes[i + 1].id, nodes[i + 1].runtimeId);
                *pRetVal = static_cast<IRawElementProviderFragment*>(sibling.Detach());
            } else if (direction == NavigateDirection_PreviousSibling && i > 0) {
                auto sibling = root_->getOrCreateChild(nodes[i - 1].id, nodes[i - 1].runtimeId);
                *pRetVal = static_cast<IRawElementProviderFragment*>(sibling.Detach());
            }
            break;
        }
    }
    return S_OK;
}

IFACEMETHODIMP ChildUiaProvider::get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_POINTER;
    if (!root_) {
        *pRetVal = nullptr;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(root_);
    root_->AddRef();
    return S_OK;
}

} // namespace

struct ControlCenterUiaHost::Impl {
    HWND hwnd = nullptr;
    std::shared_ptr<SharedUiaState> state = std::make_shared<SharedUiaState>();
    ComPtr<RootUiaProvider> provider;
    UiaLiveRegionTracker liveTracker{};
    std::string lastFocusedId;

    void ensureProvider() {
        if (!provider && hwnd && ::IsWindow(hwnd)) {
            provider.Attach(new RootUiaProvider(hwnd, state));
        }
    }
};

ControlCenterUiaHost::ControlCenterUiaHost() : impl_(std::make_unique<Impl>()) {}

ControlCenterUiaHost::~ControlCenterUiaHost() {
    disconnect();
}

void ControlCenterUiaHost::attach(HWND hwnd) {
    if (impl_->hwnd == hwnd && impl_->state->isAlive()) return;
    if (impl_->hwnd && impl_->hwnd != hwnd) {
        disconnect();
    }
    if (!impl_->state->isAlive()) {
        impl_->state = std::make_shared<SharedUiaState>();
    }
    impl_->hwnd = hwnd;
    impl_->liveTracker.reset();
    impl_->lastFocusedId.clear();
}

void ControlCenterUiaHost::setCallbacks(ControlCenterUiaCallbacks callbacks) {
    impl_->state->setCallbacks(std::move(callbacks));
}

bool ControlCenterUiaHost::hasActiveClient() const noexcept {
    if (!impl_) return false;
    return impl_->provider != nullptr || ::UiaClientsAreListening() != FALSE;
}

bool ControlCenterUiaHost::isRootObjectRequest(LPARAM lParam) noexcept {
    return static_cast<LONG>(lParam) == UiaRootObjectId;
}

void ControlCenterUiaHost::syncSnapshot(const UiaTreeSnapshot& snapshot, float dpi) {
    if (!impl_->hwnd || !::IsWindow(impl_->hwnd)) return;

    POINT origin{0, 0};
    ::ClientToScreen(impl_->hwnd, &origin);
    const float dpiScale = std::max(96.0f, dpi) / 96.0f;
    impl_->state->update(snapshot, dpiScale, origin.x, origin.y);

    const bool focusChanged = (snapshot.focusedId != impl_->lastFocusedId);
    impl_->lastFocusedId = snapshot.focusedId;

    const auto announcements = impl_->liveTracker.update(snapshot);

    if (!::UiaClientsAreListening()) return;
    impl_->ensureProvider();
    if (!impl_->provider) return;

    if (focusChanged && !snapshot.focusedId.empty()) {
        if (const auto* focused = findFocusedUiaNode(snapshot)) {
            auto child = impl_->provider->getOrCreateChild(focused->id, focused->runtimeId);
            ::UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(child.Get()),
                                      UIA_AutomationFocusChangedEventId);
        }
    }

    for (const auto& item : announcements) {
        IRawElementProviderSimple* target = static_cast<IRawElementProviderSimple*>(impl_->provider.Get());
        ComPtr<ChildUiaProvider> sourceChild;
        if (const auto* liveNode = findUiaNodeById(snapshot, item.sourceNodeId)) {
            sourceChild = impl_->provider->getOrCreateChild(liveNode->id, liveNode->runtimeId);
            if (sourceChild) {
                target = static_cast<IRawElementProviderSimple*>(sourceChild.Get());
            }
        }

        ::UiaRaiseAutomationEvent(target, UIA_LiveRegionChangedEventId);

        const std::wstring wideText = utf8ToWide(item.text);
        const std::wstring wideActivity = utf8ToWide("DotIsle.ControlCenter." + item.channel);
        BSTR display = ::SysAllocString(wideText.c_str());
        BSTR activity = ::SysAllocString(wideActivity.c_str());
        if (display && activity) {
            ::UiaRaiseNotificationEvent(target, NotificationKind_Other,
                                        item.assertive ? NotificationProcessing_ImportantMostRecent
                                                       : NotificationProcessing_MostRecent,
                                        display, activity);
        }
        if (display) ::SysFreeString(display);
        if (activity) ::SysFreeString(activity);
    }
}

bool ControlCenterUiaHost::handleGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam, LRESULT& outResult) {
    if (static_cast<LONG>(lParam) != UiaRootObjectId) {
        return false;
    }
    attach(hwnd);
    impl_->ensureProvider();
    if (!impl_->provider) return false;
    outResult = ::UiaReturnRawElementProvider(hwnd, wParam, lParam,
                                              static_cast<IRawElementProviderSimple*>(impl_->provider.Get()));
    return true;
}

void ControlCenterUiaHost::disconnect() {
    if (!impl_) return;
    if (impl_->state) {
        impl_->state->invalidate();
    }
    if (impl_->provider) {
        impl_->provider->disconnectChildren();
        ::UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(impl_->provider.Get()));
        impl_->provider.Reset();
    }
    impl_->hwnd = nullptr;
    impl_->liveTracker.reset();
    impl_->lastFocusedId.clear();
}

} // namespace dotisle::cc

#endif // _WIN32
