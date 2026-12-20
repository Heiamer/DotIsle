#pragma once

#include "cc/layout.h"
#include "cc/theme.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace dotisle::cc {

inline constexpr float kCouiMotionPi = 3.14159265358979323846f;

// ColorOS 17 (COUI) spring parameter pair:
// natural angular frequency omega = 2*pi / response, damping ratio zeta = 1 - bounce.
struct CouiSpringParams {
    float response = 0.35f;
    float bounce = 0.0f;
};

// Official ColorOS 17 motion presets (icons-and-motion.md)
inline constexpr CouiSpringParams kCouiSpringPressCard{0.25f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringReleaseCard{0.50f, 0.60f};
inline constexpr CouiSpringParams kCouiSpringPressCapsule{0.30f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringReleaseCapsule{0.50f, 0.50f};
inline constexpr CouiSpringParams kCouiSpringSwitch{0.40f, 0.30f};
inline constexpr CouiSpringParams kCouiSpringSeekBarDrag{0.06f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringSeekBarSettle{0.28f, 0.18f};
inline constexpr CouiSpringParams kCouiSpringSeekBarThumb{0.25f, 0.35f};
inline constexpr CouiSpringParams kCouiSpringNavPill{0.34f, 0.22f};
inline constexpr CouiSpringParams kCouiSpringOverscrollReturn{0.50f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringMenuOpenScale{0.40f, 0.20f};
inline constexpr CouiSpringParams kCouiSpringMenuOpenOpacity{0.27f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringMenuOpenPath{0.29f, 0.13f};
inline constexpr CouiSpringParams kCouiSpringMenuCloseScale{0.21f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringMenuCloseOpacity{0.23f, 0.0f};
inline constexpr CouiSpringParams kCouiSpringMenuClosePath{0.21f, 0.0f};

// Evaluates cubic-bezier(x1, y1, x2, y2) at normalized time t in [0, 1].
[[nodiscard]] float evalCubicBezier(float t, float x1, float y1, float x2, float y2) noexcept;

// Linearly interpolates between two Color values.
[[nodiscard]] Color lerpColor(const Color& a, const Color& b, float t) noexcept;

// Computes area-proportional press scale in [0.94, 0.97] for ColorOS 17 CouiPressMotion.
[[nodiscard]] float computePressScaleForArea(float areaPx2) noexcept;

// Computes ColorOS 17 CouiSwitch elastic horizontal stretch factor (peaks at 1.30x near p ≈ 0.347).
[[nodiscard]] float computeSwitchThumbWidthScale(float progress, bool movingToOn) noexcept;

// Computes ColorOS 17 overscroll rubber-band resistance: 0.4 * (1 - |offset| / viewportHeight).
[[nodiscard]] float computeOverscrollResistance(float absOffset, float viewportHeight) noexcept;

// Analytical damped harmonic oscillator spring preserving position and velocity across arbitrary
// mid-flight retargeting and parameter changes.
struct CouiSpring {
    float value = 0.0f;
    float target = 0.0f;
    float velocity = 0.0f;
    CouiSpringParams params{};
    float posEpsilon = 0.0005f;
    float velEpsilon = 0.002f;
    bool active = false;

    void snap(float v) noexcept;
    void setTarget(float nextTarget, CouiSpringParams nextParams) noexcept;
    void setTarget(float nextTarget) noexcept;
    bool step(float dt) noexcept;
};

// Card / Row / Capsule button tactile press-and-rebound motion (no Material Ripple).
struct CouiPressMotion {
    CouiSpring scale{};
    CouiSpring overlay{};
    bool pressed = false;
    bool isCapsule = false;
    float pressedScaleTarget = 0.96f;

    CouiPressMotion() noexcept;
    void setPressed(bool isPressed, bool capsule, float areaPx2) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] bool isActive() const noexcept { return scale.active || overlay.active; }
    [[nodiscard]] bool isAtRest() const noexcept;
};

// Switch thumb spring motion (response=0.40, bounce=0.30) with mid-travel 1.3x width stretch.
struct CouiSwitchMotion {
    CouiSpring progress{};
    bool targetChecked = false;
    bool movingToOn = true;
    bool initialized = false;

    CouiSwitchMotion() noexcept;
    void syncChecked(bool checked, bool animate) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] float thumbWidthScale() const noexcept;
    [[nodiscard]] bool isActive() const noexcept { return progress.active; }
};

// Thick capsule SeekBar motion: tight drag follow + micro-elastic settle + thumb/glow feedback.
struct CouiSeekBarMotion {
    CouiSpring visualNorm{};
    CouiSpring thumbScale{};
    CouiSpring glowAlpha{};
    bool dragging = false;
    bool initialized = false;

    CouiSeekBarMotion() noexcept;
    void syncTarget(float norm, bool isDragging, bool hoveredOrFocused, bool animate) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] bool isActive() const noexcept { return visualNorm.active || thumbScale.active || glowAlpha.active; }
};

// Floating sidebar / top-nav active pill spring tracker (x, y, w, h).
struct CouiNavPillMotion {
    CouiSpring x{};
    CouiSpring y{};
    CouiSpring w{};
    CouiSpring h{};
    bool initialized = false;

    CouiNavPillMotion() noexcept;
    void setTargetRect(const Rect& rect, bool animate) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] Rect currentRect() const noexcept { return Rect{x.value, y.value, w.value, h.value}; }
    [[nodiscard]] bool isActive() const noexcept { return x.active || y.active || w.active || h.active; }
};

// Interruptible 9-page transition (~340ms, cubic-bezier(0.20, 0, 0, 1)) with subtle slide,
// card micro-parallax, and fade-in.
struct CouiPageTransition {
    static constexpr float kDurationSec = 0.340f;

    bool active = false;
    float elapsed = 0.0f;
    float startOffsetX = 0.0f;
    float startOffsetY = 0.0f;
    float startOpacity = 1.0f;
    float currentOffsetX = 0.0f;
    float currentOffsetY = 0.0f;
    float currentOpacity = 1.0f;
    int direction = 1; // +1 forward (down), -1 backward (up)

    void start(int fromPageIndex, int toPageIndex) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] float parallaxOffsetY(int cardOrder) const noexcept;
};

// ColorOS 17 list rubber-band overscroll with resistance 0.4*(1 - |offset|/viewportHeight)
// and ~500ms smooth spring rebound.
struct CouiOverscroll {
    CouiSpring offset{};

    CouiOverscroll() noexcept;
    void applyOverscrollDelta(float residualDelta, float viewportHeight) noexcept;
    bool step(float dt) noexcept;
    void reset() noexcept;
    [[nodiscard]] float currentOffset() const noexcept { return offset.value; }
    [[nodiscard]] bool isActive() const noexcept { return offset.active || std::abs(offset.value) > 0.05f; }
};

// 3-channel spring visibility for popups, search results, dropdowns, and confirmation banners.
struct CouiScaleVisibility {
    CouiSpring scale{};
    CouiSpring opacity{};
    CouiSpring offsetY{};
    bool visible = false;
    bool initialized = false;

    CouiScaleVisibility() noexcept;
    void setVisible(bool show, bool animate = true) noexcept;
    bool step(float dt) noexcept;
    [[nodiscard]] bool isActive() const noexcept { return scale.active || opacity.active || offsetY.active; }
    [[nodiscard]] bool shouldRender() const noexcept { return visible || opacity.value > 0.01f; }
};

using CouiMenuMotion = CouiScaleVisibility;

// Coordinates all ColorOS 17 physical animations across the Control Center.
class CouiMotionEngine {
public:
    void syncFromLayout(const LayoutTree& tree, const ControlCenterState& state);

    void onPointerDown(const LayoutItem& item);
    void onPointerUp(std::string_view pressedId);
    void onPageChanged(PageId prevPage, PageId nextPage);
    void onWheelOverscroll(float residualDelta, float viewportHeight);
    void resetOverscroll() noexcept;
    void notifyScrollActivity() noexcept;
    void setScrollbarHovered(bool hovered) noexcept;
    void setScrollbarDragging(bool dragging) noexcept;

    bool tick(float dt);
    [[nodiscard]] bool hasActiveAnimations() const noexcept;

    [[nodiscard]] float pressScaleFor(std::string_view id) const noexcept;
    [[nodiscard]] float pressOverlayProgressFor(std::string_view id) const noexcept;
    [[nodiscard]] const CouiSwitchMotion* switchMotionFor(std::string_view id) const noexcept;
    [[nodiscard]] const CouiSeekBarMotion* seekBarMotionFor(std::string_view id) const noexcept;
    [[nodiscard]] float segmentedIndexFor(std::string_view id, int fallbackIndex) const noexcept;
    [[nodiscard]] std::optional<Rect> navPillRect() const noexcept;
    [[nodiscard]] const CouiPageTransition& pageTransition() const noexcept { return pageTransition_; }
    [[nodiscard]] float overscrollOffset() const noexcept { return overscroll_.currentOffset(); }
    [[nodiscard]] float scrollbarOpacity() const noexcept;
    [[nodiscard]] float scrollbarWidth() const noexcept;
    [[nodiscard]] const CouiScaleVisibility* popupMotionFor(std::string_view id) const noexcept;

private:
    std::unordered_map<std::string, CouiPressMotion> pressMotions_{};
    std::unordered_map<std::string, CouiSwitchMotion> switchMotions_{};
    std::unordered_map<std::string, CouiSeekBarMotion> seekBarMotions_{};
    std::unordered_map<std::string, CouiSpring> segmentedMotions_{};
    std::unordered_map<std::string, CouiScaleVisibility> popupMotions_{};
    CouiNavPillMotion navPill_{};
    CouiPageTransition pageTransition_{};
    CouiOverscroll overscroll_{};
    CouiSpring scrollbarOpacity_{};
    CouiSpring scrollbarWidth_{};
    float scrollbarHoldTimer_ = 0.0f;
    bool scrollbarHovered_ = false;
    bool scrollbarDragging_ = false;
    bool scrollbarInitialized_ = false;
    bool hasSyncedOnce_ = false;
};

} // namespace dotisle::cc
