#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <d2d1.h>
#include <UIAutomation.h>
#endif

namespace island::a11y {

/// Global hotkey ID reserved for cycling keyboard focus across interactive DotIsle surfaces.
inline constexpr int kFocusCycleHotkeyId = 9;

/// Registered window message name used to hand keyboard focus to a Desktop Widget window.
inline constexpr wchar_t kFocusWidgetMessageName[] = L"DotIsle.A11y.FocusWidget";

enum class SurfaceKind : uint8_t {
    MainIsland,
    TaskbarStrip,
    SideDock,
    BottomOsd,
    DesktopWidget,
    UpdaterOverlay,
    ConsentDialog
};

enum class A11yRole : uint8_t {
    Window,
    Pane,
    Group,
    Button,
    ToggleButton,
    Slider,
    Document,
    StatusBar,
    ProgressBar,
    Text
};

enum A11yPattern : uint32_t {
    kPatternNone = 0u,
    kPatternInvoke = 1u << 0,
    kPatternToggle = 1u << 1,
    kPatternRangeValue = 1u << 2,
    kPatternValue = 1u << 3
};

enum class ToggleValue : uint8_t { Off = 0, On = 1, Indeterminate = 2 };

enum class KeyAction : uint8_t { None, Tab, ShiftTab, Next, Prev, Home, End, Activate, Increment, Decrement, Escape };

struct DipRect {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    bool empty() const noexcept { return width <= 0.f || height <= 0.f; }
    bool contains(float x, float y) const noexcept {
        return !empty() && x >= left && x <= left + width && y >= top && y <= top + height;
    }
    bool operator==(const DipRect&) const = default;
};

struct ScreenRect {
    double left = 0.0;
    double top = 0.0;
    double width = 0.0;
    double height = 0.0;

    bool empty() const noexcept { return width <= 0.0 || height <= 0.0; }
    bool operator==(const ScreenRect&) const = default;
};

struct A11yNode {
    std::wstring id;
    std::wstring name;
    std::wstring helpText;
    std::wstring value;
    A11yRole role = A11yRole::Button;
    uint32_t patterns = kPatternInvoke;
    DipRect bounds{};
    float cornerRadius = 8.f;
    bool enabled = true;
    bool focusable = true;
    bool offscreen = false;
    ToggleValue toggleState = ToggleValue::Off;
    double rangeValue = 0.0;
    double rangeMin = 0.0;
    double rangeMax = 100.0;
    double rangeStep = 5.0;
    bool valueReadOnly = true;

    bool isKeyboardFocusable() const noexcept { return enabled && focusable && !offscreen; }
    bool operator==(const A11yNode&) const = default;
};

struct A11yTreeSnapshot {
    SurfaceKind surface = SurfaceKind::MainIsland;
    std::wstring rootName;
    A11yRole rootRole = A11yRole::Pane;
    std::wstring statusText;
    bool interactive = true;
    bool liveStatus = false;
    bool liveAssertive = false;
    DipRect rootBounds{};
    float dpiScale = 1.f;
    int screenOriginX = 0;
    int screenOriginY = 0;
    std::vector<A11yNode> nodes;
};

struct FocusRingStyle {
    uint32_t outerColorRgb = 0x0B1220u;
    float outerAlpha = 0.96f;
    float outerStrokeDip = 2.0f;
    uint32_t innerColorRgb = 0x38BDF8u;
    float innerAlpha = 1.0f;
    float innerStrokeDip = 2.0f;
    float outsetDip = 2.0f;
    bool highContrast = false;
    bool reducedMotion = false;
};

struct FocusActionResult {
    bool handled = false;
    bool focusChanged = false;
    bool exitedFocusMode = false;
    std::wstring activatedId;
    std::wstring rangeAdjustedId;
    double newRangeValue = 0.0;
};

/// Returns true for interactive surfaces that can participate in keyboard focus mode.
bool isSurfaceFocusable(SurfaceKind kind) noexcept;

/// Returns the localized Chinese/readable UIA control type label for a role.
std::wstring localizedControlTypeForRole(A11yRole role);

/// Converts a DIP rectangle relative to a window's client origin into screen pixel coordinates.
ScreenRect dipRectToScreen(const DipRect& dip, float dpiScale, int screenOriginX, int screenOriginY) noexcept;

/// Resolves the two-color high-contrast focus ring style respecting system high-contrast and reduced motion.
FocusRingStyle resolveFocusRingStyle(bool highContrast, bool reducedMotion,
                                     uint32_t highContrastHighlightRgb = 0xFFFF00u,
                                     uint32_t highContrastWindowRgb = 0x000000u) noexcept;

/// Tracks keyboard focus state and traversal order for a single interactive surface.
class FocusManager {
public:
    void syncNodes(const std::vector<A11yNode>& nodes);
    bool enterFocusMode(std::wstring_view preferredId = {});
    bool exitFocusMode();
    bool setFocusById(std::wstring_view id);

