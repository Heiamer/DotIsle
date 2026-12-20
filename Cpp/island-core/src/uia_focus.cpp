#include "uia_focus.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

#ifdef _WIN32
#include <ole2.h>
#include <oleauto.h>
#include <unordered_map>
#include <unordered_set>
#include <wrl/client.h>
#endif

namespace island::a11y {

bool isSurfaceFocusable(SurfaceKind kind) noexcept {
    switch (kind) {
    case SurfaceKind::BottomOsd:
    case SurfaceKind::UpdaterOverlay:
        return false;
    case SurfaceKind::MainIsland:
    case SurfaceKind::TaskbarStrip:
    case SurfaceKind::SideDock:
    case SurfaceKind::DesktopWidget:
    case SurfaceKind::ConsentDialog:
        return true;
    }
    return false;
}

std::wstring localizedControlTypeForRole(A11yRole role) {
    switch (role) {
    case A11yRole::Window:
        return L"窗口";
    case A11yRole::Pane:
        return L"面板";
    case A11yRole::Group:
        return L"分组";
    case A11yRole::Button:
        return L"按钮";
    case A11yRole::ToggleButton:
        return L"切换按钮";
    case A11yRole::Slider:
        return L"滑块";
    case A11yRole::Document:
        return L"文档";
    case A11yRole::StatusBar:
        return L"状态栏";
    case A11yRole::ProgressBar:
        return L"进度条";
    case A11yRole::Text:
        return L"文本";
    }
    return L"控件";
}

ScreenRect dipRectToScreen(const DipRect& dip, float dpiScale, int screenOriginX, int screenOriginY) noexcept {
    if (dip.empty()) return {};
    const double scale = dpiScale > 0.f ? static_cast<double>(dpiScale) : 1.0;
    return ScreenRect{static_cast<double>(screenOriginX) + static_cast<double>(dip.left) * scale,
                      static_cast<double>(screenOriginY) + static_cast<double>(dip.top) * scale,
                      static_cast<double>(dip.width) * scale, static_cast<double>(dip.height) * scale};
}

FocusRingStyle resolveFocusRingStyle(bool highContrast, bool reducedMotion, uint32_t highContrastHighlightRgb,
                                     uint32_t highContrastWindowRgb) noexcept {
    FocusRingStyle style{};
    style.highContrast = highContrast;
    style.reducedMotion = reducedMotion;
    if (highContrast) {
        style.outerColorRgb = highContrastWindowRgb & 0xFFFFFFu;
        style.outerAlpha = 1.0f;
        style.outerStrokeDip = 2.5f;
        style.innerColorRgb = highContrastHighlightRgb & 0xFFFFFFu;
        style.innerAlpha = 1.0f;
        style.innerStrokeDip = 2.5f;
        style.outsetDip = 2.5f;
    } else {
        style.outerColorRgb = 0x0B1220u;
        style.outerAlpha = 0.96f;
        style.outerStrokeDip = 2.0f;
        style.innerColorRgb = 0x38BDF8u;
        style.innerAlpha = 1.0f;
        style.innerStrokeDip = 2.0f;
        style.outsetDip = 2.0f;
    }
    return style;
}

namespace {
struct FocusRingStyleCache {
    std::mutex mu;
    FocusRingStyle value{};
    std::atomic<bool> initialized{false};
};

FocusRingStyleCache& focusRingCache() noexcept {
    static FocusRingStyleCache cache;
    return cache;
}
} // namespace

FocusRingStyle refreshSystemFocusRingStyle() noexcept {
#ifdef _WIN32
    const auto fresh = querySystemFocusRingStyle();
#else
    const auto fresh = resolveFocusRingStyle(false, false);
#endif
    auto& cache = focusRingCache();
    std::scoped_lock lock(cache.mu);
    cache.value = fresh;
    cache.initialized.store(true, std::memory_order_release);
    return fresh;
}

FocusRingStyle cachedSystemFocusRingStyle() noexcept {
    auto& cache = focusRingCache();
    if (!cache.initialized.load(std::memory_order_acquire)) {
        return refreshSystemFocusRingStyle();
    }
    std::scoped_lock lock(cache.mu);
    return cache.value;
}

bool hasUiaClientsListening() noexcept {
#ifdef _WIN32
    return UiaClientsAreListening() != FALSE;
#else
    return false;
#endif
}

void FocusManager::rebuildFocusableList() {
    focusableIndices_.clear();
    for (size_t i = 0; i < nodes_.size(); ++i) {
        if (nodes_[i].isKeyboardFocusable()) {
            focusableIndices_.push_back(i);
        }
    }
    if (focusableIndices_.empty()) {
        focusedId_.clear();
        return;
    }
    if (!focusedId_.empty()) {
        const bool stillValid =
            std::ranges::any_of(focusableIndices_, [&](size_t idx) { return nodes_[idx].id == focusedId_; });
        if (!stillValid) {
            focusedId_ = active_ ? nodes_[focusableIndices_.front()].id : std::wstring{};
        }
    } else if (active_) {
        focusedId_ = nodes_[focusableIndices_.front()].id;
    }
}

void FocusManager::syncNodes(const std::vector<A11yNode>& nodes) {
    nodes_ = nodes;
    rebuildFocusableList();
}

bool FocusManager::enterFocusMode(std::wstring_view preferredId) {
    if (focusableIndices_.empty()) {
        active_ = false;
        focusedId_.clear();
        return false;
    }
    active_ = true;
    if (!preferredId.empty()) {
        for (size_t idx : focusableIndices_) {
            if (nodes_[idx].id == preferredId) {
                focusedId_ = nodes_[idx].id;
                return true;
            }
        }
    }
    if (!focusedId_.empty()) {
        const bool stillValid =
            std::ranges::any_of(focusableIndices_, [&](size_t idx) { return nodes_[idx].id == focusedId_; });
        if (stillValid) return true;
    }
    focusedId_ = nodes_[focusableIndices_.front()].id;
    return true;
}

bool FocusManager::exitFocusMode() {
    const bool wasActive = active_;
    active_ = false;
    focusedId_.clear();
    return wasActive;
}

bool FocusManager::setFocusById(std::wstring_view id) {
    for (size_t idx : focusableIndices_) {
        if (nodes_[idx].id == id) {
            active_ = true;
            focusedId_ = nodes_[idx].id;
            return true;
        }
    }
    return false;
}

bool FocusManager::moveBy(int delta) {
    if (focusableIndices_.empty()) return false;
    if (!active_) {
        active_ = true;
        focusedId_ = (delta < 0) ? nodes_[focusableIndices_.back()].id : nodes_[focusableIndices_.front()].id;
        return true;
    }
    int currentPos = -1;
    for (size_t i = 0; i < focusableIndices_.size(); ++i) {
        if (nodes_[focusableIndices_[i]].id == focusedId_) {
            currentPos = static_cast<int>(i);
            break;
        }
    }
    const int count = static_cast<int>(focusableIndices_.size());
    if (currentPos < 0) {
        focusedId_ = nodes_[focusableIndices_.front()].id;
        return true;
    }
    int nextPos = (currentPos + delta) % count;
    if (nextPos < 0) nextPos += count;
    const std::wstring& nextId = nodes_[focusableIndices_[static_cast<size_t>(nextPos)]].id;
    const bool changed = (nextId != focusedId_);
    focusedId_ = nextId;
    return changed || count == 1;
}

FocusActionResult FocusManager::handleKey(KeyAction action) {
    FocusActionResult result{};
    switch (action) {
    case KeyAction::None:
        return result;
    case KeyAction::Escape:
        result.handled = true;
        result.exitedFocusMode = exitFocusMode();
        result.focusChanged = result.exitedFocusMode;
        return result;
    case KeyAction::Tab:
    case KeyAction::Next:
        result.handled = !focusableIndices_.empty();
        result.focusChanged = moveBy(1);
        return result;
    case KeyAction::ShiftTab:
    case KeyAction::Prev:
        result.handled = !focusableIndices_.empty();
        result.focusChanged = moveBy(-1);
        return result;
    case KeyAction::Home:
        if (!focusableIndices_.empty()) {
            const std::wstring& firstId = nodes_[focusableIndices_.front()].id;
            result.handled = true;
            result.focusChanged = (!active_ || focusedId_ != firstId);
            active_ = true;
            focusedId_ = firstId;
        }
        return result;
    case KeyAction::End:
        if (!focusableIndices_.empty()) {
            const std::wstring& lastId = nodes_[focusableIndices_.back()].id;
            result.handled = true;
            result.focusChanged = (!active_ || focusedId_ != lastId);
            active_ = true;
            focusedId_ = lastId;
        }
        return result;
    case KeyAction::Activate:
        if (auto cur = focusedNode()) {
            result.handled = true;
            result.activatedId = cur->id;
        }
        return result;
    case KeyAction::Increment:
    case KeyAction::Decrement:
        if (auto cur = focusedNode(); cur && (cur->patterns & kPatternRangeValue) != 0) {
            const double step = cur->rangeStep > 0.0 ? cur->rangeStep : 5.0;
            const double delta = (action == KeyAction::Increment) ? step : -step;
            const double clamped = std::clamp(cur->rangeValue + delta, cur->rangeMin, cur->rangeMax);
            for (auto& node : nodes_) {
                if (node.id == cur->id) {
                    node.rangeValue = clamped;
                    break;
                }
            }
            result.handled = true;
            result.rangeAdjustedId = cur->id;
            result.newRangeValue = clamped;
        }
        return result;
    }
    return result;
}

std::optional<A11yNode> FocusManager::focusedNode() const {
    if (!active_ || focusedId_.empty()) return std::nullopt;
    for (size_t idx : focusableIndices_) {
        if (nodes_[idx].id == focusedId_) {
            return nodes_[idx];
        }
    }
    return std::nullopt;
}

FocusHandoffCoordinator::HandoffDecision
FocusHandoffCoordinator::cycleNext(const std::vector<CandidateSurface>& candidates, uintptr_t currentForegroundWindow) {
    std::vector<CandidateSurface> eligible;
    eligible.reserve(candidates.size());
    for (const auto& c : candidates) {
        if (c.visible && c.windowHandle != 0 && isSurfaceFocusable(c.kind)) {
            eligible.push_back(c);
        }
    }
    if (eligible.empty()) {
        return {};
    }

    auto isOwnWindow = [&](uintptr_t hwnd) {
        return std::ranges::any_of(
            candidates, [&](const CandidateSurface& c) { return c.windowHandle != 0 && c.windowHandle == hwnd; });
    };

    if (!active_ && currentForegroundWindow != 0 && !isOwnWindow(currentForegroundWindow)) {
        previousForeground_ = currentForegroundWindow;
    }

    size_t targetIdx = 0;
    if (active_ && activeWindow_ != 0) {
        for (size_t i = 0; i < eligible.size(); ++i) {
            if (eligible[i].windowHandle == activeWindow_) {
                targetIdx = (i + 1) % eligible.size();
                break;
            }
        }
    }

    active_ = true;
    activeWindow_ = eligible[targetIdx].windowHandle;
    return HandoffDecision{true, eligible[targetIdx].kind, activeWindow_};
}

uintptr_t FocusHandoffCoordinator::exitFocusMode(bool restorePrevious) noexcept {
    active_ = false;
    activeWindow_ = 0;
    const uintptr_t prev = previousForeground_;
    if (restorePrevious) {
        previousForeground_ = 0;
        return prev;
    }
    previousForeground_ = 0;
    return 0;
}

void FocusHandoffCoordinator::onExternalFocusLost(uintptr_t newForegroundWindow,
                                                  const std::vector<uintptr_t>& ownWindows) noexcept {
    if (!active_) return;
    const bool stillOwn = newForegroundWindow != 0 &&
                          std::ranges::any_of(ownWindows, [&](uintptr_t h) { return h == newForegroundWindow; });
    if (!stillOwn) {
        active_ = false;
        activeWindow_ = 0;
        previousForeground_ = 0;
    }
}

std::optional<std::wstring> NotificationTracker::nextAnnouncement(std::wstring_view title, std::wstring_view detail,
                                                                  std::wstring_view value) {
    std::wstring combined;
    auto appendPart = [&](std::wstring_view part) {
        if (part.empty()) return;
        if (!combined.empty()) combined += L"，";
        combined.append(part);
    };
    appendPart(title);
    appendPart(detail);
    appendPart(value);
    if (combined.empty() || combined == lastAnnouncement_) {
        return std::nullopt;
    }
    lastAnnouncement_ = combined;
    return combined;
}

void SurfaceAccessibilityState::updateSnapshot(A11yTreeSnapshot snapshot) {
    std::scoped_lock lock(mutex_);
    if (!alive_) return;
    snapshot_ = std::move(snapshot);
    focus_.syncNodes(snapshot_.nodes);
}

void SurfaceAccessibilityState::setCallbacks(Callbacks callbacks) {
    std::scoped_lock lock(mutex_);
    callbacks_ = std::move(callbacks);
}

A11yTreeSnapshot SurfaceAccessibilityState::snapshot() const {
    std::scoped_lock lock(mutex_);
    return snapshot_;
}

std::optional<A11yNode> SurfaceAccessibilityState::findNode(std::wstring_view id) const {
    std::scoped_lock lock(mutex_);
    for (const auto& node : snapshot_.nodes) {
        if (node.id == id) return node;
    }
    return std::nullopt;
}

std::optional<A11yNode> SurfaceAccessibilityState::hitTestScreen(double screenX, double screenY) const {
    std::scoped_lock lock(mutex_);
    const float scale = snapshot_.dpiScale > 0.f ? snapshot_.dpiScale : 1.f;
    const float dipX =
        static_cast<float>((screenX - static_cast<double>(snapshot_.screenOriginX)) / static_cast<double>(scale));
    const float dipY =
        static_cast<float>((screenY - static_cast<double>(snapshot_.screenOriginY)) / static_cast<double>(scale));
    for (auto it = snapshot_.nodes.rbegin(); it != snapshot_.nodes.rend(); ++it) {
        if (!it->offscreen && it->bounds.contains(dipX, dipY)) {
            return *it;
        }
    }
    return std::nullopt;
}

bool SurfaceAccessibilityState::enterFocusMode(std::wstring_view preferredId) {
    std::scoped_lock lock(mutex_);
    if (!alive_ || !snapshot_.interactive) return false;
    return focus_.enterFocusMode(preferredId);
}

bool SurfaceAccessibilityState::exitFocusMode() {
    std::scoped_lock lock(mutex_);
    return focus_.exitFocusMode();
}

bool SurfaceAccessibilityState::setFocusById(std::wstring_view id) {
    std::scoped_lock lock(mutex_);
    if (!alive_ || !snapshot_.interactive) return false;
    return focus_.setFocusById(id);
}

FocusActionResult SurfaceAccessibilityState::handleKey(KeyAction action) {
    std::scoped_lock lock(mutex_);
    if (!alive_ || !snapshot_.interactive) return {};
    return focus_.handleKey(action);
}

bool SurfaceAccessibilityState::isFocusActive() const {
    std::scoped_lock lock(mutex_);
    return alive_ && focus_.isActive();
}

std::wstring SurfaceAccessibilityState::focusedId() const {
    std::scoped_lock lock(mutex_);
    return alive_ ? focus_.focusedId() : std::wstring{};
}

std::optional<A11yNode> SurfaceAccessibilityState::focusedNode() const {
    std::scoped_lock lock(mutex_);
    if (!alive_) return std::nullopt;
    return focus_.focusedNode();
}

bool SurfaceAccessibilityState::invokeNode(const std::wstring& id) {
    std::function<bool(const std::wstring&)> cb;
    {
        std::scoped_lock lock(mutex_);
        if (!alive_) return false;
        cb = callbacks_.onInvoke;
    }
    return cb ? cb(id) : false;
}

bool SurfaceAccessibilityState::toggleNode(const std::wstring& id) {
    std::function<bool(const std::wstring&)> cb;
    {
        std::scoped_lock lock(mutex_);
        if (!alive_) return false;
        cb = callbacks_.onToggle ? callbacks_.onToggle : callbacks_.onInvoke;
    }
    return cb ? cb(id) : false;
}

bool SurfaceAccessibilityState::setRangeValue(const std::wstring& id, double value) {
    std::function<bool(const std::wstring&, double)> cb;
    {
        std::scoped_lock lock(mutex_);
        if (!alive_) return false;
        cb = callbacks_.onSetRangeValue;
    }
    return cb ? cb(id, value) : false;
}

bool SurfaceAccessibilityState::requestNodeFocus(const std::wstring& id) {
    std::function<bool(const std::wstring&)> cb;
    {
        std::scoped_lock lock(mutex_);
        if (!alive_ || !snapshot_.interactive) return false;
        if (!focus_.setFocusById(id)) return false;
        cb = callbacks_.onSetFocus;
    }
    if (cb) cb(id);
    return true;
}

void SurfaceAccessibilityState::invalidate() noexcept {
    std::scoped_lock lock(mutex_);
    alive_ = false;
    focus_.exitFocusMode();
    callbacks_ = {};
}

bool SurfaceAccessibilityState::isAlive() const noexcept {
    std::scoped_lock lock(mutex_);
    return alive_;
}

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

CONTROLTYPEID toUiaControlType(A11yRole role) noexcept {
    switch (role) {
    case A11yRole::Window:
        return UIA_WindowControlTypeId;
    case A11yRole::Pane:
        return UIA_PaneControlTypeId;
    case A11yRole::Group:
        return UIA_GroupControlTypeId;
    case A11yRole::Button:
        return UIA_ButtonControlTypeId;
    case A11yRole::ToggleButton:
        return UIA_ButtonControlTypeId;
    case A11yRole::Slider:
        return UIA_SliderControlTypeId;
    case A11yRole::Document:
        return UIA_DocumentControlTypeId;
    case A11yRole::StatusBar:
        return UIA_StatusBarControlTypeId;
    case A11yRole::ProgressBar:
        return UIA_ProgressBarControlTypeId;
    case A11yRole::Text:
        return UIA_TextControlTypeId;
    }
    return UIA_CustomControlTypeId;
}

::ToggleState toUiaToggleState(ToggleValue state) noexcept {
    switch (state) {
    case ToggleValue::On:
        return ToggleState_On;
    case ToggleValue::Indeterminate:
        return ToggleState_Indeterminate;
    case ToggleValue::Off:
    default:
        return ToggleState_Off;
    }
}

uint32_t colorRefToRgb(COLORREF cr) noexcept {
    return (static_cast<uint32_t>(GetRValue(cr)) << 16) | (static_cast<uint32_t>(GetGValue(cr)) << 8) |
           static_cast<uint32_t>(GetBValue(cr));
}

SAFEARRAY* makeRuntimeId(int prefix, int id) {
    SAFEARRAY* arr = SafeArrayCreateVector(VT_I4, 0, 2);
    if (!arr) return nullptr;
    LONG idx0 = 0, idx1 = 1;
    SafeArrayPutElement(arr, &idx0, &prefix);
    SafeArrayPutElement(arr, &idx1, &id);
    return arr;
}

int stableRuntimeChildId(std::wstring_view id) noexcept {
    uint32_t hash = 2166136261u;
    for (wchar_t ch : id) {
        hash ^= static_cast<uint32_t>(ch);
        hash *= 16777619u;
    }
    const int value = static_cast<int>(hash & 0x7FFFFFFFu);
    return value == 0 ? 1 : value;
}

class SurfaceUiaProvider;

class ControlUiaProvider final : public IRawElementProviderSimple,
                                 public IRawElementProviderFragment,
                                 public IInvokeProvider,
                                 public IToggleProvider,
                                 public IRangeValueProvider,
                                 public IValueProvider {
public:
    ControlUiaProvider(HWND hwnd, std::weak_ptr<SurfaceAccessibilityState> state, SurfaceUiaProvider* root,
                       std::wstring nodeId);
    ~ControlUiaProvider();

    void detachRoot() noexcept {
        std::scoped_lock lock(rootMutex_);
        root_ = nullptr;
    }
    const std::wstring& nodeId() const noexcept { return nodeId_; }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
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
    IFACEMETHODIMP GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override;
    IFACEMETHODIMP GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override;
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = makeRuntimeId(UiaAppendRuntimeId, stableRuntimeChildId(nodeId_));
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* pRetVal) override;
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
        *pRetVal = (!node->enabled || node->valueReadOnly) ? TRUE : FALSE;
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
        *pRetVal = node->rangeStep * 2.0;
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
        *pRetVal = SysAllocString(node->value.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }

private:
    ComPtr<SurfaceUiaProvider> lockRoot() noexcept;

