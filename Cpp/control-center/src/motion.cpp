#include "cc/motion.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dotisle::cc {

namespace {

bool isCapsulePressKind(LayoutItemKind kind) noexcept {
    switch (kind) {
    case LayoutItemKind::HeroActionButton:
    case LayoutItemKind::FilterChip:
    case LayoutItemKind::WidgetIconButton:
    case LayoutItemKind::NavItem:
    case LayoutItemKind::ThemeSegment:
    case LayoutItemKind::SegmentedControl:
    case LayoutItemKind::FooterCard:
    case LayoutItemKind::SplitButton:
        return true;
    default:
        return false;
    }
}

bool isAnimatedPopupId(std::string_view id) noexcept {
    return id == "card_search_results" || id == "global_status_banner" || id == "card_confirm_factory_reset" ||
           id.starts_with("search_res_");
}

float evalCubicBezierCoord(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u;
}

float evalCubicBezierDeriv(float u, float p1, float p2) noexcept {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
}

} // namespace

float evalCubicBezier(float t, float x1, float y1, float x2, float y2) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    // Newton-Raphson with bisection fallback to solve x(u) = t.
    float u = t;
    float lo = 0.0f;
    float hi = 1.0f;
    for (int i = 0; i < 8; ++i) {
        const float x = evalCubicBezierCoord(u, x1, x2);
        const float err = x - t;
        if (std::abs(err) < 1e-5f) break;
        if (err < 0.0f)
            lo = u;
        else
            hi = u;
        const float dx = evalCubicBezierDeriv(u, x1, x2);
        if (std::abs(dx) > 1e-5f) {
            const float next = u - err / dx;
            if (next > lo && next < hi) {
                u = next;
                continue;
            }
        }
        u = 0.5f * (lo + hi);
    }
    return evalCubicBezierCoord(std::clamp(u, 0.0f, 1.0f), y1, y2);
}

Color lerpColor(const Color& a, const Color& b, float t) noexcept {
    const float u = std::clamp(t, 0.0f, 1.0f);
    return Color{
        a.r + (b.r - a.r) * u,
        a.g + (b.g - a.g) * u,
        a.b + (b.b - a.b) * u,
        a.a + (b.a - a.a) * u,
    };
}

float computePressScaleForArea(float areaPx2) noexcept {
    // Small chips/buttons (<= 2400 px^2) press to 0.94f; large rows/cards (>= 26000 px^2) press to 0.97f.
    const float clamped = std::clamp(areaPx2, 2400.0f, 26000.0f);
    const float norm = (clamped - 2400.0f) / (26000.0f - 2400.0f);
    return 0.94f + 0.03f * norm;
}

float computeSwitchThumbWidthScale(float progress, bool movingToOn) noexcept {
    const float p = std::clamp(progress, 0.0f, 1.0f);
    const float u = movingToOn ? p : (1.0f - p);
    if (u <= 0.0005f || u >= 0.9995f) return 1.0f;
    // Skewed bell curve u^a * (1 - u)^b peaking at u = a / (a + b) = 0.347045.
    constexpr float kA = 1.063f;
    constexpr float kB = 2.0f;
    constexpr float kPeakU = kA / (kA + kB);
    static const float kPeakVal = std::pow(kPeakU, kA) * std::pow(1.0f - kPeakU, kB);
    const float raw = std::pow(u, kA) * std::pow(1.0f - u, kB);
    const float bell = (kPeakVal > 1e-6f) ? std::clamp(raw / kPeakVal, 0.0f, 1.0f) : 0.0f;
    return 1.0f + 0.30f * bell;
}

float computeOverscrollResistance(float absOffset, float viewportHeight) noexcept {
    const float vh = std::max(1.0f, viewportHeight);
    const float ratio = std::clamp(std::abs(absOffset) / vh, 0.0f, 0.95f);
    return 0.4f * (1.0f - ratio);
}

void CouiSpring::snap(float v) noexcept {
    value = v;
    target = v;
    velocity = 0.0f;
    active = false;
}

void CouiSpring::setTarget(float nextTarget, CouiSpringParams nextParams) noexcept {
    params = nextParams;
    setTarget(nextTarget);
}

