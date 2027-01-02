#include "accessibility_uia.h"

#ifdef _WIN32
#include <oleauto.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <new>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace island::accessibility {

namespace {

CONTROLTYPEID toUiaControlType(ControlType type) noexcept {
    switch (type) {
    case ControlType::Pane: return UIA_PaneControlTypeId;
    case ControlType::Button: return UIA_ButtonControlTypeId;
    case ControlType::ListItem: return UIA_ListItemControlTypeId;
    case ControlType::Slider: return UIA_SliderControlTypeId;
    case ControlType::Text: return UIA_TextControlTypeId;
    case ControlType::ProgressBar: return UIA_ProgressBarControlTypeId;
    case ControlType::Window: return UIA_WindowControlTypeId;
    case ControlType::Dialog: return UIA_WindowControlTypeId;
    case ControlType::Document: return UIA_DocumentControlTypeId;
    case ControlType::Edit: return UIA_EditControlTypeId;
    }
    return UIA_CustomControlTypeId;
}

long toUiaLiveSetting(LiveSetting setting) noexcept {
    switch (setting) {
    case LiveSetting::Polite: return 1;    // Polite
    case LiveSetting::Assertive: return 2; // Assertive
    case LiveSetting::Off:
    default: return 0;                     // Off
    }
}

HRESULT setVariantBstr(VARIANT* out, const std::wstring& text) noexcept {
    BSTR bstr = SysAllocStringLen(text.c_str(), static_cast<UINT>(text.size()));
    if (!bstr) return E_OUTOFMEMORY;
    out->vt = VT_BSTR;
    out->bstrVal = bstr;
    return S_OK;
}

void setVariantBool(VARIANT* out, bool value) noexcept {
    out->vt = VT_BOOL;
    out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
}

void setVariantI4(VARIANT* out, long value) noexcept {
    out->vt = VT_I4;
    out->lVal = value;
}

struct PendingUiaAction {
    enum class Kind : uint8_t { Invoke, SetFocus };
    Kind kind = Kind::Invoke;
    SemanticNode node{};
    std::wstring automationId;
};

}  // namespace

class IslandUiaRootProvider;
class IslandUiaNodeProvider;

struct IslandUiaHost::SharedState {
    std::mutex mutex;
    bool disconnected = false;
    HWND hwnd = nullptr;
    DWORD uiThreadId = 0;
    UINT asyncDispatchMessage = IslandUiaHost::kDefaultAsyncDispatchMessage;
    SemanticTree tree{};
    std::wstring focusedAutomationId;
    IslandUiaCallbacks callbacks{};
    std::deque<PendingUiaAction> pendingActions;
    IslandUiaRootProvider* rootProvider = nullptr;
    std::unordered_map<std::wstring, IslandUiaNodeProvider*> nodeProviders;

    IslandUiaRootProvider* ensureRootProviderLocked(const std::shared_ptr<SharedState>& self);
    IslandUiaNodeProvider* ensureNodeProviderLocked(const std::shared_ptr<SharedState>& self,
                                                    const std::wstring& automationId);
    void enqueueActionLocked(PendingUiaAction action);
};

