#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::updater_ui {

constexpr float kWinW = 488.f;
constexpr float kWinH = 296.f;
constexpr float kCardX = 24.f;
constexpr float kCardY = 24.f;
constexpr float kCardW = 440.f;
constexpr float kCardHProgress = 196.f;
constexpr float kCardHError = 244.f;
constexpr float kCardR = 28.f;
constexpr float kTopWorkAreaOffsetDip = 4.f;

struct RectF {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;

    constexpr float width() const { return right - left; }
    constexpr float height() const { return bottom - top; }

    constexpr bool contains(float x, float y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

enum class ControlId {
    none = 0,
    retry,
    relaunch,
    viewLog,
    close,
};

enum class UiCommand {
    none = 0,
    retry,
    relaunch,
    viewLog,
};

enum class FailureKind {
    sha256 = 0,
    processStop,
    extract,
    payloadValidate,
    fileReplace,
    launch,
    exception,
};

enum class KeyCode {
    none = 0,
    escape,
    tab,
    left,
    right,
    enter,
    space,
};

struct UpdaterLayout {
    float winW = kWinW;
    float winH = kWinH;
    RectF card{};
    RectF iconTile{};
    RectF closeBtn{};
    RectF retryBtn{};
    RectF relaunchBtn{};
    RectF viewLogBtn{};
    float footerDividerY = 0.f;
    float footerTextTop = 0.f;
    float footerTextBottom = 0.f;
};

struct MonitorCandidate {
    int workLeft = 0;
    int workTop = 0;
    int workRight = 0;
    int workBottom = 0;
    uint32_t dpi = 96;
    bool primary = false;
    std::wstring id;
    std::wstring device;
};

struct OverlayPlacement {
    float dpiScale = 1.f;
    uint32_t pxW = 488;
    uint32_t pxH = 296;
    int winX = 0;
    int winY = 0;
};

struct RecoveryUiState {
    bool failed = false;
    bool canRetry = true;
    bool relaunching = false;
    ControlId hovered = ControlId::none;
    ControlId pressed = ControlId::none;
    ControlId focused = ControlId::none;
};

constexpr bool canRetryFailure(FailureKind kind) {
    return kind != FailureKind::sha256;
}

inline UpdaterLayout computeLayout(bool failed) {
    UpdaterLayout layout{};
    layout.winW = kWinW;
    layout.winH = kWinH;
    const float cardH = failed ? kCardHError : kCardHProgress;
    layout.card = {kCardX, kCardY, kCardX + kCardW, kCardY + cardH};

    const float pad = 24.f;
    const float tileX = layout.card.left + pad;
    const float tileY = layout.card.top + 22.f;
    const float tileSize = 44.f;
    layout.iconTile = {tileX, tileY, tileX + tileSize, tileY + tileSize};

    const float closeSize = 30.f;
    layout.closeBtn = {
        layout.card.right - 16.f - closeSize,
        layout.card.top + 16.f,
        layout.card.right - 16.f,
        layout.card.top + 16.f + closeSize,
    };

    const float btnTop = layout.card.top + 136.f;
    const float btnH = 38.f;
    const float btnLeft = layout.card.left + pad;
    const float rightEdge = layout.card.right - pad;

    layout.retryBtn = {btnLeft, btnTop, btnLeft + 106.f, btnTop + btnH};
    layout.relaunchBtn = {layout.retryBtn.right + 10.f, btnTop, layout.retryBtn.right + 10.f + 130.f, btnTop + btnH};
    layout.viewLogBtn = {rightEdge - 102.f, btnTop, rightEdge, btnTop + btnH};

    layout.footerDividerY = layout.card.bottom - 52.f;
    layout.footerTextTop = layout.card.bottom - 38.f;
    layout.footerTextBottom = layout.card.bottom - 16.f;
    return layout;
}

inline UpdaterLayout computeResponsiveLayout(bool failed, float textScale, float cardW, float contentBottomRel, float footH) {
    const float ts = std::clamp(std::isfinite(textScale) ? textScale : 1.f, 1.f, 2.f);
    const float safeCardW = std::max(kCardW, cardW);
    const float pad = 24.f;

    UpdaterLayout layout{};
    const float tileX = kCardX + pad;
    const float tileY = kCardY + 22.f;
    const float tileSize = 44.f;
    layout.iconTile = {tileX, tileY, tileX + tileSize, tileY + tileSize};

    const float closeSize = 30.f;
    const float cardRight = kCardX + safeCardW;
    layout.closeBtn = {
        cardRight - 16.f - closeSize,
        kCardY + 16.f,
        cardRight - 16.f,
        kCardY + 16.f + closeSize,
    };

    const float safeFootH = std::max(20.f, footH);
    const float btnH = std::round(38.f * (1.f + (ts - 1.f) * 0.35f));
    const float btnGap = 10.f;
    const float availRowW = std::max(260.f, safeCardW - pad * 2.f);
    const float scaleW = 1.f + (ts - 1.f) * 0.40f;
    float retryW = std::round(106.f * scaleW);
    float relaunchW = std::round(130.f * scaleW);
    float logW = std::round(102.f * scaleW);
    const float totalW = retryW + relaunchW + logW + btnGap * 2.f;
    if (totalW > availRowW) {
        const float shrink = (availRowW - btnGap * 2.f) / (retryW + relaunchW + logW);
        retryW = std::floor(retryW * shrink);
        relaunchW = std::floor(relaunchW * shrink);
        logW = std::floor(logW * shrink);
    }

    const float btnLeft = kCardX + pad;
    const float rightEdge = cardRight - pad;
    const float btnTopRel = std::max(136.f, contentBottomRel + 14.f);
    const float btnTop = kCardY + btnTopRel;

    layout.retryBtn = {btnLeft, btnTop, btnLeft + retryW, btnTop + btnH};
    layout.relaunchBtn = {layout.retryBtn.right + btnGap, btnTop, layout.retryBtn.right + btnGap + relaunchW, btnTop + btnH};
    layout.viewLogBtn = {rightEdge - logW, btnTop, rightEdge, btnTop + btnH};

    float cardH = kCardHProgress;
    if (failed) {
        const float dividerRel = btnTopRel + btnH + 18.f;
        const float footTopRel = dividerRel + 14.f;
        const float footBotRel = footTopRel + safeFootH;
        cardH = std::max(kCardHError, footBotRel + 16.f);
        layout.footerDividerY = kCardY + dividerRel;
        layout.footerTextTop = kCardY + footTopRel;
        layout.footerTextBottom = kCardY + footBotRel;
    } else {
        const float barRelY = std::max(kCardHProgress - 64.f, std::max(22.f + tileSize + 14.f, contentBottomRel + 16.f));
        const float footTopRel = barRelY + 26.f;
        const float footBotRel = footTopRel + safeFootH;
        cardH = std::max(kCardHProgress, footBotRel + 14.f);
        layout.footerDividerY = kCardY + barRelY;
        layout.footerTextTop = kCardY + footTopRel;
        layout.footerTextBottom = kCardY + footBotRel;
    }

    layout.card = {kCardX, kCardY, cardRight, kCardY + cardH};
    layout.winW = safeCardW + kCardX * 2.f;
    layout.winH = cardH + kCardY * 2.f + 4.f;
    return layout;
}

inline float clientPxToDip(int px, float dpiScale) {
    const float safeScale = dpiScale > 0.f ? dpiScale : 1.f;
    return static_cast<float>(px) / safeScale;
}

inline bool isControlEnabled(ControlId id, bool failed, bool canRetry) {
    if (!failed) return false;
    switch (id) {
        case ControlId::retry:
            return canRetry;
        case ControlId::relaunch:
        case ControlId::viewLog:
        case ControlId::close:
            return true;
        case ControlId::none:
        default:
            return false;
    }
}

inline ControlId hitTestControl(const UpdaterLayout& layout, float dipX, float dipY, bool failed, bool canRetry) {
    if (!failed) return ControlId::none;
    if (layout.closeBtn.contains(dipX, dipY)) return ControlId::close;
    if (canRetry && layout.retryBtn.contains(dipX, dipY)) return ControlId::retry;
    if (layout.relaunchBtn.contains(dipX, dipY)) return ControlId::relaunch;
    if (layout.viewLogBtn.contains(dipX, dipY)) return ControlId::viewLog;
    return ControlId::none;
}

inline ControlId defaultFocusControl(bool canRetry) {
    return canRetry ? ControlId::retry : ControlId::relaunch;
}

inline ControlId nextFocusControl(ControlId current, bool reverse, bool canRetry) {
    std::vector<ControlId> order;
    if (canRetry) order.push_back(ControlId::retry);
    order.push_back(ControlId::relaunch);
    order.push_back(ControlId::viewLog);
    order.push_back(ControlId::close);

    auto it = std::find(order.begin(), order.end(), current);
    if (it == order.end()) {
        return reverse ? order.back() : order.front();
    }
    const size_t idx = static_cast<size_t>(it - order.begin());
    if (reverse) {
        return order[(idx + order.size() - 1) % order.size()];
    }
    return order[(idx + 1) % order.size()];
}

inline UiCommand commandForControl(ControlId id, bool canRetry) {
    switch (id) {
        case ControlId::retry:
            return canRetry ? UiCommand::retry : UiCommand::none;
        case ControlId::relaunch:
        case ControlId::close:
            return UiCommand::relaunch;
        case ControlId::viewLog:
            return UiCommand::viewLog;
        case ControlId::none:
        default:
            return UiCommand::none;
    }
}

inline UiCommand handleKeyAction(KeyCode key, bool shift, RecoveryUiState& state) {
    if (!state.failed || state.relaunching) return UiCommand::none;
    switch (key) {
        case KeyCode::escape:
            return UiCommand::relaunch;
        case KeyCode::tab:
            state.focused = nextFocusControl(state.focused, shift, state.canRetry);
            return UiCommand::none;
        case KeyCode::left:
            state.focused = nextFocusControl(state.focused, true, state.canRetry);
            return UiCommand::none;
        case KeyCode::right:
            state.focused = nextFocusControl(state.focused, false, state.canRetry);
            return UiCommand::none;
        case KeyCode::enter:
        case KeyCode::space: {
            const ControlId target = isControlEnabled(state.focused, state.failed, state.canRetry)
                                         ? state.focused
                                         : defaultFocusControl(state.canRetry);
            state.focused = target;
            return commandForControl(target, state.canRetry);
        }
        case KeyCode::none:
        default:
            return UiCommand::none;
    }
}

inline bool equalsIgnoreCase(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (std::towlower(left[i]) != std::towlower(right[i])) return false;
    }
    return true;
}

inline size_t resolveTargetDisplayIndex(const std::vector<MonitorCandidate>& monitors, std::wstring_view requestedId) {
    if (monitors.empty()) return 0;
    if (!requestedId.empty()) {
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (equalsIgnoreCase(monitors[i].id, requestedId) || equalsIgnoreCase(monitors[i].device, requestedId)) {
                return i;
            }
        }
    }
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].primary) return i;
    }
    return 0;
}