void CouiSpring::setTarget(float nextTarget) noexcept {
    target = nextTarget;
    if (std::abs(value - target) <= posEpsilon && std::abs(velocity) <= velEpsilon) {
        value = target;
        velocity = 0.0f;
        active = false;
    } else {
        active = true;
    }
}

bool CouiSpring::step(float dt) noexcept {
    if (!active) return false;
    const float clampedDt = std::clamp(dt, 0.0f, 0.05f);
    if (clampedDt <= 0.0f) return true;

    const float response = std::max(0.01f, params.response);
    const float omega = (2.0f * kCouiMotionPi) / response;
    const float zeta = std::clamp(1.0f - params.bounce, 0.05f, 2.0f);

    const float x0 = value - target;
    const float v0 = velocity;

    float x = 0.0f;
    float v = 0.0f;

    if (zeta < 0.999f) {
        // Underdamped analytical solution
        const float decay = std::exp(-zeta * omega * clampedDt);
        const float wd = omega * std::sqrt(1.0f - zeta * zeta);
        const float c1 = x0;
        const float c2 = (v0 + zeta * omega * x0) / wd;
        const float cosT = std::cos(wd * clampedDt);
        const float sinT = std::sin(wd * clampedDt);
        x = decay * (c1 * cosT + c2 * sinT);
        v = decay * ((-zeta * omega * c1 + wd * c2) * cosT + (-zeta * omega * c2 - wd * c1) * sinT);
    } else if (zeta > 1.001f) {
        // Overdamped analytical solution
        const float sq = std::sqrt(zeta * zeta - 1.0f);
        const float r1 = -omega * (zeta - sq);
        const float r2 = -omega * (zeta + sq);
        const float denom = r1 - r2;
        const float c1 = (v0 - r2 * x0) / denom;
        const float c2 = x0 - c1;
        const float e1 = std::exp(r1 * clampedDt);
        const float e2 = std::exp(r2 * clampedDt);
        x = c1 * e1 + c2 * e2;
        v = c1 * r1 * e1 + c2 * r2 * e2;
    } else {
        // Critically damped analytical solution
        const float decay = std::exp(-omega * clampedDt);
        const float c1 = x0;
        const float c2 = v0 + omega * x0;
        x = decay * (c1 + c2 * clampedDt);
        v = decay * (c2 - omega * (c1 + c2 * clampedDt));
    }

    value = target + x;
    velocity = v;

    if (std::abs(value - target) <= posEpsilon && std::abs(velocity) <= velEpsilon) {
        value = target;
        velocity = 0.0f;
        active = false;
        return false;
    }
    return true;
}

CouiPressMotion::CouiPressMotion() noexcept {
    scale.snap(1.0f);
    scale.posEpsilon = 0.0004f;
    scale.velEpsilon = 0.002f;
    overlay.snap(0.0f);
    overlay.posEpsilon = 0.002f;
    overlay.velEpsilon = 0.01f;
}

void CouiPressMotion::setPressed(bool isPressed, bool capsule, float areaPx2) noexcept {
    isCapsule = capsule;
    pressedScaleTarget = computePressScaleForArea(areaPx2);
    pressed = isPressed;
    if (isPressed) {
        const CouiSpringParams p = capsule ? kCouiSpringPressCapsule : kCouiSpringPressCard;
        scale.setTarget(pressedScaleTarget, p);
        overlay.setTarget(1.0f, p);
    } else {
        const CouiSpringParams rel = capsule ? kCouiSpringReleaseCapsule : kCouiSpringReleaseCard;
        scale.setTarget(1.0f, rel);
        overlay.setTarget(0.0f, CouiSpringParams{0.25f, 0.0f});
    }
}

bool CouiPressMotion::step(float dt) noexcept {
    const bool a = scale.step(dt);
    const bool b = overlay.step(dt);
    return a || b;
}

bool CouiPressMotion::isAtRest() const noexcept {
    return !pressed && !scale.active && !overlay.active && std::abs(scale.value - 1.0f) <= 0.001f &&
           overlay.value <= 0.002f;
}

CouiSwitchMotion::CouiSwitchMotion() noexcept {
    progress.params = kCouiSpringSwitch;
    progress.posEpsilon = 0.0005f;
    progress.velEpsilon = 0.003f;
}