class IslandUiaNodeProvider final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragment,
      public IInvokeProvider,
      public IRangeValueProvider {
public:
    IslandUiaNodeProvider(std::shared_ptr<IslandUiaHost::SharedState> state, std::wstring automationId)
        : state_(std::move(state)), automationId_(std::move(automationId)) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IRawElementProviderSimple))) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (IsEqualIID(riid, __uuidof(IRawElementProviderFragment))) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (IsEqualIID(riid, __uuidof(IInvokeProvider))) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else if (IsEqualIID(riid, __uuidof(IRangeValueProvider))) {
            *ppv = static_cast<IRangeValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        SemanticNode node{};
        if (!tryCopyNode(node)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (patternId == UIA_InvokePatternId && node.invokable) {
            *pRetVal = static_cast<IInvokeProvider*>(this);
            AddRef();
        } else if (patternId == UIA_RangeValuePatternId && node.controlType == ControlType::Slider) {
            *pRetVal = static_cast<IRangeValueProvider*>(this);
            AddRef();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        SemanticNode node{};
        bool hasFocus = false;
        if (!tryCopyNode(node, &hasFocus)) return UIA_E_ELEMENTNOTAVAILABLE;

        switch (propertyId) {
        case UIA_NamePropertyId:
            return setVariantBstr(pRetVal, node.name);
        case UIA_AutomationIdPropertyId:
            return setVariantBstr(pRetVal, node.automationId);
        case UIA_HelpTextPropertyId:
            if (!node.helpText.empty()) return setVariantBstr(pRetVal, node.helpText);
            return S_OK;
        case UIA_ValueValuePropertyId:
            if (!node.valueText.empty()) return setVariantBstr(pRetVal, node.valueText);
            return S_OK;
        case UIA_LiveSettingPropertyId:
            setVariantI4(pRetVal, toUiaLiveSetting(node.liveSetting));
            return S_OK;
        case UIA_ControlTypePropertyId:
            setVariantI4(pRetVal, static_cast<long>(toUiaControlType(node.controlType)));
            return S_OK;
        case UIA_IsEnabledPropertyId:
            setVariantBool(pRetVal, node.enabled);
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            setVariantBool(pRetVal, node.offscreen);
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            setVariantBool(pRetVal, node.focusable && node.enabled);
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            setVariantBool(pRetVal, hasFocus);
            return S_OK;
        case UIA_IsContentElementPropertyId:
        case UIA_IsControlElementPropertyId:
            setVariantBool(pRetVal, true);
            return S_OK;
        case UIA_IsInvokePatternAvailablePropertyId:
            setVariantBool(pRetVal, node.invokable);
            return S_OK;
        case UIA_IsRangeValuePatternAvailablePropertyId:
            setVariantBool(pRetVal, node.controlType == ControlType::Slider);
            return S_OK;
        case UIA_RangeValueValuePropertyId: pRetVal->vt = VT_R8; pRetVal->dblVal = node.rangeValue; return S_OK;
        case UIA_RangeValueMinimumPropertyId: pRetVal->vt = VT_R8; pRetVal->dblVal = node.rangeMin; return S_OK;
        case UIA_RangeValueMaximumPropertyId: pRetVal->vt = VT_R8; pRetVal->dblVal = node.rangeMax; return S_OK;
        default:
            return S_OK;
        }
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction,
                                       IRawElementProviderFragment** pRetVal) override;

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        SemanticNode node{};
        if (!tryCopyNode(node)) return UIA_E_ELEMENTNOTAVAILABLE;

        SAFEARRAY* psa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!psa) return E_OUTOFMEMORY;
        LONG idx0 = 0;
        LONG idx1 = 1;
        int32_t id0 = UiaAppendRuntimeId;
        int32_t id1 = node.runtimeId;
        HRESULT hr = SafeArrayPutElement(psa, &idx0, &id0);
        if (SUCCEEDED(hr)) {
            hr = SafeArrayPutElement(psa, &idx1, &id1);
        }
        if (FAILED(hr)) {
            SafeArrayDestroy(psa);
            return hr;
        }
        *pRetVal = psa;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        SemanticNode node{};
        if (!tryCopyNode(node)) return UIA_E_ELEMENTNOTAVAILABLE;
        pRetVal->left = node.bounds.left;
        pRetVal->top = node.bounds.top;
        pRetVal->width = node.bounds.width;
        pRetVal->height = node.bounds.height;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override {
        std::function<void(const std::wstring&)> directFocus;
        std::wstring targetId;
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
            const auto* node = state_->tree.findByAutomationId(automationId_);
            if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
            if (!node->isNavigable()) return E_FAIL;
            targetId = node->automationId;
            if (GetCurrentThreadId() == state_->uiThreadId && state_->callbacks.onSetFocus) {
                directFocus = state_->callbacks.onSetFocus;
            } else {
                PendingUiaAction act{};
                act.kind = PendingUiaAction::Kind::SetFocus;
                act.automationId = targetId;
                state_->enqueueActionLocked(std::move(act));
            }
        }
        if (directFocus) {
            directFocus(targetId);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override;

    // IInvokeProvider
    HRESULT STDMETHODCALLTYPE SetValue(double value) override {
        if (!std::isfinite(value)) return E_INVALIDARG;
        std::function<void(const SemanticNode&)> directInvoke;
        SemanticNode targetNode;
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
            const auto* node = state_->tree.findByAutomationId(automationId_);
            if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
            if (!node->enabled || node->controlType != ControlType::Slider) return UIA_E_ELEMENTNOTENABLED;
            if (value < node->rangeMin || value > node->rangeMax) return E_INVALIDARG;
            targetNode = *node; targetNode.rangeValue = value; targetNode.rangeValueAction = true;
            if (GetCurrentThreadId() == state_->uiThreadId && state_->callbacks.onInvoke) directInvoke = state_->callbacks.onInvoke;
            else { PendingUiaAction action; action.node = targetNode; state_->enqueueActionLocked(std::move(action)); }
        }
        if (directInvoke) directInvoke(targetNode);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* value) override { return rangeProperty(value, 0); }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* value) override { return rangeProperty(value, 1); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* value) override { return rangeProperty(value, 2); }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* value) override { if (!value) return E_POINTER; *value = 1.; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* value) override { if (!value) return E_POINTER; *value = 5.; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* value) override {
        if (!value) return E_POINTER; SemanticNode node; if (!tryCopyNode(node)) return UIA_E_ELEMENTNOTAVAILABLE; *value = !node.enabled; return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Invoke() override {
        std::function<void(const SemanticNode&)> directInvoke;
        SemanticNode targetNode{};
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
            const auto* node = state_->tree.findByAutomationId(automationId_);
            if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
            if (!node->enabled || !node->invokable) return UIA_E_ELEMENTNOTENABLED;
            targetNode = *node;
            if (GetCurrentThreadId() == state_->uiThreadId && state_->callbacks.onInvoke) {
                directInvoke = state_->callbacks.onInvoke;
            } else {
                PendingUiaAction act{};
                act.kind = PendingUiaAction::Kind::Invoke;
                act.node = targetNode;
                state_->enqueueActionLocked(std::move(act));
            }
        }
        if (directInvoke) {
            directInvoke(targetNode);
        }
        return S_OK;
    }