inline OverlayPlacement computeOverlayPlacement(const MonitorCandidate& monitor, float logicalW = kWinW, float logicalH = kWinH) {
    OverlayPlacement out{};
    const uint32_t effectiveDpi = monitor.dpi >= 96 ? monitor.dpi : 96;
    out.dpiScale = std::max(1.f, static_cast<float>(effectiveDpi) / 96.f);
    out.pxW = static_cast<uint32_t>(std::lround(logicalW * out.dpiScale));
    out.pxH = static_cast<uint32_t>(std::lround(logicalH * out.dpiScale));

    const int workW = std::max(0, monitor.workRight - monitor.workLeft);
    const int workH = std::max(0, monitor.workBottom - monitor.workTop);
    const int centeredX = monitor.workLeft + (workW - static_cast<int>(out.pxW)) / 2;
    const int maxX = std::max(monitor.workLeft, monitor.workRight - static_cast<int>(out.pxW));
    out.winX = std::clamp(centeredX, monitor.workLeft, maxX);

    const int desiredY = monitor.workTop + static_cast<int>(std::lround(kTopWorkAreaOffsetDip * out.dpiScale));
    const int maxY = std::max(monitor.workTop, monitor.workBottom - static_cast<int>(out.pxH));
    out.winY = workH > 0 ? std::clamp(desiredY, monitor.workTop, maxY) : monitor.workTop;
    return out;
}

inline std::wstring sanitizeDisplayArg(std::wstring_view displayId) {
    std::wstring clean;
    clean.reserve(displayId.size());
    for (wchar_t ch : displayId) {
        if (ch != L'"' && ch != L'\r' && ch != L'\n') clean.push_back(ch);
    }
    while (!clean.empty() && clean.back() == L'\\') clean.pop_back();
    return clean;
}

} // namespace dotisle::updater_ui