void CouiSwitchMotion::syncChecked(bool checked, bool animate) noexcept {
    if (!initialized || !animate) {
        initialized = true;
        targetChecked = checked;
        movingToOn = checked;
        progress.snap(checked ? 1.0f : 0.0f);
        return;
    }
    if (checked != targetChecked) {
        targetChecked = checked;
        movingToOn = checked;
        progress.setTarget(checked ? 1.0f : 0.0f, kCouiSpringSwitch);
    }
}

bool CouiSwitchMotion::step(float dt) noexcept {
    return progress.step(dt);
}

float CouiSwitchMotion::thumbWidthScale() const noexcept {
    if (!progress.active) return 1.0f;
    return computeSwitchThumbWidthScale(progress.value, movingToOn);
}

CouiSeekBarMotion::CouiSeekBarMotion() noexcept {
    visualNorm.params = kCouiSpringSeekBarSettle;
    visualNorm.posEpsilon = 0.0004f;
    visualNorm.velEpsilon = 0.002f;
    thumbScale.snap(1.0f);
    thumbScale.posEpsilon = 0.001f;
    thumbScale.velEpsilon = 0.005f;
    glowAlpha.snap(0.0f);
    glowAlpha.posEpsilon = 0.003f;
    glowAlpha.velEpsilon = 0.01f;
}

void CouiSeekBarMotion::syncTarget(float norm, bool isDragging, bool hoveredOrFocused, bool animate) noexcept {
    const float clamped = std::clamp(norm, 0.0f, 1.0f);
    dragging = isDragging;
    if (!initialized || !animate) {
        initialized = true;
        visualNorm.snap(clamped);
        thumbScale.snap(isDragging ? 1.12f : 1.0f);
        glowAlpha.snap((isDragging || hoveredOrFocused) ? 1.0f : 0.0f);
        return;
    }
    if (isDragging) {
        visualNorm.setTarget(clamped, kCouiSpringSeekBarDrag);
        thumbScale.setTarget(1.12f, kCouiSpringPressCapsule);
        glowAlpha.setTarget(1.0f, CouiSpringParams{0.18f, 0.0f});
    } else {
        visualNorm.setTarget(clamped, kCouiSpringSeekBarSettle);
        thumbScale.setTarget(1.0f, kCouiSpringSeekBarThumb);
        glowAlpha.setTarget(hoveredOrFocused ? 1.0f : 0.0f, CouiSpringParams{0.22f, 0.0f});
    }
}

bool CouiSeekBarMotion::step(float dt) noexcept {
    const bool a = visualNorm.step(dt);
    const bool b = thumbScale.step(dt);
    const bool c = glowAlpha.step(dt);
    return a || b || c;
}

CouiNavPillMotion::CouiNavPillMotion() noexcept {
    x.params = kCouiSpringNavPill;
    y.params = kCouiSpringNavPill;
    w.params = kCouiSpringNavPill;
    h.params = kCouiSpringNavPill;
    x.posEpsilon = y.posEpsilon = w.posEpsilon = h.posEpsilon = 0.08f;
    x.velEpsilon = y.velEpsilon = w.velEpsilon = h.velEpsilon = 0.4f;
}

void CouiNavPillMotion::setTargetRect(const Rect& rect, bool animate) noexcept {
    if (!initialized || !animate) {
        initialized = true;
        x.snap(rect.x);
        y.snap(rect.y);
        w.snap(rect.w);
        h.snap(rect.h);
        return;
    }
    x.setTarget(rect.x, kCouiSpringNavPill);
    y.setTarget(rect.y, kCouiSpringNavPill);
    w.setTarget(rect.w, kCouiSpringNavPill);
    h.setTarget(rect.h, kCouiSpringNavPill);
}

bool CouiNavPillMotion::step(float dt) noexcept {
    const bool ax = x.step(dt);
    const bool ay = y.step(dt);
    const bool aw = w.step(dt);
    const bool ah = h.step(dt);
    return ax || ay || aw || ah;
}