private:
    HRESULT rangeProperty(double* value, int property) const {
        if (!value) return E_POINTER; SemanticNode node; if (!tryCopyNode(node)) return UIA_E_ELEMENTNOTAVAILABLE;
        *value = property == 0 ? node.rangeValue : property == 1 ? node.rangeMin : node.rangeMax; return S_OK;
    }
    ~IslandUiaNodeProvider() = default;

    bool tryCopyNode(SemanticNode& outNode, bool* outHasFocus = nullptr) const noexcept {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return false;
        const auto* found = state_->tree.findByAutomationId(automationId_);
        if (!found) return false;
        outNode = *found;
        if (outHasFocus) {
            *outHasFocus = !state_->focusedAutomationId.empty() &&
                           state_->focusedAutomationId == automationId_;
        }
        return true;
    }

    std::atomic<ULONG> refCount_{1};
    std::shared_ptr<IslandUiaHost::SharedState> state_;
    std::wstring automationId_;
};

class IslandUiaRootProvider final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragment,
      public IRawElementProviderFragmentRoot {
public:
    explicit IslandUiaRootProvider(std::shared_ptr<IslandUiaHost::SharedState> state)
        : state_(std::move(state)) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IRawElementProviderSimple))) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (IsEqualIID(riid, __uuidof(IRawElementProviderFragment))) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (IsEqualIID(riid, __uuidof(IRawElementProviderFragmentRoot))) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID /*patternId*/, IUnknown** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        SemanticNode root{};
        bool hasRootFocus = false;
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
            root = state_->tree.root;
            hasRootFocus = state_->focusedAutomationId.empty() &&
                           state_->hwnd && ::GetFocus() == state_->hwnd;
        }

        switch (propertyId) {
        case UIA_NamePropertyId:
            return setVariantBstr(pRetVal, root.name);
        case UIA_AutomationIdPropertyId:
            return setVariantBstr(pRetVal, root.automationId);
        case UIA_HelpTextPropertyId:
            if (!root.helpText.empty()) return setVariantBstr(pRetVal, root.helpText);
            return S_OK;
        case UIA_LiveSettingPropertyId:
            setVariantI4(pRetVal, toUiaLiveSetting(root.liveSetting));
            return S_OK;
        case UIA_ControlTypePropertyId:
            setVariantI4(pRetVal, static_cast<long>(toUiaControlType(root.controlType)));
            return S_OK;
        case UIA_IsEnabledPropertyId:
            setVariantBool(pRetVal, root.enabled);
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            setVariantBool(pRetVal, root.offscreen);
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            setVariantBool(pRetVal, root.focusable);
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            setVariantBool(pRetVal, hasRootFocus);
            return S_OK;
        case UIA_IsContentElementPropertyId:
        case UIA_IsControlElementPropertyId:
            setVariantBool(pRetVal, true);
            return S_OK;
        default:
            return S_OK;
        }
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        HWND hwnd = nullptr;
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected || !state_->hwnd) return UIA_E_ELEMENTNOTAVAILABLE;
            hwnd = state_->hwnd;
        }
        return UiaHostProviderFromHwnd(hwnd, pRetVal);
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction,
                                       IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        if (state_->tree.nodes.empty()) return S_OK;

        if (direction == NavigateDirection_FirstChild) {
            auto* child = state_->ensureNodeProviderLocked(state_, state_->tree.nodes.front().automationId);
            if (!child) return E_OUTOFMEMORY;
            child->AddRef();
            *pRetVal = static_cast<IRawElementProviderFragment*>(child);
            return S_OK;
        }
        if (direction == NavigateDirection_LastChild) {
            auto* child = state_->ensureNodeProviderLocked(state_, state_->tree.nodes.back().automationId);
            if (!child) return E_OUTOFMEMORY;
            child->AddRef();
            *pRetVal = static_cast<IRawElementProviderFragment*>(child);
            return S_OK;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        // Fragment root hosted by an HWND returns nullptr so UIA uses the HWND runtime ID.
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        pRetVal->left = state_->tree.root.bounds.left;
        pRetVal->top = state_->tree.root.bounds.top;
        pRetVal->width = state_->tree.root.bounds.width;
        pRetVal->height = state_->tree.root.bounds.height;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override {
        std::function<void(const std::wstring&)> directFocus;
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
            if (GetCurrentThreadId() == state_->uiThreadId && state_->callbacks.onSetFocus) {
                directFocus = state_->callbacks.onSetFocus;
            } else {
                PendingUiaAction act{};
                act.kind = PendingUiaAction::Kind::SetFocus;
                state_->enqueueActionLocked(std::move(act));
            }
        }
        if (directFocus) {
            directFocus(L"");
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        AddRef();
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(this);
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y,
                                                       IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        if (const auto* hit = state_->tree.hitTestScreenPoint(x, y)) {
            auto* child = state_->ensureNodeProviderLocked(state_, hit->automationId);
            if (!child) return E_OUTOFMEMORY;
            child->AddRef();
            *pRetVal = static_cast<IRawElementProviderFragment*>(child);
            return S_OK;
        }
        if (state_->tree.root.bounds.contains(x, y)) {
            AddRef();
            *pRetVal = static_cast<IRawElementProviderFragment*>(this);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->focusedAutomationId.empty() &&
            state_->tree.findByAutomationId(state_->focusedAutomationId) != nullptr) {
            auto* child = state_->ensureNodeProviderLocked(state_, state_->focusedAutomationId);
            if (!child) return E_OUTOFMEMORY;
            child->AddRef();
            *pRetVal = static_cast<IRawElementProviderFragment*>(child);
            return S_OK;
        }
        AddRef();
        *pRetVal = static_cast<IRawElementProviderFragment*>(this);
        return S_OK;
    }

private:
    ~IslandUiaRootProvider() = default;

    std::atomic<ULONG> refCount_{1};
    std::shared_ptr<IslandUiaHost::SharedState> state_;
};

