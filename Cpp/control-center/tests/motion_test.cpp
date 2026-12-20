#include "cc/controller.h"
#include "cc/m3e_primitives.h"
#include "cc/motion.h"
#include "test_check.h"

#include <algorithm>
#include <cmath>
#include <iostream>

using namespace dotisle::cc;

namespace {

void testCouiSpringAnalyticalAndInterruptibleRetargeting() {
    // 1. Underdamped spring (bounce = 0.30 -> zeta = 0.70) overshoots smoothly and converges to target
    CouiSpring sp{};
    sp.snap(0.0f);
    sp.setTarget(1.0f, kCouiSpringSwitch); // response=0.40, bounce=0.30
    CC_CHECK(sp.active);

    float maxVal = 0.0f;
    for (int i = 0; i < 240; ++i) {
        sp.step(1.0f / 120.0f);
        maxVal = std::max(maxVal, sp.value);
    }
    CC_CHECK(maxVal > 1.01f); // underdamped bounce > 0 overshoots smoothly
    CC_CHECK(!sp.active);
    CC_CHECK(std::abs(sp.value - 1.0f) < 1e-4f);
    CC_CHECK(std::abs(sp.velocity) < 1e-4f);

    // 2. Critically damped spring (bounce = 0.0 -> zeta = 1.0) has zero overshoot
    CouiSpring crit{};
    crit.snap(0.0f);
    crit.setTarget(1.0f, kCouiSpringMenuCloseScale); // response=0.21, bounce=0.0
    float critMax = 0.0f;
    for (int i = 0; i < 180; ++i) {
        crit.step(1.0f / 120.0f);
        critMax = std::max(critMax, crit.value);
    }
    CC_CHECK(critMax <= 1.001f);
    CC_CHECK(!crit.active);
    CC_CHECK(std::abs(crit.value - 1.0f) < 1e-4f);

    // 3. Interruptible mid-flight retargeting preserves exact position and velocity (zero hard jump)
    CouiSpring retarget{};
    retarget.snap(0.0f);
    retarget.setTarget(1.0f, kCouiSpringSwitch);
    for (int i = 0; i < 12; ++i) {
        retarget.step(1.0f / 120.0f);
    }
    const float midPos = retarget.value;
    const float midVel = retarget.velocity;
    CC_CHECK(midPos > 0.1f && midPos < 0.9f);
    CC_CHECK(midVel > 0.5f);

    // Reverse direction mid-flight
    retarget.setTarget(0.0f, kCouiSpringSwitch);
    CC_CHECK(std::abs(retarget.value - midPos) < 1e-6f);
    CC_CHECK(std::abs(retarget.velocity - midVel) < 1e-6f);
    CC_CHECK(retarget.active);

    // Next tiny step continues smoothly from positive velocity before curving back to 0
    retarget.step(1.0f / 240.0f);
    CC_CHECK(retarget.value > midPos);

    for (int i = 0; i < 360; ++i) {
        retarget.step(1.0f / 120.0f);
    }
    CC_CHECK(!retarget.active);
    CC_CHECK(std::abs(retarget.value) < 1e-4f);
}

void testCouiPressMotionAreaScalingAndRebound() {
    // Area scaling: small chip -> 0.94, large card -> 0.97
    CC_CHECK(std::abs(computePressScaleForArea(1200.0f) - 0.94f) < 1e-4f);
    CC_CHECK(std::abs(computePressScaleForArea(30000.0f) - 0.97f) < 1e-4f);
    const float midScale = computePressScaleForArea(14200.0f);
    CC_CHECK(midScale > 0.95f && midScale < 0.96f);

    // Card press (response=0.25, bounce=0) -> release (response=0.50, bounce=0.60)
    CouiPressMotion cardPress{};
    cardPress.setPressed(true, false, 26000.0f);
    CC_CHECK(cardPress.isActive());
    CC_CHECK(std::abs(cardPress.scale.params.response - 0.25f) < 1e-5f);
    CC_CHECK(std::abs(cardPress.scale.params.bounce - 0.0f) < 1e-5f);
    for (int i = 0; i < 20; ++i) {
        cardPress.step(1.0f / 120.0f);
    }
    CC_CHECK(cardPress.scale.value < 0.99f && cardPress.scale.value >= 0.969f);
    CC_CHECK(cardPress.overlay.value > 0.5f);

    cardPress.setPressed(false, false, 26000.0f);
    CC_CHECK(std::abs(cardPress.scale.params.response - 0.50f) < 1e-5f);
    CC_CHECK(std::abs(cardPress.scale.params.bounce - 0.60f) < 1e-5f);
    float peakScale = 0.0f;
    for (int i = 0; i < 360; ++i) {
        cardPress.step(1.0f / 120.0f);
        peakScale = std::max(peakScale, cardPress.scale.value);
    }
    CC_CHECK(peakScale > 1.005f); // elastic bounce rebound past 1.0 before settling
    CC_CHECK(cardPress.isAtRest());
    CC_CHECK(std::abs(cardPress.scale.value - 1.0f) < 1e-3f);
    CC_CHECK(cardPress.overlay.value < 0.003f);

    // Capsule button press (response=0.30, bounce=0) -> release (response=0.50, bounce=0.50)
    CouiPressMotion capPress{};
    capPress.setPressed(true, true, 2400.0f);
    CC_CHECK(std::abs(capPress.scale.params.response - 0.30f) < 1e-5f);
    capPress.setPressed(false, true, 2400.0f);
    CC_CHECK(std::abs(capPress.scale.params.response - 0.50f) < 1e-5f);
    CC_CHECK(std::abs(capPress.scale.params.bounce - 0.50f) < 1e-5f);
}

void testCouiSwitchElasticStretchAndGeometry() {
    // Endpoints have zero stretch (1.0x); mid-travel p ≈ 0.347 peaks at ~1.30x
    CC_CHECK(std::abs(computeSwitchThumbWidthScale(0.0f, true) - 1.0f) < 1e-4f);
    CC_CHECK(std::abs(computeSwitchThumbWidthScale(1.0f, true) - 1.0f) < 1e-4f);
    const float peakStretch = computeSwitchThumbWidthScale(0.347f, true);
    CC_CHECK(peakStretch > 1.295f && peakStretch <= 1.305f);
    const float reversePeak = computeSwitchThumbWidthScale(1.0f - 0.347f, false);
    CC_CHECK(reversePeak > 1.295f && reversePeak <= 1.305f);

    // CouiSwitchMotion animates from off -> on with stretch and converges to rest
    CouiSwitchMotion sw{};
    sw.syncChecked(false, false);
    CC_CHECK(!sw.isActive());
    sw.syncChecked(true, true);
    CC_CHECK(sw.isActive());

    float maxStretchObserved = 1.0f;
    for (int i = 0; i < 240; ++i) {
        sw.step(1.0f / 120.0f);
        maxStretchObserved = std::max(maxStretchObserved, sw.thumbWidthScale());
    }
    CC_CHECK(maxStretchObserved > 1.25f);
    CC_CHECK(!sw.isActive());
    CC_CHECK(std::abs(sw.thumbWidthScale() - 1.0f) < 1e-4f);

    // Geometry keeps stretched thumb strictly inside the 44x24px track
    const Rect row{0.0f, 0.0f, 360.0f, 52.0f};
    const CouiSwitchGeometry g = computeCouiSwitchGeometry(row, true, false, 16.0f, 0.347f, 1.30f);
    CC_CHECK(g.thumbRect.w > kCouiSwitchThumbDiameter * 1.29f);
    CC_CHECK(g.thumbRect.x >= g.track.x + 2.9f);
    CC_CHECK(g.thumbRect.right() <= g.track.right() - 2.9f);
}

void testCouiOverscrollResistanceAndRebound() {
    // Resistance formula: 0.4 * (1 - |offset| / viewportHeight)
    CC_CHECK(std::abs(computeOverscrollResistance(0.0f, 800.0f) - 0.4f) < 1e-4f);
    CC_CHECK(std::abs(computeOverscrollResistance(400.0f, 800.0f) - 0.2f) < 1e-4f);

    CouiOverscroll ov{};
    CC_CHECK(!ov.isActive());
    ov.applyOverscrollDelta(-120.0f, 800.0f);
    CC_CHECK(ov.isActive());
    CC_CHECK(ov.currentOffset() < -40.0f && ov.currentOffset() > -55.0f);

    // Rebounds smoothly to 0 within ~500-900ms with zero oscillation at rest
    for (int i = 0; i < 180; ++i) {
        ov.step(1.0f / 120.0f);
    }
    CC_CHECK(!ov.isActive());
    CC_CHECK(std::abs(ov.currentOffset()) < 0.2f);
}

void testCouiMenuMotionAndPageTransition() {
    // 3-channel menu open (bouncy scale/path) & zero-overshoot close
    CouiMenuMotion menu{};
    menu.setVisible(false, false);
    CC_CHECK(!menu.isActive());
    menu.setVisible(true, true);
    CC_CHECK(menu.isActive());
    CC_CHECK(std::abs(menu.scale.params.response - 0.40f) < 1e-5f);
    CC_CHECK(std::abs(menu.scale.params.bounce - 0.20f) < 1e-5f);
    CC_CHECK(std::abs(menu.opacity.params.response - 0.27f) < 1e-5f);
    CC_CHECK(std::abs(menu.offsetY.params.response - 0.29f) < 1e-5f);
    CC_CHECK(std::abs(menu.offsetY.params.bounce - 0.13f) < 1e-5f);

    for (int i = 0; i < 240; ++i) {
        menu.step(1.0f / 120.0f);
    }
    CC_CHECK(!menu.isActive());
    CC_CHECK(std::abs(menu.scale.value - 1.0f) < 1e-3f);
    CC_CHECK(std::abs(menu.opacity.value - 1.0f) < 1e-3f);

    menu.setVisible(false, true);
    CC_CHECK(std::abs(menu.scale.params.response - 0.21f) < 1e-5f);
    CC_CHECK(std::abs(menu.scale.params.bounce - 0.0f) < 1e-5f);
    CC_CHECK(std::abs(menu.opacity.params.response - 0.23f) < 1e-5f);
    for (int i = 0; i < 180; ++i) {
        menu.step(1.0f / 120.0f);
    }
    CC_CHECK(!menu.isActive());
    CC_CHECK(!menu.shouldRender());

    // Interruptible 340ms cubic-bezier(0.20, 0, 0, 1) page transition
    CouiPageTransition pt{};
    pt.start(0, 3);
    CC_CHECK(pt.active);
    pt.step(0.10f);
    CC_CHECK(pt.active);
    CC_CHECK(pt.currentOpacity > 0.4f && pt.currentOpacity < 1.0f);

    // Rapidly interrupt with another page switch
    pt.start(3, 1);
    CC_CHECK(pt.active);
    CC_CHECK(pt.direction == -1);
    for (int i = 0; i < 60; ++i) {
        pt.step(1.0f / 120.0f);
    }
    CC_CHECK(!pt.active);
    CC_CHECK(std::abs(pt.currentOffsetY) < 1e-4f);
    CC_CHECK(std::abs(pt.currentOpacity - 1.0f) < 1e-4f);
}

void testControllerMotionLifecycleAndIdleConvergence() {
    ControlCenterState state{};
    Controller ctrl(state);
    ctrl.setViewport(1200.0f, 780.0f);
    const auto& initialTree = ctrl.cachedLayout();

    // Initial idle state must have zero active animations (0 idle CPU)
    CC_CHECK(!ctrl.hasActiveAnimations());

    // Click a SwitchRow -> triggers press + switch spring animations
    const auto* sw = initialTree.findById("tile_island_visible");
    CC_CHECK(sw != nullptr);
    const float sx = sw->rect.x + sw->rect.w * 0.5f;
    const float sy = sw->rect.y + sw->rect.h * 0.5f;
    CC_CHECK(ctrl.onPointerDown(sx, sy));
    CC_CHECK(ctrl.hasActiveAnimations());
    CC_CHECK(ctrl.onPointerUp(sx, sy));
    CC_CHECK(ctrl.hasActiveAnimations());

    // Switch page via nav item -> triggers nav pill spring + page slide transition
    const auto* nav = ctrl.cachedLayout().findById("nav_widgets");
    CC_CHECK(nav != nullptr);
    const float nx = nav->rect.x + nav->rect.w * 0.5f;
    const float ny = nav->rect.y + nav->rect.h * 0.5f;
    CC_CHECK(ctrl.onPointerDown(nx, ny));
    CC_CHECK(ctrl.onPointerUp(nx, ny));
    CC_CHECK(state.activePage == PageId::Widgets);
    CC_CHECK(ctrl.hasActiveAnimations());
    CC_CHECK(ctrl.motionEngine().pageTransition().active);

    // Wheel up at top edge -> triggers overscroll rubber-band
    CC_CHECK(ctrl.onWheel(-120.0f));
    CC_CHECK(ctrl.motionEngine().overscrollOffset() < -10.0f);
    CC_CHECK(ctrl.hasActiveAnimations());

    // Pointer hover + down then pointer leave -> releases hover/press state and rebounds cleanly
    CC_CHECK(ctrl.onPointerMove(nx, ny));
    CC_CHECK(state.hoveredId == "nav_widgets");
    CC_CHECK(ctrl.onPointerDown(nx, ny));
    CC_CHECK(state.pressedId == "nav_widgets");
    CC_CHECK(ctrl.onPointerLeave());
    CC_CHECK(state.pressedId.empty());
    CC_CHECK(state.hoveredId.empty());
    CC_CHECK(ctrl.hasActiveAnimations());

    // Advance 3 seconds at 120Hz -> every single animation must converge cleanly to idle (0 CPU)
    for (int i = 0; i < 360; ++i) {
        ctrl.tickAnimations(1.0f / 120.0f);
    }
    CC_CHECK(!ctrl.hasActiveAnimations());
    CC_CHECK(std::abs(ctrl.motionEngine().overscrollOffset()) < 0.2f);
}

} // namespace

int main() {
    testCouiSpringAnalyticalAndInterruptibleRetargeting();
    testCouiPressMotionAreaScalingAndRebound();
    testCouiSwitchElasticStretchAndGeometry();
    testCouiOverscrollResistanceAndRebound();
    testCouiMenuMotionAndPageTransition();
    testControllerMotionLifecycleAndIdleConvergence();
    std::cout << "motion_test passed (all ColorOS 17 CouiSpring + CouiPressMotion checks green).\n";
    return 0;
}