    std::atomic<long> refCount_{1};
    HWND hwnd_{};
    std::weak_ptr<SurfaceAccessibilityState> state_;
    mutable std::mutex rootMutex_;
    SurfaceUiaProvider* root_{};
    std::wstring nodeId_;
};

class SurfaceUiaProvider final : public IRawElementProviderSimple,
                                 public IRawElementProviderFragment,
                                 public IRawElementProviderFragmentRoot,
                                 public IValueProvider {
public:
    SurfaceUiaProvider(HWND hwnd, std::weak_ptr<SurfaceAccessibilityState> state)
        : hwnd_(hwnd), state_(std::move(state)) {}

    ~SurfaceUiaProvider() { disconnectChildren(); }

    void disconnectChildren() {
        std::vector<ComPtr<ControlUiaProvider>> toDisconnect;
        {
            std::scoped_lock lock(childrenMutex_);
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
            UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(child.Get()));
        }
    }

    bool tryAddRef() noexcept {
        long current = refCount_.load(std::memory_order_relaxed);
        while (current > 0) {
            if (refCount_.compare_exchange_weak(current, current + 1, std::memory_order_acq_rel,
                                                std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }

    void pruneChildren(const std::unordered_set<std::wstring>& activeIds) {
        std::vector<ComPtr<ControlUiaProvider>> stale;
        {
            std::scoped_lock lock(childrenMutex_);
            for (auto it = children_.begin(); it != children_.end();) {
                if (!activeIds.contains(it->first)) {
                    if (it->second) {
                        it->second->detachRoot();
                        stale.push_back(std::move(it->second));
                    }
                    it = children_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& child : stale) {
            UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(child.Get()));
        }
    }

    ComPtr<ControlUiaProvider> getOrCreateChild(const std::wstring& id) {
        static constexpr size_t kMaxCachedChildren = 256;
        bool needPrune = false;
        {
            std::scoped_lock lock(childrenMutex_);
            auto it = children_.find(id);
            if (it != children_.end()) return it->second;
            needPrune = children_.size() >= kMaxCachedChildren;
        }
        if (needPrune) {
            if (auto state = state_.lock(); state && state->isAlive()) {
                const auto snap = state->snapshot();
                std::unordered_set<std::wstring> activeIds;
                activeIds.reserve(snap.nodes.size() + 1);
                for (const auto& node : snap.nodes) {
                    activeIds.insert(node.id);
                }
                activeIds.insert(id);
                pruneChildren(activeIds);
            }
        }
        std::scoped_lock lock(childrenMutex_);
        auto it = children_.find(id);
        if (it != children_.end()) return it->second;
        ComPtr<ControlUiaProvider> child;
        child.Attach(new ControlUiaProvider(hwnd_, state_, this, id));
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
        if (patternId == UIA_ValuePatternId) {
            auto state = state_.lock();
            if (state && state->isAlive()) {
                auto snap = state->snapshot();
                if (!snap.statusText.empty()) {
                    *pRetVal = static_cast<IValueProvider*>(this);
                    AddRef();
                    return S_OK;
                }
            }
        }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto snap = state->snapshot();
        switch (propertyId) {
        case UIA_NamePropertyId:
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(snap.rootName.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        case UIA_ControlTypePropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = toUiaControlType(snap.rootRole);
            return S_OK;
        case UIA_LocalizedControlTypePropertyId: {
            const auto localized = localizedControlTypeForRole(snap.rootRole);
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(localized.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        case UIA_IsEnabledPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = snap.interactive ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = (snap.interactive && state->isFocusActive() && state->focusedId().empty())
                                   ? VARIANT_TRUE
                                   : VARIANT_FALSE;
            return S_OK;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_LiveSettingPropertyId:
            if (snap.liveStatus) {
                pRetVal->vt = VT_I4;
                pRetVal->lVal = snap.liveAssertive ? Assertive : Polite;
            }
            return S_OK;
        default:
            return S_OK;
        }
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (!hwnd_ || !IsWindow(hwnd_)) {
            *pRetVal = nullptr;
            return S_OK;
        }
        return UiaHostProviderFromHwnd(hwnd_, pRetVal);
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto snap = state->snapshot();
        if (snap.nodes.empty()) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            auto child = getOrCreateChild(snap.nodes.front().id);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
        } else if (direction == NavigateDirection_LastChild) {
            auto child = getOrCreateChild(snap.nodes.back().id);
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
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto snap = state->snapshot();
        if (!snap.rootBounds.empty()) {
            const auto sr = dipRectToScreen(snap.rootBounds, snap.dpiScale, snap.screenOriginX, snap.screenOriginY);
            pRetVal->left = sr.left;
            pRetVal->top = sr.top;
            pRetVal->width = sr.width;
            pRetVal->height = sr.height;
            return S_OK;
        }
        RECT rc{};
        if (hwnd_ && GetWindowRect(hwnd_, &rc)) {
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
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto snap = state->snapshot();
        if (!snap.interactive) return S_FALSE;
        if (hwnd_ && IsWindow(hwnd_)) {
            activateForKeyboardFocus(hwnd_);
        }
        state->enterFocusMode();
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
            auto child = getOrCreateChild(node->id);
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
        if (auto focused = state->focusedNode()) {
            auto child = getOrCreateChild(focused->id);
            *pRetVal = static_cast<IRawElementProviderFragment*>(child.Detach());
            return S_OK;
        }
        return S_OK;
    }

    // IValueProvider (root status text)
    IFACEMETHODIMP SetValue(LPCWSTR) override { return E_NOTIMPL; }
    IFACEMETHODIMP get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        auto state = state_.lock();
        if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto snap = state->snapshot();
        *pRetVal = SysAllocString(snap.statusText.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = TRUE;
        return S_OK;
    }

private:
    std::atomic<long> refCount_{1};
    HWND hwnd_{};
    std::weak_ptr<SurfaceAccessibilityState> state_;
    std::mutex childrenMutex_;
    std::unordered_map<std::wstring, ComPtr<ControlUiaProvider>> children_;
};

ControlUiaProvider::ControlUiaProvider(HWND hwnd, std::weak_ptr<SurfaceAccessibilityState> state,
                                       SurfaceUiaProvider* root, std::wstring nodeId)
    : hwnd_(hwnd), state_(std::move(state)), root_(root), nodeId_(std::move(nodeId)) {}

ControlUiaProvider::~ControlUiaProvider() = default;

ComPtr<SurfaceUiaProvider> ControlUiaProvider::lockRoot() noexcept {
    std::scoped_lock lock(rootMutex_);
    if (!root_ || !root_->tryAddRef()) return {};
    ComPtr<SurfaceUiaProvider> pinned;
    pinned.Attach(root_);
    return pinned;
}

IFACEMETHODIMP ControlUiaProvider::QueryInterface(REFIID riid, void** ppv) {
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

IFACEMETHODIMP ControlUiaProvider::GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    auto state = state_.lock();
    if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    auto node = state->findNode(nodeId_);
    if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
    if (patternId == UIA_InvokePatternId && (node->patterns & kPatternInvoke) != 0) {
        *pRetVal = static_cast<IInvokeProvider*>(this);
        AddRef();
    } else if (patternId == UIA_TogglePatternId && (node->patterns & kPatternToggle) != 0) {
        *pRetVal = static_cast<IToggleProvider*>(this);
        AddRef();
    } else if (patternId == UIA_RangeValuePatternId && (node->patterns & kPatternRangeValue) != 0) {
        *pRetVal = static_cast<IRangeValueProvider*>(this);
        AddRef();
    } else if (patternId == UIA_ValuePatternId && (node->patterns & kPatternValue) != 0) {
        *pRetVal = static_cast<IValueProvider*>(this);
        AddRef();
    }
    return S_OK;
}

IFACEMETHODIMP ControlUiaProvider::GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) {
    if (!pRetVal) return E_POINTER;
    VariantInit(pRetVal);
    auto state = state_.lock();
    if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    auto node = state->findNode(nodeId_);
    if (!node) return UIA_E_ELEMENTNOTAVAILABLE;
    switch (propertyId) {
    case UIA_NamePropertyId:
        pRetVal->vt = VT_BSTR;
        pRetVal->bstrVal = SysAllocString(node->name.c_str());
        return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
    case UIA_AutomationIdPropertyId:
        pRetVal->vt = VT_BSTR;
        pRetVal->bstrVal = SysAllocString(node->id.c_str());
        return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
    case UIA_HelpTextPropertyId:
        if (!node->helpText.empty()) {
            pRetVal->vt = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(node->helpText.c_str());
            return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
        }
        return S_OK;
    case UIA_ControlTypePropertyId:
        pRetVal->vt = VT_I4;
        pRetVal->lVal = toUiaControlType(node->role);
        return S_OK;
    case UIA_LocalizedControlTypePropertyId: {
        const auto localized = localizedControlTypeForRole(node->role);
        pRetVal->vt = VT_BSTR;
        pRetVal->bstrVal = SysAllocString(localized.c_str());
        return pRetVal->bstrVal ? S_OK : E_OUTOFMEMORY;
    }
    case UIA_IsEnabledPropertyId:
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = node->enabled ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    case UIA_IsKeyboardFocusablePropertyId:
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = node->isKeyboardFocusable() ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    case UIA_HasKeyboardFocusPropertyId:
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = (state->isFocusActive() && state->focusedId() == nodeId_) ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    case UIA_IsOffscreenPropertyId:
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = node->offscreen ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    case UIA_IsControlElementPropertyId:
    case UIA_IsContentElementPropertyId:
        pRetVal->vt = VT_BOOL;
        pRetVal->boolVal = VARIANT_TRUE;
        return S_OK;
    default:
        return S_OK;
    }
}

IFACEMETHODIMP ControlUiaProvider::Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    auto state = state_.lock();
    auto root = lockRoot();
    if (!state || !state->isAlive() || !root) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_Parent) {
        *pRetVal = static_cast<IRawElementProviderFragment*>(root.Detach());
        return S_OK;
    }
    const auto snap = state->snapshot();
    for (size_t i = 0; i < snap.nodes.size(); ++i) {
        if (snap.nodes[i].id == nodeId_) {
            if (direction == NavigateDirection_NextSibling && i + 1 < snap.nodes.size()) {
                auto sibling = root->getOrCreateChild(snap.nodes[i + 1].id);
                *pRetVal = static_cast<IRawElementProviderFragment*>(sibling.Detach());
            } else if (direction == NavigateDirection_PreviousSibling && i > 0) {
                auto sibling = root->getOrCreateChild(snap.nodes[i - 1].id);
                *pRetVal = static_cast<IRawElementProviderFragment*>(sibling.Detach());
            }
            break;
        }
    }
    return S_OK;
}

IFACEMETHODIMP ControlUiaProvider::get_BoundingRectangle(UiaRect* pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = {};
    auto state = state_.lock();
    if (!state || !state->isAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const auto snap = state->snapshot();
    for (const auto& node : snap.nodes) {
        if (node.id == nodeId_) {
            const auto sr = dipRectToScreen(node.bounds, snap.dpiScale, snap.screenOriginX, snap.screenOriginY);
            pRetVal->left = sr.left;
            pRetVal->top = sr.top;
            pRetVal->width = sr.width;
            pRetVal->height = sr.height;
            return S_OK;
        }
    }
    return UIA_E_ELEMENTNOTAVAILABLE;
}

IFACEMETHODIMP ControlUiaProvider::get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_POINTER;
    auto root = lockRoot();
    if (!root) {
        *pRetVal = nullptr;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(root.Detach());
    return S_OK;
}

} // namespace

KeyAction translateWin32Key(WPARAM vk, bool shiftDown, bool focusedIsSlider) noexcept {
    switch (vk) {
    case VK_TAB:
        return shiftDown ? KeyAction::ShiftTab : KeyAction::Tab;
    case VK_RIGHT:
        return focusedIsSlider ? KeyAction::Increment : KeyAction::Next;
    case VK_LEFT:
        return focusedIsSlider ? KeyAction::Decrement : KeyAction::Prev;
    case VK_DOWN:
        return KeyAction::Next;
    case VK_UP:
        return KeyAction::Prev;
    case VK_HOME:
        return KeyAction::Home;
    case VK_END:
        return KeyAction::End;
    case VK_RETURN:
    case VK_SPACE:
        return KeyAction::Activate;
    case VK_ESCAPE:
        return KeyAction::Escape;
    default:
        return KeyAction::None;
    }
}

FocusRingStyle querySystemFocusRingStyle() noexcept {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) != FALSE &&
                              (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    BOOL animationsEnabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animationsEnabled, 0);
    const bool reducedMotion = (animationsEnabled == FALSE);
    const uint32_t hcHighlight = colorRefToRgb(GetSysColor(COLOR_HIGHLIGHT));
    const uint32_t hcWindow = colorRefToRgb(GetSysColor(COLOR_WINDOW));
    return resolveFocusRingStyle(highContrast, reducedMotion, hcHighlight, hcWindow);
}

void drawFocusRing(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const DipRect& rect, float cornerRadius,
                   const FocusRingStyle& style) noexcept {
    if (!rt || !brush || rect.empty()) return;
    const float out = style.outsetDip;
    const D2D1_RECT_F outerRc =
        D2D1::RectF(rect.left - out, rect.top - out, rect.left + rect.width + out, rect.top + rect.height + out);
    const float outerR = std::max(2.f, cornerRadius + out);
    const D2D1_RECT_F innerRc =
        D2D1::RectF(outerRc.left + 1.5f, outerRc.top + 1.5f, outerRc.right - 1.5f, outerRc.bottom - 1.5f);
    const float innerR = std::max(1.5f, outerR - 1.5f);

    brush->SetColor(D2D1::ColorF(style.outerColorRgb, style.outerAlpha));
    brush->SetOpacity(1.f);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(outerRc, outerR, outerR), brush, style.outerStrokeDip);

    brush->SetColor(D2D1::ColorF(style.innerColorRgb, style.innerAlpha));
    brush->SetOpacity(1.f);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(innerRc, innerR, innerR), brush, style.innerStrokeDip);
}

void activateForKeyboardFocus(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_NOACTIVATE) != 0) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);
    }
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);
}

