#include "updater_ui.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <vector>

namespace ui = dotisle::updater_ui;

namespace {

void checkImpl(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
        std::exit(1);
    }
}
#define TEST_CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

bool rectsOverlap(const ui::RectF& a, const ui::RectF& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

bool rectInside(const ui::RectF& inner, const ui::RectF& outer) {
    return inner.left >= outer.left && inner.right <= outer.right && inner.top >= outer.top &&
           inner.bottom <= outer.bottom;
}

void testLayoutGeometry() {
    const auto progress = ui::computeLayout(false);
    const auto error = ui::computeLayout(true);

    TEST_CHECK(error.card.height() > progress.card.height());
    TEST_CHECK(rectInside(error.card, {0.f, 0.f, error.winW, error.winH}));
    TEST_CHECK(rectInside(error.iconTile, error.card));
    TEST_CHECK(rectInside(error.closeBtn, error.card));
    TEST_CHECK(rectInside(error.retryBtn, error.card));
    TEST_CHECK(rectInside(error.relaunchBtn, error.card));
    TEST_CHECK(rectInside(error.viewLogBtn, error.card));

    // Action buttons sit on one aligned horizontal row without overlapping.
    TEST_CHECK(error.retryBtn.top == error.relaunchBtn.top);
    TEST_CHECK(error.relaunchBtn.top == error.viewLogBtn.top);
    TEST_CHECK(error.retryBtn.bottom == error.relaunchBtn.bottom);
    TEST_CHECK(error.relaunchBtn.bottom == error.viewLogBtn.bottom);
    TEST_CHECK(!rectsOverlap(error.retryBtn, error.relaunchBtn));
    TEST_CHECK(!rectsOverlap(error.relaunchBtn, error.viewLogBtn));
    TEST_CHECK(!rectsOverlap(error.retryBtn, error.viewLogBtn));
    TEST_CHECK(!rectsOverlap(error.iconTile, error.closeBtn));

    // Action row sits cleanly above footer divider.
    TEST_CHECK(error.retryBtn.bottom < error.footerDividerY);
    TEST_CHECK(error.footerDividerY < error.footerTextTop);
    TEST_CHECK(error.footerTextBottom < error.card.bottom);
}

void testHitTestingAcrossDpi() {
    const auto layout = ui::computeLayout(true);
    const float scales[] = {1.0f, 1.25f, 1.5f, 2.0f};

    for (float scale : scales) {
        auto centerPx = [&](const ui::RectF& r) -> std::pair<int, int> {
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            return {static_cast<int>(std::lround(cx * scale)), static_cast<int>(std::lround(cy * scale))};
        };

        auto [rx, ry] = centerPx(layout.retryBtn);
        auto [lx, ly] = centerPx(layout.relaunchBtn);
        auto [vx, vy] = centerPx(layout.viewLogBtn);
        auto [cx, cy] = centerPx(layout.closeBtn);

        // Normal progress mode is click-through (no hit targets).
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(rx, scale), ui::clientPxToDip(ry, scale), false,
                                      true) == ui::ControlId::none);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(cx, scale), ui::clientPxToDip(cy, scale), false,
                                      true) == ui::ControlId::none);

        // Interactive failure mode with retry enabled.
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(rx, scale), ui::clientPxToDip(ry, scale), true, true) ==
                   ui::ControlId::retry);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(lx, scale), ui::clientPxToDip(ly, scale), true, true) ==
                   ui::ControlId::relaunch);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(vx, scale), ui::clientPxToDip(vy, scale), true, true) ==
                   ui::ControlId::viewLog);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(cx, scale), ui::clientPxToDip(cy, scale), true, true) ==
                   ui::ControlId::close);

        // SHA-256 failure disables Retry Install hit target while keeping Relaunch/Log/Close active.
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(rx, scale), ui::clientPxToDip(ry, scale), true,
                                      false) == ui::ControlId::none);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(lx, scale), ui::clientPxToDip(ly, scale), true,
                                      false) == ui::ControlId::relaunch);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(vx, scale), ui::clientPxToDip(vy, scale), true,
                                      false) == ui::ControlId::viewLog);
        TEST_CHECK(ui::hitTestControl(layout, ui::clientPxToDip(cx, scale), ui::clientPxToDip(cy, scale), true,
                                      false) == ui::ControlId::close);
    }
}