void CouiPageTransition::start(int fromPageIndex, int toPageIndex) noexcept {
    if (fromPageIndex == toPageIndex) return;
    direction = (toPageIndex > fromPageIndex) ? 1 : -1;
    const float baseOffsetY = static_cast<float>(direction) * 24.0f;
    const float baseOffsetX = static_cast<float>(direction) * 8.0f;
    if (active) {
        // Interruptible retargeting: blend from current visual state without hard jump.
        startOffsetY = std::clamp(currentOffsetY * 0.35f + baseOffsetY, -32.0f, 32.0f);
        startOffsetX = std::clamp(currentOffsetX * 0.35f + baseOffsetX, -14.0f, 14.0f);
        startOpacity = std::clamp(std::min(currentOpacity, 0.35f), 0.15f, 0.85f);
    } else {
        startOffsetY = baseOffsetY;
        startOffsetX = baseOffsetX;
        startOpacity = 0.18f;
    }
    elapsed = 0.0f;
    currentOffsetX = startOffsetX;
    currentOffsetY = startOffsetY;
    currentOpacity = startOpacity;
    active = true;
}

bool CouiPageTransition::step(float dt) noexcept {
    if (!active) return false;
    elapsed += std::clamp(dt, 0.0f, 0.05f);
    const float t = std::clamp(elapsed / kDurationSec, 0.0f, 1.0f);
    const float eased = evalCubicBezier(t, 0.20f, 0.0f, 0.0f, 1.0f);
    const float remain = 1.0f - eased;
    currentOffsetX = startOffsetX * remain;
    currentOffsetY = startOffsetY * remain;
    currentOpacity = startOpacity + (1.0f - startOpacity) * eased;
    if (t >= 1.0f) {
        active = false;
        currentOffsetX = 0.0f;
        currentOffsetY = 0.0f;
        currentOpacity = 1.0f;
        return false;
    }
    return true;
}

float CouiPageTransition::parallaxOffsetY(int cardOrder) const noexcept {
    if (!active) return 0.0f;
    const float t = std::clamp(elapsed / kDurationSec, 0.0f, 1.0f);
    const float remain = 1.0f - evalCubicBezier(t, 0.20f, 0.0f, 0.0f, 1.0f);
    const int capped = std::clamp(cardOrder, 0, 6);
    return static_cast<float>(direction * capped) * 3.5f * remain;
}

CouiOverscroll::CouiOverscroll() noexcept {
    offset.params = kCouiSpringOverscrollReturn;
    offset.posEpsilon = 0.15f;
    offset.velEpsilon = 0.8f;
    offset.snap(0.0f);
}

void CouiOverscroll::applyOverscrollDelta(float residualDelta, float viewportHeight) noexcept {
    if (std::abs(residualDelta) <= 0.01f) return;
    const float vh = std::max(120.0f, viewportHeight);
    const float resist = computeOverscrollResistance(offset.value, vh);
    const float maxPull = vh * 0.32f;
    offset.value = std::clamp(offset.value + residualDelta * resist, -maxPull, maxPull);
    // Inject gentle elastic kick velocity that immediately pulls back smoothly (~500ms).
    offset.setTarget(0.0f, kCouiSpringOverscrollReturn);
}

bool CouiOverscroll::step(float dt) noexcept {
    return offset.step(dt);
}

void CouiOverscroll::reset() noexcept {
    offset.snap(0.0f);
}

CouiScaleVisibility::CouiScaleVisibility() noexcept {
    scale.snap(0.90f);
    scale.posEpsilon = 0.0005f;
    scale.velEpsilon = 0.003f;
    opacity.snap(0.0f);
    opacity.posEpsilon = 0.002f;
    opacity.velEpsilon = 0.01f;
    offsetY.snap(-8.0f);
    offsetY.posEpsilon = 0.08f;
    offsetY.velEpsilon = 0.4f;
}

void CouiScaleVisibility::setVisible(bool show, bool animate) noexcept {
    if (!initialized || !animate) {
        initialized = true;
        visible = show;
        scale.snap(show ? 1.0f : 0.90f);
        opacity.snap(show ? 1.0f : 0.0f);
        offsetY.snap(show ? 0.0f : -8.0f);
        return;
    }
    if (visible == show) return;
    visible = show;
    if (show) {
        scale.setTarget(1.0f, kCouiSpringMenuOpenScale);
        opacity.setTarget(1.0f, kCouiSpringMenuOpenOpacity);
        offsetY.setTarget(0.0f, kCouiSpringMenuOpenPath);
    } else {
        scale.setTarget(0.90f, kCouiSpringMenuCloseScale);
        opacity.setTarget(0.0f, kCouiSpringMenuCloseOpacity);
        offsetY.setTarget(-8.0f, kCouiSpringMenuClosePath);
    }
}