HRESULT STDMETHODCALLTYPE IslandUiaNodeProvider::Navigate(NavigateDirection direction,
                                                          IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    std::scoped_lock lock(state_->mutex);
    if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;

    const auto idx = state_->tree.indexOfAutomationId(automationId_);
    if (!idx) return UIA_E_ELEMENTNOTAVAILABLE;

    if (direction == NavigateDirection_Parent) {
        auto* root = state_->ensureRootProviderLocked(state_);
        if (!root) return E_OUTOFMEMORY;
        root->AddRef();
        *pRetVal = static_cast<IRawElementProviderFragment*>(root);
        return S_OK;
    }
    if (direction == NavigateDirection_NextSibling) {
        if (*idx + 1 >= state_->tree.nodes.size()) return S_OK;
        auto* next = state_->ensureNodeProviderLocked(state_, state_->tree.nodes[*idx + 1].automationId);
        if (!next) return E_OUTOFMEMORY;
        next->AddRef();
        *pRetVal = static_cast<IRawElementProviderFragment*>(next);
        return S_OK;
    }
    if (direction == NavigateDirection_PreviousSibling) {
        if (*idx == 0) return S_OK;
        auto* prev = state_->ensureNodeProviderLocked(state_, state_->tree.nodes[*idx - 1].automationId);
        if (!prev) return E_OUTOFMEMORY;
        prev->AddRef();
        *pRetVal = static_cast<IRawElementProviderFragment*>(prev);
        return S_OK;
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE IslandUiaNodeProvider::get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    std::scoped_lock lock(state_->mutex);
    if (state_->disconnected) return UIA_E_ELEMENTNOTAVAILABLE;
    auto* root = state_->ensureRootProviderLocked(state_);
    if (!root) return E_OUTOFMEMORY;
    root->AddRef();
    *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(root);
    return S_OK;
}

IslandUiaRootProvider* IslandUiaHost::SharedState::ensureRootProviderLocked(
    const std::shared_ptr<SharedState>& self) {
    if (disconnected) return nullptr;
    if (!rootProvider) {
        rootProvider = new (std::nothrow) IslandUiaRootProvider(self);
    }
    return rootProvider;
}

IslandUiaNodeProvider* IslandUiaHost::SharedState::ensureNodeProviderLocked(
    const std::shared_ptr<SharedState>& self,
    const std::wstring& automationId) {
    if (disconnected || automationId.empty()) return nullptr;
    auto it = nodeProviders.find(automationId);
    if (it != nodeProviders.end()) return it->second;
    auto* created = new (std::nothrow) IslandUiaNodeProvider(self, automationId);
    if (!created) return nullptr;
    nodeProviders.emplace(automationId, created);
    return created;
}

void IslandUiaHost::SharedState::enqueueActionLocked(PendingUiaAction action) {
    if (disconnected || !hwnd) return;
    pendingActions.push_back(std::move(action));
    PostMessageW(hwnd, asyncDispatchMessage, 0, 0);
}

IslandUiaHost::IslandUiaHost(HWND hwnd,
                             IslandUiaCallbacks callbacks,
                             UINT asyncDispatchMessage)
    : state_(std::make_shared<SharedState>()) {
    state_->hwnd = hwnd;
    state_->uiThreadId = GetCurrentThreadId();
    state_->asyncDispatchMessage = asyncDispatchMessage;
    state_->callbacks = std::move(callbacks);
}

IslandUiaHost::~IslandUiaHost() {
    disconnect();
}

void IslandUiaHost::syncState(const IslandAccessibilitySnapshot& snapshot,
                              const std::wstring& focusedAutomationId,
                              bool emitEvents) {
    syncTree(buildSemanticTree(snapshot), focusedAutomationId, emitEvents);
}

void IslandUiaHost::syncTree(SemanticTree nextTree,
                             const std::wstring& focusedAutomationId,
                             bool emitEvents) {
    std::vector<IslandUiaNodeProvider*> removedProviders;
    IslandUiaRootProvider* rootToNotify = nullptr;
    IRawElementProviderSimple* focusToNotify = nullptr;
    bool structureChanged = false;
    bool focusChanged = false;

    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return;

        structureChanged = !state_->tree.structureEquals(nextTree);
        focusChanged = (state_->focusedAutomationId != focusedAutomationId);

        std::unordered_set<std::wstring> activeIds;
        activeIds.reserve(nextTree.nodes.size());
        for (const auto& node : nextTree.nodes) {
            activeIds.insert(node.automationId);
        }
        for (auto it = state_->nodeProviders.begin(); it != state_->nodeProviders.end(); ) {
            if (activeIds.find(it->first) == activeIds.end()) {
                removedProviders.push_back(it->second);
                it = state_->nodeProviders.erase(it);
            } else {
                ++it;
            }
        }

        state_->tree = std::move(nextTree);
        state_->focusedAutomationId = focusedAutomationId;

        if (emitEvents && UiaClientsAreListening()) {
            if (structureChanged && state_->rootProvider) {
                rootToNotify = state_->rootProvider;
                rootToNotify->AddRef();
            }
            if (focusChanged && !state_->focusedAutomationId.empty() &&
                state_->tree.findByAutomationId(state_->focusedAutomationId) != nullptr) {
                if (auto* child = state_->ensureNodeProviderLocked(state_, state_->focusedAutomationId)) {
                    child->AddRef();
                    focusToNotify = static_cast<IRawElementProviderSimple*>(child);
                }
            }
        }
    }

    for (auto* removed : removedProviders) {
        UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(removed));
        removed->Release();
    }
    if (rootToNotify) {
        UiaRaiseStructureChangedEvent(
            static_cast<IRawElementProviderSimple*>(rootToNotify),
            StructureChangeType_ChildrenInvalidated,
            nullptr,
            0);
        rootToNotify->Release();
    }
    if (focusToNotify) {
        UiaRaiseAutomationEvent(focusToNotify, UIA_AutomationFocusChangedEventId);
        focusToNotify->Release();
    }
}