void testKeyboardFocusAndEscape() {
    // 1. Retry-enabled failure state
    ui::RecoveryUiState st{};
    st.failed = true;
    st.canRetry = true;
    st.focused = ui::defaultFocusControl(st.canRetry);
    TEST_CHECK(st.focused == ui::ControlId::retry);

    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::relaunch);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::viewLog);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::close);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::retry);

    // Reverse Tab
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, true, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::close);

    // Enter activates focused control (close -> relaunch)
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::enter, false, st) == ui::UiCommand::relaunch);

    // Arrow right wraps back to retry, Space activates retry
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::right, false, st) == ui::UiCommand::none);
    TEST_CHECK(st.focused == ui::ControlId::retry);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::space, false, st) == ui::UiCommand::retry);

    // Escape ALWAYS relaunches DotIsle regardless of focused control
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::escape, false, st) == ui::UiCommand::relaunch);

    // 2. SHA-256 failure state (canRetry = false) skips retry in Tab order
    ui::RecoveryUiState shaSt{};
    shaSt.failed = true;
    shaSt.canRetry = false;
    shaSt.focused = ui::defaultFocusControl(shaSt.canRetry);
    TEST_CHECK(shaSt.focused == ui::ControlId::relaunch);

    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, shaSt) == ui::UiCommand::none);
    TEST_CHECK(shaSt.focused == ui::ControlId::viewLog);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::enter, false, shaSt) == ui::UiCommand::viewLog);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, shaSt) == ui::UiCommand::none);
    TEST_CHECK(shaSt.focused == ui::ControlId::close);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::tab, false, shaSt) == ui::UiCommand::none);
    TEST_CHECK(shaSt.focused == ui::ControlId::relaunch);
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::escape, false, shaSt) == ui::UiCommand::relaunch);
    TEST_CHECK(ui::commandForControl(ui::ControlId::retry, false) == ui::UiCommand::none);

    // 3. Non-failed state ignores keys
    ui::RecoveryUiState okSt{};
    okSt.failed = false;
    TEST_CHECK(ui::handleKeyAction(ui::KeyCode::escape, false, okSt) == ui::UiCommand::none);
}

void testFailureRetryPolicy() {
    TEST_CHECK(!ui::canRetryFailure(ui::FailureKind::sha256));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::processStop));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::extract));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::payloadValidate));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::fileReplace));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::launch));
    TEST_CHECK(ui::canRetryFailure(ui::FailureKind::exception));
}

void testPerMonitorDpiAndWorkAreaPlacement() {
    const std::vector<ui::MonitorCandidate> monitors = {
        {0, 0, 1920, 1040, 96, true, L"\\\\?\\DISPLAY#PRIMARY#1", L"\\\\.\\DISPLAY1"},
        {1920, 0, 4480, 1392, 144, false, L"\\\\?\\DISPLAY#SECONDARY#2", L"\\\\.\\DISPLAY2"},
    };

    // Match secondary 150% monitor by ID (case-insensitive)
    const size_t secIdx = ui::resolveTargetDisplayIndex(monitors, L"\\\\?\\display#secondary#2");
    TEST_CHECK(secIdx == 1);
    const auto secPlace = ui::computeOverlayPlacement(monitors[secIdx]);
    TEST_CHECK(std::fabs(secPlace.dpiScale - 1.5f) < 0.001f);
    TEST_CHECK(secPlace.pxW == static_cast<uint32_t>(std::lround(ui::kWinW * 1.5f)));
    TEST_CHECK(secPlace.pxH == static_cast<uint32_t>(std::lround(ui::kWinH * 1.5f)));
    // Centered inside secondary work area [1920, 4480)
    const int expectedSecX = 1920 + ((4480 - 1920) - static_cast<int>(secPlace.pxW)) / 2;
    TEST_CHECK(secPlace.winX == expectedSecX);
    TEST_CHECK(secPlace.winX >= monitors[secIdx].workLeft);
    TEST_CHECK(secPlace.winX + static_cast<int>(secPlace.pxW) <= monitors[secIdx].workRight);
    TEST_CHECK(secPlace.winY >= monitors[secIdx].workTop);
    TEST_CHECK(secPlace.winY + static_cast<int>(secPlace.pxH) <= monitors[secIdx].workBottom);

    // Match by device name
    TEST_CHECK(ui::resolveTargetDisplayIndex(monitors, L"\\\\.\\display2") == 1);

    // Unknown or empty display falls back to primary
    TEST_CHECK(ui::resolveTargetDisplayIndex(monitors, L"unknown-monitor") == 0);
    TEST_CHECK(ui::resolveTargetDisplayIndex(monitors, L"") == 0);

    // Display arg sanitizer strips quotes/newlines/trailing backslashes
    TEST_CHECK(ui::sanitizeDisplayArg(L"\\\\?\\DISPLAY#SEC\"2\\\r\n") == L"\\\\?\\DISPLAY#SEC2");
}