bool CouiScaleVisibility::step(float dt) noexcept {
    const bool a = scale.step(dt);
    const bool b = opacity.step(dt);
    const bool c = offsetY.step(dt);
    return a || b || c;
}

void CouiMotionEngine::syncFromLayout(const LayoutTree& tree, const ControlCenterState& state) {
    const bool animate = hasSyncedOnce_;
    std::unordered_map<std::string, bool> presentPopups;

    for (const auto& item : tree.items) {
        if (item.kind == LayoutItemKind::NavItem && item.active) {
            navPill_.setTargetRect(item.rect, animate);
        } else if (item.kind == LayoutItemKind::SwitchRow) {
            switchMotions_[item.id].syncChecked(item.active, animate);
        } else if (item.kind == LayoutItemKind::ThickSlider) {
            const float span = std::max(1.0f, item.maxValue - item.minValue);
            const float norm = std::clamp((item.value - item.minValue) / span, 0.0f, 1.0f);
            const bool isDragging = (!state.draggingSliderId.empty() && state.draggingSliderId == item.id);
            const bool hoveredOrFocused = (state.hoveredId == item.id || state.focusedId == item.id);
            seekBarMotions_[item.id].syncTarget(norm, isDragging, hoveredOrFocused, animate);
        } else if (item.kind == LayoutItemKind::SegmentedControl || item.kind == LayoutItemKind::ThemeSegment) {
            auto& segSpring = segmentedMotions_[item.id];
            const float targetIdx = static_cast<float>(std::max(0, item.selectedIndex));
            if (!animate || (!segSpring.active && segSpring.params.response == 0.35f && segSpring.value == 0.0f &&
                             segSpring.target == 0.0f)) {
                segSpring.params = kCouiSpringNavPill;
                segSpring.posEpsilon = 0.002f;
                segSpring.velEpsilon = 0.01f;
                segSpring.snap(targetIdx);
            } else {
                segSpring.setTarget(targetIdx, kCouiSpringNavPill);
            }
        }

        if (isAnimatedPopupId(item.id)) {
            presentPopups[item.id] = true;
            auto& pop = popupMotions_[item.id];
            if (!pop.initialized) {
                pop.setVisible(false, false);
                pop.setVisible(true, animate);
            } else {
                pop.setVisible(true, animate);
            }
        }
    }

    // Animate out any popup that disappeared from layout.
    for (auto& [id, pop] : popupMotions_) {
        if (!presentPopups.contains(id)) {
            pop.setVisible(false, animate);
        }
    }

    // Track search capsule focus subtle expansion.
    const bool searchFocused = (state.focusedId == "input_settings_search");
    auto& searchPop = popupMotions_["__search_focus"];
    if (!searchPop.initialized) {
        searchPop.setVisible(searchFocused, false);
    } else {
        searchPop.setVisible(searchFocused, animate);
    }

    hasSyncedOnce_ = true;
}

void CouiMotionEngine::onPointerDown(const LayoutItem& item) {
    if (!item.interactive) return;
    const float area = std::max(1.0f, item.rect.w * item.rect.h);
    const bool capsule = isCapsulePressKind(item.kind);
    pressMotions_[item.id].setPressed(true, capsule, area);
}

void CouiMotionEngine::onPointerUp(std::string_view pressedId) {
    if (pressedId.empty()) return;
    if (auto it = pressMotions_.find(std::string(pressedId)); it != pressMotions_.end()) {
        it->second.setPressed(false, it->second.isCapsule, 10000.0f);
    }
}

void CouiMotionEngine::onPageChanged(PageId prevPage, PageId nextPage) {
    if (prevPage == nextPage) return;
    pageTransition_.start(static_cast<int>(prevPage), static_cast<int>(nextPage));
    overscroll_.reset();
}

void CouiMotionEngine::onWheelOverscroll(float residualDelta, float viewportHeight) {
    overscroll_.applyOverscrollDelta(residualDelta, viewportHeight);
}

void CouiMotionEngine::resetOverscroll() noexcept {
    overscroll_.reset();
}