void restorePassiveNoActivate(HWND hwnd, HWND previousForeground) noexcept {
    if (hwnd && IsWindow(hwnd)) {
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_NOACTIVATE) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
        }
    }
    if (previousForeground && IsWindow(previousForeground) && previousForeground != hwnd) {
        SetForegroundWindow(previousForeground);
    }
}

struct SurfaceUiaHost::Impl {
    HWND hwnd{};
    ComPtr<SurfaceUiaProvider> provider;
    NotificationTracker notifications;
};

SurfaceUiaHost::SurfaceUiaHost()
    : state_(std::make_shared<SurfaceAccessibilityState>()), impl_(std::make_unique<Impl>()) {}

SurfaceUiaHost::~SurfaceUiaHost() {
    disconnect();
}

bool SurfaceUiaHost::attach(HWND hwnd) {
    if (impl_->hwnd == hwnd && state_->isAlive()) return false;
    if (impl_->hwnd && impl_->hwnd != hwnd) {
        disconnect();
    }
    if (!state_->isAlive()) {
        state_ = std::make_shared<SurfaceAccessibilityState>();
    }
    impl_->hwnd = hwnd;
    impl_->notifications.reset();
    return true;
}

void SurfaceUiaHost::syncSnapshot(A11yTreeSnapshot snapshot) {
    if (impl_->hwnd && IsWindow(impl_->hwnd)) {
        POINT origin{0, 0};
        if (ClientToScreen(impl_->hwnd, &origin)) {
            snapshot.screenOriginX = origin.x;
            snapshot.screenOriginY = origin.y;
        }
    }
    std::unordered_set<std::wstring> activeIds;
    if (impl_->provider) {
        activeIds.reserve(snapshot.nodes.size());
        for (const auto& node : snapshot.nodes) {
            activeIds.insert(node.id);
        }
    }
    state_->updateSnapshot(std::move(snapshot));
    if (impl_->provider) {
        impl_->provider->pruneChildren(activeIds);
    }
}