void testResponsiveTextScaleLayout() {
    // At 1.0x text scale with default metrics, responsive layout matches computeLayout(true)
    const auto base = ui::computeLayout(true);
    const auto resp1 = ui::computeResponsiveLayout(true, 1.0f, ui::kCardW, 118.f, 22.f);
    TEST_CHECK(std::fabs(resp1.card.width() - base.card.width()) < 0.01f);
    TEST_CHECK(std::fabs(resp1.card.height() - base.card.height()) < 0.01f);
    TEST_CHECK(std::fabs(resp1.retryBtn.top - base.retryBtn.top) < 0.01f);

    // At 1.75x text scale with taller wrapped copy, controls stay inside card and non-overlapping
    const float wideCard = ui::kCardW * (1.f + (1.75f - 1.f) * 0.45f);
    const auto respWide = ui::computeResponsiveLayout(true, 1.75f, wideCard, 175.f, 36.f);
    TEST_CHECK(respWide.card.height() > base.card.height());
    TEST_CHECK(rectInside(respWide.card, {0.f, 0.f, respWide.winW, respWide.winH}));
    TEST_CHECK(rectInside(respWide.closeBtn, respWide.card));
    TEST_CHECK(rectInside(respWide.retryBtn, respWide.card));
    TEST_CHECK(rectInside(respWide.relaunchBtn, respWide.card));
    TEST_CHECK(rectInside(respWide.viewLogBtn, respWide.card));
    TEST_CHECK(!rectsOverlap(respWide.retryBtn, respWide.relaunchBtn));
    TEST_CHECK(!rectsOverlap(respWide.relaunchBtn, respWide.viewLogBtn));
    TEST_CHECK(respWide.retryBtn.bottom < respWide.footerDividerY);
    TEST_CHECK(respWide.footerDividerY < respWide.footerTextTop);
    TEST_CHECK(respWide.footerTextBottom < respWide.card.bottom);

    // Hit-testing works accurately against the scaled layout
    const float rx = (respWide.retryBtn.left + respWide.retryBtn.right) * 0.5f;
    const float ry = (respWide.retryBtn.top + respWide.retryBtn.bottom) * 0.5f;
    TEST_CHECK(ui::hitTestControl(respWide, rx, ry, true, true) == ui::ControlId::retry);
    TEST_CHECK(ui::hitTestControl(respWide, rx, ry, true, false) == ui::ControlId::none);
}

} // namespace

int main() {
    testLayoutGeometry();
    testHitTestingAcrossDpi();
    testKeyboardFocusAndEscape();
    testFailureRetryPolicy();
    testPerMonitorDpiAndWorkAreaPlacement();
    testResponsiveTextScaleLayout();
    std::cout << "updater_ui_test: all assertions passed\n";
    return 0;
}