void CouiMotionEngine::notifyScrollActivity() noexcept {
    if (!scrollbarInitialized_) {
        scrollbarInitialized_ = true;
        scrollbarOpacity_.posEpsilon = 0.004f;
        scrollbarOpacity_.velEpsilon = 0.01f;
        scrollbarOpacity_.snap(0.0f);
        scrollbarWidth_.posEpsilon = 0.02f;
        scrollbarWidth_.velEpsilon = 0.08f;
        scrollbarWidth_.snap(4.0f);
    }
    scrollbarHoldTimer_ = 1.2f;
    scrollbarOpacity_.setTarget(1.0f, CouiSpringParams{0.18f, 0.0f});
    scrollbarWidth_.setTarget((scrollbarHovered_ || scrollbarDragging_) ? 7.0f : 4.0f, CouiSpringParams{0.20f, 0.0f});
}

void CouiMotionEngine::setScrollbarHovered(bool hovered) noexcept {
    if (!scrollbarInitialized_) {
        scrollbarInitialized_ = true;
        scrollbarOpacity_.posEpsilon = 0.004f;
        scrollbarOpacity_.velEpsilon = 0.01f;
        scrollbarOpacity_.snap(0.0f);
        scrollbarWidth_.posEpsilon = 0.02f;
        scrollbarWidth_.velEpsilon = 0.08f;
        scrollbarWidth_.snap(4.0f);
    }
    if (scrollbarHovered_ == hovered) return;
    scrollbarHovered_ = hovered;
    if (hovered || scrollbarDragging_) {
        scrollbarHoldTimer_ = 1.2f;
        scrollbarOpacity_.setTarget(1.0f, CouiSpringParams{0.18f, 0.0f});
        scrollbarWidth_.setTarget(7.0f, CouiSpringParams{0.20f, 0.0f});
    } else {
        scrollbarHoldTimer_ = 0.65f;
        scrollbarWidth_.setTarget(4.0f, CouiSpringParams{0.24f, 0.0f});
    }
}

void CouiMotionEngine::setScrollbarDragging(bool dragging) noexcept {
    if (!scrollbarInitialized_) {
        scrollbarInitialized_ = true;
        scrollbarOpacity_.posEpsilon = 0.004f;
        scrollbarOpacity_.velEpsilon = 0.01f;
        scrollbarOpacity_.snap(0.0f);
        scrollbarWidth_.posEpsilon = 0.02f;
        scrollbarWidth_.velEpsilon = 0.08f;
        scrollbarWidth_.snap(4.0f);
    }
    if (scrollbarDragging_ == dragging) return;
    scrollbarDragging_ = dragging;
    if (dragging) {
        scrollbarHoldTimer_ = 1.2f;
        scrollbarOpacity_.setTarget(1.0f, CouiSpringParams{0.16f, 0.0f});
        scrollbarWidth_.setTarget(7.0f, CouiSpringParams{0.18f, 0.0f});
    } else if (!scrollbarHovered_) {
        scrollbarHoldTimer_ = 0.85f;
        scrollbarWidth_.setTarget(4.0f, CouiSpringParams{0.24f, 0.0f});
    }
}