void IslandUiaHost::announceLiveRegion(const std::wstring& message, LiveSetting setting) {
    if (message.empty()) return;
    IslandUiaRootProvider* root = nullptr;
    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return;
        state_->tree.root.liveSetting = setting;
        state_->tree.root.helpText = message;
        if (!UiaClientsAreListening()) return;
        root = state_->ensureRootProviderLocked(state_);
        if (root) root->AddRef();
    }
    if (root) {
        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(root), UIA_LiveRegionChangedEventId);
        root->Release();
    }
}

std::optional<LRESULT> IslandUiaHost::handleGetObject(WPARAM wParam, LPARAM lParam) {
    if (static_cast<long>(lParam) != static_cast<long>(UiaRootObjectId)) {
        return std::nullopt;
    }
    HWND hwnd = nullptr;
    IslandUiaRootProvider* root = nullptr;
    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected || !state_->hwnd) return std::nullopt;
        hwnd = state_->hwnd;
        root = state_->ensureRootProviderLocked(state_);
        if (!root) return std::nullopt;
        root->AddRef();
    }
    const LRESULT result = UiaReturnRawElementProvider(
        hwnd, wParam, lParam, static_cast<IRawElementProviderSimple*>(root));
    root->Release();
    return result;
}

void IslandUiaHost::drainPendingActions() {
    std::deque<PendingUiaAction> batch;
    IslandUiaCallbacks callbacksCopy{};
    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected || state_->pendingActions.empty()) return;
        batch.swap(state_->pendingActions);
        callbacksCopy = state_->callbacks;
    }
    for (const auto& act : batch) {
        if (act.kind == PendingUiaAction::Kind::Invoke) {
            if (callbacksCopy.onInvoke) callbacksCopy.onInvoke(act.node);
        } else if (act.kind == PendingUiaAction::Kind::SetFocus) {
            if (callbacksCopy.onSetFocus) callbacksCopy.onSetFocus(act.automationId);
        }
    }
}