    FocusActionResult handleKey(KeyAction action);

    bool isActive() const noexcept { return active_; }
    const std::wstring& focusedId() const noexcept { return focusedId_; }
    std::optional<A11yNode> focusedNode() const;
    size_t focusableCount() const noexcept { return focusableIndices_.size(); }

private:
    void rebuildFocusableList();
    bool moveBy(int delta);

    std::vector<A11yNode> nodes_;
    std::vector<size_t> focusableIndices_;
    std::wstring focusedId_;
    bool active_ = false;
};

/// Coordinates global focus-cycle hotkey handoff across interactive DotIsle surfaces
/// while saving and restoring the prior foreground window.
class FocusHandoffCoordinator {
public:
    struct CandidateSurface {
        SurfaceKind kind = SurfaceKind::MainIsland;
        uintptr_t windowHandle = 0;
        bool visible = false;
    };

    struct HandoffDecision {
        bool shouldActivate = false;
        SurfaceKind targetKind = SurfaceKind::MainIsland;
        uintptr_t targetWindow = 0;
    };

    /// Computes the next interactive surface to focus when the global focus-cycle hotkey fires.
    HandoffDecision cycleNext(const std::vector<CandidateSurface>& candidates, uintptr_t currentForegroundWindow);

    /// Records that keyboard focus mode has ended; returns the prior foreground window to restore if requested.
    uintptr_t exitFocusMode(bool restorePrevious) noexcept;

    /// Clears active state when focus moves outside all DotIsle surfaces.
    void onExternalFocusLost(uintptr_t newForegroundWindow, const std::vector<uintptr_t>& ownWindows) noexcept;

    bool isFocusModeActive() const noexcept { return active_; }
    uintptr_t activeSurfaceWindow() const noexcept { return activeWindow_; }
    uintptr_t previousForegroundWindow() const noexcept { return previousForeground_; }

private:
    bool active_ = false;
    uintptr_t activeWindow_ = 0;
    uintptr_t previousForeground_ = 0;
};

/// Deduplicates live status announcements so screen readers are notified only on meaningful changes.
class NotificationTracker {
public:
    std::optional<std::wstring> nextAnnouncement(std::wstring_view title, std::wstring_view detail,
                                                 std::wstring_view value = {});
    void reset() noexcept { lastAnnouncement_.clear(); }

private:
    std::wstring lastAnnouncement_;
};

/// Guarded shared state between a surface window and any live UIA COM providers.
class SurfaceAccessibilityState {
public:
    struct Callbacks {
        std::function<bool(const std::wstring& id)> onInvoke;
        std::function<bool(const std::wstring& id)> onToggle;
        std::function<bool(const std::wstring& id, double value)> onSetRangeValue;
        std::function<bool(const std::wstring& id)> onSetFocus;
    };

    void updateSnapshot(A11yTreeSnapshot snapshot);
    void setCallbacks(Callbacks callbacks);

    A11yTreeSnapshot snapshot() const;
    std::optional<A11yNode> findNode(std::wstring_view id) const;
    std::optional<A11yNode> hitTestScreen(double screenX, double screenY) const;