bool CouiMotionEngine::tick(float dt) {
    const float clampedDt = std::clamp(dt, 0.0f, 0.05f);
    bool anyActive = false;

    for (auto it = pressMotions_.begin(); it != pressMotions_.end();) {
        const bool active = it->second.step(clampedDt);
        anyActive = anyActive || active;
        if (it->second.isAtRest()) {
            it = pressMotions_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto& [id, sw] : switchMotions_) {
        anyActive = sw.step(clampedDt) || anyActive;
    }

    for (auto& [id, sb] : seekBarMotions_) {
        anyActive = sb.step(clampedDt) || anyActive;
    }

    for (auto& [id, seg] : segmentedMotions_) {
        anyActive = seg.step(clampedDt) || anyActive;
    }

    for (auto it = popupMotions_.begin(); it != popupMotions_.end();) {
        const bool active = it->second.step(clampedDt);
        anyActive = anyActive || active;
        if (!it->second.visible && !active && it->first != "__search_focus") {
            it = popupMotions_.erase(it);
        } else {
            ++it;
        }
    }

    anyActive = navPill_.step(clampedDt) || anyActive;
    anyActive = pageTransition_.step(clampedDt) || anyActive;
    anyActive = overscroll_.step(clampedDt) || anyActive;

    if (scrollbarInitialized_) {
        if (!scrollbarHovered_ && !scrollbarDragging_ && scrollbarHoldTimer_ > 0.0f) {
            scrollbarHoldTimer_ = std::max(0.0f, scrollbarHoldTimer_ - clampedDt);
            if (scrollbarHoldTimer_ <= 0.0f) {
                scrollbarOpacity_.setTarget(0.0f, CouiSpringParams{0.28f, 0.0f});
                scrollbarWidth_.setTarget(4.0f, CouiSpringParams{0.24f, 0.0f});
            }
            anyActive = true;
        }
        anyActive = scrollbarOpacity_.step(clampedDt) || anyActive;
        anyActive = scrollbarWidth_.step(clampedDt) || anyActive;
    }

    return anyActive;
}

bool CouiMotionEngine::hasActiveAnimations() const noexcept {
    if (navPill_.isActive() || pageTransition_.active || overscroll_.isActive()) {
        return true;
    }
    if (scrollbarInitialized_) {
        if (scrollbarOpacity_.active || scrollbarWidth_.active) return true;
        if (!scrollbarHovered_ && !scrollbarDragging_ && scrollbarHoldTimer_ > 0.0f) return true;
    }
    for (const auto& [id, pm] : pressMotions_) {
        if (pm.isActive()) return true;
    }
    for (const auto& [id, sw] : switchMotions_) {
        if (sw.isActive()) return true;
    }
    for (const auto& [id, sb] : seekBarMotions_) {
        if (sb.isActive()) return true;
    }
    for (const auto& [id, seg] : segmentedMotions_) {
        if (seg.active) return true;
    }
    for (const auto& [id, pop] : popupMotions_) {
        if (pop.isActive()) return true;
    }
    return false;
}

float CouiMotionEngine::scrollbarOpacity() const noexcept {
    if (!scrollbarInitialized_) return 0.0f;
    return std::clamp(scrollbarOpacity_.value, 0.0f, 1.0f);
}

float CouiMotionEngine::scrollbarWidth() const noexcept {
    if (!scrollbarInitialized_) return 4.0f;
    return std::clamp(scrollbarWidth_.value, 4.0f, 7.0f);
}

float CouiMotionEngine::pressScaleFor(std::string_view id) const noexcept {
    if (auto it = pressMotions_.find(std::string(id)); it != pressMotions_.end()) {
        return it->second.scale.value;
    }
    return 1.0f;
}

float CouiMotionEngine::pressOverlayProgressFor(std::string_view id) const noexcept {
    if (auto it = pressMotions_.find(std::string(id)); it != pressMotions_.end()) {
        return std::clamp(it->second.overlay.value, 0.0f, 1.0f);
    }
    return 0.0f;
}

const CouiSwitchMotion* CouiMotionEngine::switchMotionFor(std::string_view id) const noexcept {
    if (auto it = switchMotions_.find(std::string(id)); it != switchMotions_.end()) {
        return &it->second;
    }
    return nullptr;
}

const CouiSeekBarMotion* CouiMotionEngine::seekBarMotionFor(std::string_view id) const noexcept {
    if (auto it = seekBarMotions_.find(std::string(id)); it != seekBarMotions_.end()) {
        return &it->second;
    }
    return nullptr;
}

float CouiMotionEngine::segmentedIndexFor(std::string_view id, int fallbackIndex) const noexcept {
    if (auto it = segmentedMotions_.find(std::string(id)); it != segmentedMotions_.end()) {
        return it->second.value;
    }
    return static_cast<float>(std::max(0, fallbackIndex));
}

std::optional<Rect> CouiMotionEngine::navPillRect() const noexcept {
    if (!navPill_.initialized) return std::nullopt;
    return navPill_.currentRect();
}

const CouiScaleVisibility* CouiMotionEngine::popupMotionFor(std::string_view id) const noexcept {
    if (auto it = popupMotions_.find(std::string(id)); it != popupMotions_.end()) {
        return &it->second;
    }
    return nullptr;
}

} // namespace dotisle::cc