void IslandUiaHost::notifyFocusChanged() {
    if (!UiaClientsAreListening()) return;
    IRawElementProviderSimple* target = nullptr;
    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return;
        if (!state_->focusedAutomationId.empty() &&
            state_->tree.findByAutomationId(state_->focusedAutomationId) != nullptr) {
            if (auto* child = state_->ensureNodeProviderLocked(state_, state_->focusedAutomationId)) {
                child->AddRef();
                target = static_cast<IRawElementProviderSimple*>(child);
            }
        } else if (state_->rootProvider) {
            state_->rootProvider->AddRef();
            target = static_cast<IRawElementProviderSimple*>(state_->rootProvider);
        }
    }
    if (target) {
        UiaRaiseAutomationEvent(target, UIA_AutomationFocusChangedEventId);
        target->Release();
    }
}

void IslandUiaHost::disconnect() noexcept {
    IslandUiaRootProvider* root = nullptr;
    std::vector<IslandUiaNodeProvider*> children;
    {
        std::scoped_lock lock(state_->mutex);
        if (state_->disconnected) return;
        state_->disconnected = true;
        state_->hwnd = nullptr;
        state_->callbacks = {};
        state_->pendingActions.clear();
        state_->focusedAutomationId.clear();
        root = std::exchange(state_->rootProvider, nullptr);
        children.reserve(state_->nodeProviders.size());
        for (auto& entry : state_->nodeProviders) {
            children.push_back(entry.second);
        }
        state_->nodeProviders.clear();
    }

    for (auto* child : children) {
        UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(child));
        child->Release();
    }
    if (root) {
        UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(root));
        root->Release();
    }
}

bool IslandUiaHost::isDisconnected() const noexcept {
    std::scoped_lock lock(state_->mutex);
    return state_->disconnected;
}

IRawElementProviderSimple* IslandUiaHost::acquireRootProviderForTest() {
    std::scoped_lock lock(state_->mutex);
    if (state_->disconnected) return nullptr;
    auto* root = state_->ensureRootProviderLocked(state_);
    if (!root) return nullptr;
    root->AddRef();
    return static_cast<IRawElementProviderSimple*>(root);
}

}  // namespace island::accessibility
#endif