    bool enterFocusMode(std::wstring_view preferredId = {});
    bool exitFocusMode();
    bool setFocusById(std::wstring_view id);
    FocusActionResult handleKey(KeyAction action);
    bool isFocusActive() const;
    std::wstring focusedId() const;
    std::optional<A11yNode> focusedNode() const;

    bool invokeNode(const std::wstring& id);
    bool toggleNode(const std::wstring& id);
    bool setRangeValue(const std::wstring& id, double value);
    bool requestNodeFocus(const std::wstring& id);

    void invalidate() noexcept;
    bool isAlive() const noexcept;

private:
    mutable std::mutex mutex_;
    A11yTreeSnapshot snapshot_;
    FocusManager focus_;
    Callbacks callbacks_;
    bool alive_ = true;
};

/// Returns cached system FocusRingStyle (refreshed on WM_SETTINGCHANGE / WM_SYSCOLORCHANGE)
/// to avoid per-frame SystemParametersInfoW / GetSysColor syscalls on the render thread.
FocusRingStyle cachedSystemFocusRingStyle() noexcept;

/// Re-queries the OS focus ring style and updates the cache.
FocusRingStyle refreshSystemFocusRingStyle() noexcept;

/// Returns true when a UI Automation client (screen reader, Narrator, etc.) is actively listening.
bool hasUiaClientsListening() noexcept;

#ifdef _WIN32

/// Translates a Win32 WM_KEYDOWN virtual key + Shift state into a platform-independent KeyAction.
KeyAction translateWin32Key(WPARAM vk, bool shiftDown, bool focusedIsSlider = false) noexcept;

/// Queries Windows high-contrast and reduced-motion settings to build the current FocusRingStyle.
FocusRingStyle querySystemFocusRingStyle() noexcept;

/// Renders a shared WCAG 2.2 2.4.7 two-color high-contrast focus ring in Direct2D.
void drawFocusRing(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const DipRect& rect, float cornerRadius,
                   const FocusRingStyle& style) noexcept;

/// Temporarily clears WS_EX_NOACTIVATE and activates the window for explicit keyboard focus mode.
void activateForKeyboardFocus(HWND hwnd) noexcept;

/// Restores WS_EX_NOACTIVATE on passive overlays and optionally restores foreground focus to a prior window.
void restorePassiveNoActivate(HWND hwnd, HWND previousForeground = nullptr) noexcept;

/// Owns the UIA root provider and guarded state for a single Win32 surface window.
class SurfaceUiaHost {
public:
    SurfaceUiaHost();
    ~SurfaceUiaHost();

    SurfaceUiaHost(const SurfaceUiaHost&) = delete;
    SurfaceUiaHost& operator=(const SurfaceUiaHost&) = delete;

    /// Attaches to hwnd; returns true when newly attached (or re-attached after disconnect/HWND change).
    bool attach(HWND hwnd);
    void syncSnapshot(A11yTreeSnapshot snapshot);
    void setCallbacks(SurfaceAccessibilityState::Callbacks callbacks);

    /// Handles WM_GETOBJECT. Returns true and populates `outResult` when the message was handled for UIA.
    bool handleGetObject(HWND hwnd, WPARAM wp, LPARAM lp, LRESULT& outResult);

    /// Emits a live screen reader announcement via UiaRaiseNotificationEvent without moving focus.
    void announce(std::wstring_view text, bool assertive = false, std::wstring_view activityId = L"DotIsleStatus");

    /// Raises UIA_AutomationFocusChangedEventId for the currently focused control or root.
    void notifyFocusChanged();

    /// Disconnects all UIA providers cleanly on the UI thread before hiding or destroying a window.
    void disconnect();

    SurfaceAccessibilityState& state() noexcept { return *state_; }
    const SurfaceAccessibilityState& state() const noexcept { return *state_; }

private:
    struct Impl;
    std::shared_ptr<SurfaceAccessibilityState> state_;
    std::unique_ptr<Impl> impl_;
};

#endif // _WIN32

} // namespace island::a11y