void SurfaceUiaHost::setCallbacks(SurfaceAccessibilityState::Callbacks callbacks) {
    state_->setCallbacks(std::move(callbacks));
}

bool SurfaceUiaHost::handleGetObject(HWND hwnd, WPARAM wp, LPARAM lp, LRESULT& outResult) {
    if (static_cast<long>(lp) != UiaRootObjectId) {
        return false;
    }
    attach(hwnd);
    if (!impl_->provider) {
        impl_->provider.Attach(new SurfaceUiaProvider(hwnd, state_));
    }
    outResult =
        UiaReturnRawElementProvider(hwnd, wp, lp, static_cast<IRawElementProviderSimple*>(impl_->provider.Get()));
    return true;
}

void SurfaceUiaHost::announce(std::wstring_view text, bool assertive, std::wstring_view activityId) {
    if (!impl_->hwnd || !IsWindow(impl_->hwnd) || text.empty()) return;
    auto message = impl_->notifications.nextAnnouncement(text, {}, {});
    if (!message) return;
    if (!UiaClientsAreListening()) return;
    if (!impl_->provider) {
        impl_->provider.Attach(new SurfaceUiaProvider(impl_->hwnd, state_));
    }
    BSTR display = SysAllocString(message->c_str());
    BSTR activity = SysAllocString(activityId.empty() ? L"DotIsleStatus" : std::wstring(activityId).c_str());
    if (display && activity) {
        UiaRaiseNotificationEvent(
            static_cast<IRawElementProviderSimple*>(impl_->provider.Get()), NotificationKind_Other,
            assertive ? NotificationProcessing_ImportantMostRecent : NotificationProcessing_MostRecent, display,
            activity);
    }
    if (display) SysFreeString(display);
    if (activity) SysFreeString(activity);
}

void SurfaceUiaHost::notifyFocusChanged() {
    if (!impl_->hwnd || !IsWindow(impl_->hwnd) || !UiaClientsAreListening()) return;
    if (!impl_->provider) {
        impl_->provider.Attach(new SurfaceUiaProvider(impl_->hwnd, state_));
    }
    if (auto focused = state_->focusedNode()) {
        auto child = impl_->provider->getOrCreateChild(focused->id);
        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(child.Get()),
                                UIA_AutomationFocusChangedEventId);
    } else {
        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(impl_->provider.Get()),
                                UIA_AutomationFocusChangedEventId);
    }
}

void SurfaceUiaHost::disconnect() {
    if (state_) {
        state_->invalidate();
    }
    if (impl_) {
        if (impl_->provider) {
            impl_->provider->disconnectChildren();
            UiaDisconnectProvider(static_cast<IRawElementProviderSimple*>(impl_->provider.Get()));
            impl_->provider.Reset();
        }
        impl_->hwnd = nullptr;
        impl_->notifications.reset();
    }
}

#endif // _WIN32

} // namespace island::a11y
