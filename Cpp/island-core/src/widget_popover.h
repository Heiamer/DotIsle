#pragma once

#include "a11y_policy.h"
#include "accessible_palette.h"
#include "morph.h"
#include "overlay_geometry.h"
#include "widget_i18n.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::widget_popover {

using island::overlay::PointI;
using island::overlay::RectF;
using island::overlay::WorkAreaI;

inline constexpr int kScaleMinPct = 75;
inline constexpr int kScaleMaxPct = 200;
inline constexpr int kOpacityMinPct = 5;
inline constexpr int kOpacityMaxPct = 100;

inline constexpr float kPopoverWidthDip = 288.f;
inline constexpr float kPopoverPadDip = 12.f;
inline constexpr float kPopoverMaxHeightDip = 540.f;
inline constexpr float kActionRowHeightDip = 32.f;
inline constexpr float kActionRowGapDip = 2.f;
inline constexpr float kSeparatorHeightDip = 9.f;
inline constexpr float kClassicPopoverOuterRadiusDip = 16.f;
inline constexpr float kClassicPopoverQuickEditRadiusDip = 12.f;

// ColorOS 17 (COUI) floating popover geometry & surface helpers aligned to suqi8/coui:
// 24dp outer radius, 16dp nested container radius, #FFFFFF (light) / #1E1E1E (dark) floating surface,
// and subtle 1px hairline border without modifying classic solidLight / solidDark popovers.
inline constexpr float popoverOuterRadius(accessible::WidgetTheme theme) noexcept {
    return accessible::isCouiWidgetTheme(theme) ? accessible::CouiWidgetMetrics::kOuterRadius
                                                : kClassicPopoverOuterRadiusDip;
}

inline constexpr float popoverQuickEditRadius(bool coui) noexcept {
    return coui ? accessible::CouiWidgetMetrics::kInnerRadius : kClassicPopoverQuickEditRadiusDip;
}

inline constexpr uint32_t popoverSurfaceBg(const accessible::WidgetTokens& tk) noexcept {
    return tk.coui ? tk.floatingBg : tk.cardBg;
}

inline constexpr float popoverBorderAlpha(const accessible::WidgetTokens& tk) noexcept {
    if (tk.highContrast) return 1.0f;
    return tk.coui ? tk.borderAlpha : std::max(tk.borderAlpha, 0.22f);
}

inline PointI clampPopoverToWorkArea(PointI anchor, long widthPx, long heightPx, WorkAreaI work,
                                     long marginPx = 8) noexcept {
    return island::overlay::clampOriginToWorkArea(anchor, widthPx, heightPx, work, marginPx);
}

inline float scaleToFraction(float scale) noexcept {
    const float pct = std::clamp(scale * 100.f, static_cast<float>(kScaleMinPct), static_cast<float>(kScaleMaxPct));
    return (pct - static_cast<float>(kScaleMinPct)) / static_cast<float>(kScaleMaxPct - kScaleMinPct);
}

inline float fractionToScale(float fraction) noexcept {
    const float f = std::clamp(fraction, 0.f, 1.f);
    const int pct = static_cast<int>(
        std::lround(static_cast<float>(kScaleMinPct) + f * static_cast<float>(kScaleMaxPct - kScaleMinPct)));
    return static_cast<float>(std::clamp(pct, kScaleMinPct, kScaleMaxPct)) / 100.f;
}

inline float opacityToFraction(float opacity) noexcept {
    const float pct =
        std::clamp(opacity * 100.f, static_cast<float>(kOpacityMinPct), static_cast<float>(kOpacityMaxPct));
    return (pct - static_cast<float>(kOpacityMinPct)) / static_cast<float>(kOpacityMaxPct - kOpacityMinPct);
}

inline float fractionToOpacity(float fraction) noexcept {
    const float f = std::clamp(fraction, 0.f, 1.f);
    const int pct = static_cast<int>(
        std::lround(static_cast<float>(kOpacityMinPct) + f * static_cast<float>(kOpacityMaxPct - kOpacityMinPct)));
    return static_cast<float>(std::clamp(pct, kOpacityMinPct, kOpacityMaxPct)) / 100.f;
}

struct QuickEditFieldSpec {
    std::wstring key;
    std::string labelKey;
    std::string hintKey;
    int minimum = 0;
    int maximum = 0;
    int initial = 0;

    bool empty() const noexcept { return key.empty(); }
    bool isNumeric() const noexcept { return maximum > 0; }
};

inline QuickEditFieldSpec primaryFieldSpec(std::wstring_view kind, int waterGoal = 2000) {
    if (kind == L"weather" || kind == L"daylight") {
        return {L"city", "widgets.field.city", "widgets.edit.hintWeatherCity", 0, 0, 0};
    }
    if (kind == L"worldClock") {
        return {L"city", "widgets.field.worldClockCity", "widgets.edit.hintWorldCity", 0, 0, 0};
    }
    if (kind == L"storage") {
        return {L"drive", "widgets.field.drive", "widgets.edit.hintDrive", 0, 0, 0};
    }
    if (kind == L"focus" || kind == L"pomodoro") {
        return {L"minutes", "widgets.field.focusMinutes", "", 1, 240, 25};
    }
    if (kind == L"focusStats" || kind == L"screenTime" || kind == L"activityRings") {
        return {L"minutes", "widgets.field.dailyGoalMinutes", "", 1, 1440, 60};
    }
    if (kind == L"waterGoal" || kind == L"hydration") {
        return {L"goalMl", "widgets.field.waterGoalMl", "", 1, 20000, waterGoal};
    }
    if (kind == L"habitTracker") {
        return {L"goal", "widgets.field.habitGoal", "", 1, 999, 1};
    }
    if (kind == L"anniversary" || kind == L"countdown") {
        return {L"date", "widgets.field.date", "", 0, 0, 0};
    }
    if (kind == L"schedule") {
        return {L"deadline", "widgets.field.deadline", "", 0, 0, 0};
    }
    if (kind == L"quote") {
        return {L"text", "widgets.field.quote", "", 0, 0, 0};
    }
    if (kind == L"photoFrame" || kind == L"dropzone") {
        return {L"folder", "widgets.field.folder", "", 0, 0, 0};
    }
    if (kind == L"launcher") {
        return {L"target", "widgets.field.launcherTarget", "", 0, 0, 0};
    }
    return {};
}

inline std::wstring quickEditHintText(const QuickEditFieldSpec& field) {
    if (field.isNumeric()) {
        return widget_i18n::trFormat("widgets.edit.hintRange", {{L"min", std::to_wstring(field.minimum)},
                                                                {L"max", std::to_wstring(field.maximum)}});
    }
    if (!field.hintKey.empty()) {
        return island::i18n::tr(field.hintKey);
    }
    return {};
}

struct QuickEditValidationResult {
    bool valid = false;
    bool isNumeric = false;
    int numericValue = 0;
    std::wstring normalizedText;
    std::wstring errorMessage;
};

inline QuickEditValidationResult validateQuickEditValue(std::wstring_view widgetKind, const QuickEditFieldSpec& field,
                                                        std::wstring_view rawInput,
                                                        const widget_i18n::SimpleDateTime& now) {
    QuickEditValidationResult out{};
    if (field.isNumeric()) {
        out.isNumeric = true;
        if (rawInput.empty() || rawInput.size() > 5 ||
            rawInput.find_first_not_of(L"0123456789") != std::wstring_view::npos) {
            out.errorMessage = island::i18n::tr("widgets.edit.errInteger");
            return out;
        }
        int number = 0;
        for (wchar_t ch : rawInput) {
            number = number * 10 + (ch - L'0');
        }
        if (number < field.minimum || number > field.maximum) {
            out.errorMessage =
                widget_i18n::trFormat("widgets.edit.errRange", {{L"min", std::to_wstring(field.minimum)},
                                                                {L"max", std::to_wstring(field.maximum)}});
            return out;
        }
        out.valid = true;
        out.numericValue = number;
        out.normalizedText = std::to_wstring(number);
        return out;
    }

    std::wstring text = widget_i18n::trimWhitespace(rawInput);
    if (field.key == L"drive") {
        if (text.size() == 1) text.push_back(L':');
        const bool asciiAlpha = text.size() == 2 && text[1] == L':' &&
                                ((text[0] >= L'a' && text[0] <= L'z') || (text[0] >= L'A' && text[0] <= L'Z'));
        if (!asciiAlpha) {
            out.errorMessage = island::i18n::tr("widgets.edit.errDrive");
            return out;
        }
        if (text[0] >= L'a' && text[0] <= L'z') {
            text[0] = static_cast<wchar_t>(text[0] - L'a' + L'A');
        }
    }
    if (field.key == L"date" || field.key == L"deadline") {
        const bool timed = (field.key == L"deadline");
        const auto parsed = widget_i18n::classifyTimeLeft(text, now, timed);
        if (!parsed.isValid()) {
            out.errorMessage = island::i18n::tr("widgets.edit.errDate");
            return out;
        }
    }
    if (field.key == L"city" && text.size() > 100) {
        out.errorMessage = island::i18n::tr("widgets.edit.errCityTooLong");
        return out;
    }
    if (widgetKind == L"worldClock" && field.key == L"city") {
        if (!widget_i18n::resolveWorldCity(text).has_value()) {
            out.errorMessage = island::i18n::tr("widgets.edit.errWorldCity");
            return out;
        }
    }

    out.valid = true;
    out.normalizedText = std::move(text);
    return out;
}

struct PopoverActionItem {
    int commandId = 0;
    std::wstring id;
    std::wstring label;
    bool checked = false;
    bool destructive = false;
    bool isQuickEditTrigger = false;
    bool separatorBefore = false;
    bool armed = false;
};

// Two-step confirmation state for destructive widget removal (command 38).
struct DeleteConfirmState {
    static constexpr double kAutoResetSeconds = 4.0;

    bool armed = false;
    double armedAtSec = 0.0;

    bool isArmed(double nowSec) const noexcept {
        return armed && (nowSec - armedAtSec) < kAutoResetSeconds && nowSec >= armedAtSec;
    }

    bool expireIfNeeded(double nowSec) noexcept {
        if (armed && !isArmed(nowSec)) {
            armed = false;
            armedAtSec = 0.0;
            return true;
        }
        return false;
    }

    // First activation arms and returns false. Second activation while armed returns true and disarms.
    bool activate(double nowSec) noexcept {
        if (isArmed(nowSec)) {
            armed = false;
            armedAtSec = 0.0;
            return true;
        }
        armed = true;
        armedAtSec = nowSec;
        return false;
    }

    bool disarm() noexcept {
        if (!armed) return false;
        armed = false;
        armedAtSec = 0.0;
        return true;
    }

    double remainingSeconds(double nowSec) const noexcept {
        if (!isArmed(nowSec)) return 0.0;
        return std::max(0.0, kAutoResetSeconds - (nowSec - armedAtSec));
    }
};

struct ControlBox {
    RectF rect{};
    int commandId = 0;
    std::wstring id;
    std::wstring label;
    bool selected = false;
    bool enabled = true;
};

struct ActionRowBox {
    RectF rect{};
    int itemIndex = -1;
    int commandId = 0;
    bool visible = false;
    bool separatorBefore = false;
    float separatorY = 0.f;
};

enum class PopoverHitKind {
    None = 0,
    CloseButton,
    SizePill,
    ThemePill,
    ScaleSlider,
    OpacitySlider,
    MoveButton,
    QuickEditInput,
    QuickEditPresetChip,
    QuickEditSave,
    QuickEditCancel,
    ActionRow,
};

struct PopoverHitResult {
    PopoverHitKind kind = PopoverHitKind::None;
    int index = -1;
    int commandId = 0;
    float sliderFraction = 0.f;
    std::wstring a11yId;
    RectF bounds{};
};

struct PopoverLayoutInput {
    bool supportsLarge = false;
    std::wstring size = L"small";
    accessible::WidgetTheme theme = accessible::WidgetTheme::SolidDark;
    float scale = 1.25f;
    float opacity = 1.0f;
    bool locked = false;
    bool hasActionError = false;
    bool quickEditExpanded = false;
    bool quickEditHasHintOrError = false;
    bool quickEditShowWorldCityPresets = false;
    std::wstring quickEditCurrentValue;
    float maxHeightDip = kPopoverMaxHeightDip;
    float scrollOffsetDip = 0.f;
    std::vector<PopoverActionItem> actions;
};

struct PopoverLayout {
    float widthDip = kPopoverWidthDip;
    float heightDip = 200.f;

    RectF headerRect{};
    RectF closeBtnRect{};
    RectF actionErrorRect{};

    RectF sizeLabelRect{};
    std::vector<ControlBox> sizePills;

    RectF themeLabelRect{};
    std::vector<ControlBox> themePills;

    RectF scaleLabelRect{};
    RectF scaleValueRect{};
    RectF scaleTrackRect{};

    RectF opacityLabelRect{};
    RectF opacityValueRect{};
    RectF opacityTrackRect{};

    RectF moveLabelRect{};
    std::vector<ControlBox> moveButtons;

    bool quickEditExpanded = false;
    RectF quickEditBoxRect{};
    RectF quickEditLabelRect{};
    RectF quickEditInputRect{};
    std::vector<ControlBox> quickEditPresetChips;
    RectF quickEditHintRect{};
    RectF quickEditCancelRect{};
    RectF quickEditSaveRect{};

    float dividerBeforeActionsY = 0.f;
    RectF actionsViewportRect{};
    float actionsContentHeightDip = 0.f;
    float maxScrollDip = 0.f;
    float scrollOffsetDip = 0.f;
    std::vector<ActionRowBox> actionRows;

    static PopoverLayout build(const PopoverLayoutInput& in) {
        PopoverLayout lo{};
        lo.widthDip = kPopoverWidthDip;
        lo.quickEditExpanded = in.quickEditExpanded;

        const float pad = kPopoverPadDip;
        const float innerW = lo.widthDip - pad * 2.f;
        float y = pad;

        // Header row (close button >= 24x24 DIP per WCAG 2.2 SC 2.5.8)
        lo.headerRect = {pad, y, lo.widthDip - pad - 28.f, y + 24.f};
        lo.closeBtnRect = {lo.widthDip - pad - 24.f, y, lo.widthDip - pad, y + 24.f};
        y += 30.f;

        // Inline action error banner (shown when target validation or ShellExecuteW fails)
        if (in.hasActionError) {
            lo.actionErrorRect = {pad, y, pad + innerW, y + 24.f};
            y += 29.f;
        }

        // Inline Quick-Edit section (when expanded, appears right under header for immediate focus)
        if (in.quickEditExpanded) {
            const float boxTop = y;
            float qy = boxTop + 7.f;
            const float qx = pad + 8.f;
            const float qw = innerW - 16.f;
            lo.quickEditLabelRect = {qx, qy, qx + qw, qy + 15.f};
            qy += 18.f;
            lo.quickEditInputRect = {qx, qy, qx + qw, qy + 28.f};
            qy += 31.f;
            if (in.quickEditShowWorldCityPresets) {
                const auto& presets = widget_i18n::worldCityPresets();
                const auto resolvedCur = widget_i18n::resolveWorldCity(in.quickEditCurrentValue);
                constexpr int cols = 3;
                const float chipGap = 4.f;
                const float chipW = (qw - chipGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
                const float chipH = 24.f;
                const int rows =
                    static_cast<int>((presets.size() + static_cast<size_t>(cols) - 1u) / static_cast<size_t>(cols));
                for (size_t i = 0; i < presets.size(); ++i) {
                    const int row = static_cast<int>(i) / cols;
                    const int col = static_cast<int>(i) % cols;
                    const float cx = qx + static_cast<float>(col) * (chipW + chipGap);
                    const float cy = qy + static_cast<float>(row) * (chipH + chipGap);
                    const bool sel = resolvedCur.has_value() &&
                                     std::wstring_view(resolvedCur->canonicalId) == presets[i].canonicalId;
                    lo.quickEditPresetChips.push_back({{cx, cy, cx + chipW, cy + chipH},
                                                       0,
                                                       L"quick_edit_preset_" + std::wstring(presets[i].canonicalId),
                                                       island::i18n::tr(presets[i].localeKey),
                                                       sel,
                                                       true});
                }
                qy += static_cast<float>(rows) * chipH + static_cast<float>(std::max(0, rows - 1)) * chipGap + 5.f;
            }
            if (in.quickEditHasHintOrError) {
                lo.quickEditHintRect = {qx, qy, qx + qw, qy + 15.f};
                qy += 18.f;
            }
            const float btnW = 66.f;
            const float btnH = 24.f;
            lo.quickEditSaveRect = {qx + qw - btnW, qy, qx + qw, qy + btnH};
            lo.quickEditCancelRect = {lo.quickEditSaveRect.left - 8.f - btnW, qy, lo.quickEditSaveRect.left - 8.f,
                                      qy + btnH};
            qy += btnH + 7.f;
            lo.quickEditBoxRect = {pad, boxTop, pad + innerW, qy};
            y = qy + 7.f;
        }

        // Size segmented pills
        lo.sizeLabelRect = {pad, y, pad + innerW, y + 14.f};
        y += 16.f;
        {
            const int count = in.supportsLarge ? 3 : 2;
            const float gap = 4.f;
            const float segW = (innerW - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
            const std::array<int, 3> cmds{30, 31, 32};
            const std::array<const wchar_t*, 3> ids{L"size_small", L"size_medium", L"size_large"};
            const std::array<const char*, 3> keys{"widgets.popover.sizeSmall", "widgets.popover.sizeMedium",
                                                  "widgets.popover.sizeLarge"};
            const std::array<const wchar_t*, 3> szVals{L"small", L"medium", L"large"};
            for (int i = 0; i < count; ++i) {
                const float x = pad + static_cast<float>(i) * (segW + gap);
                lo.sizePills.push_back({{x, y, x + segW, y + 24.f},
                                        cmds[static_cast<size_t>(i)],
                                        ids[static_cast<size_t>(i)],
                                        island::i18n::tr(keys[static_cast<size_t>(i)]),
                                        in.size == szVals[static_cast<size_t>(i)],
                                        true});
            }
        }
        y += 29.f;

        // Theme segmented pills (2x2 grid: 130 dip wide each within innerW = 264 dip)
        lo.themeLabelRect = {pad, y, pad + innerW, y + 14.f};
        y += 16.f;
        {
            constexpr int count = 4;
            constexpr int cols = 2;
            const float gap = 4.f;
            const float pillH = 24.f;
            const float segW = (innerW - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
            const std::array<int, 4> cmds{33, 34, 39, 44};
            const std::array<const wchar_t*, 4> ids{L"theme_solidLight", L"theme_solidDark", L"theme_couiLight",
                                                    L"theme_couiDark"};
            const std::array<const char*, 4> keys{"widgets.popover.themeSolidLight", "widgets.popover.themeSolidDark",
                                                  "widgets.popover.themeCouiLight", "widgets.popover.themeCouiDark"};
            const std::array<accessible::WidgetTheme, 4> themes{
                accessible::WidgetTheme::SolidLight, accessible::WidgetTheme::SolidDark,
                accessible::WidgetTheme::CouiLight, accessible::WidgetTheme::CouiDark};
            for (int i = 0; i < count; ++i) {
                const int row = i / cols;
                const int col = i % cols;
                const float x = pad + static_cast<float>(col) * (segW + gap);
                const float py = y + static_cast<float>(row) * (pillH + gap);
                lo.themePills.push_back({{x, py, x + segW, py + pillH},
                                         cmds[static_cast<size_t>(i)],
                                         ids[static_cast<size_t>(i)],
                                         island::i18n::tr(keys[static_cast<size_t>(i)]),
                                         in.theme == themes[static_cast<size_t>(i)],
                                         true});
            }
            y += pillH * 2.f + gap + 5.f;
        }

        // Scale live slider (75%-200%, 24 DIP hit target with centered visual track)
        lo.scaleLabelRect = {pad, y, pad + innerW - 52.f, y + 14.f};
        lo.scaleValueRect = {pad + innerW - 52.f, y, pad + innerW, y + 14.f};
        y += 16.f;
        lo.scaleTrackRect = {pad, y, pad + innerW, y + 24.f};
        y += 27.f;

        // Opacity live slider (5%-100%, 24 DIP hit target with centered visual track)
        lo.opacityLabelRect = {pad, y, pad + innerW - 52.f, y + 14.f};
        lo.opacityValueRect = {pad + innerW - 52.f, y, pad + innerW, y + 14.f};
        y += 16.f;
        lo.opacityTrackRect = {pad, y, pad + innerW, y + 24.f};
        y += 27.f;

        // Compact Move & Snap bar (8 buttons: 4 nudge + 4 corner snap)
        lo.moveLabelRect = {pad, y, pad + innerW, y + 14.f};
        y += 16.f;
        {
            constexpr int count = 8;
            const float gap = 4.f;
            const float btnW = (innerW - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
            const std::array<int, 8> cmds{50, 51, 52, 53, 54, 55, 56, 57};
            const std::array<const wchar_t*, 8> ids{L"move_up", L"move_down", L"move_left", L"move_right",
                                                    L"snap_tl", L"snap_tr",   L"snap_bl",   L"snap_br"};
            const std::array<const wchar_t*, 8> glyphs{L"\u2191", L"\u2193", L"\u2190", L"\u2192",
                                                       L"\u2196", L"\u2197", L"\u2199", L"\u2198"};
            for (int i = 0; i < count; ++i) {
                const float x = pad + static_cast<float>(i) * (btnW + gap);
                lo.moveButtons.push_back({{x, y, x + btnW, y + 24.f},
                                          cmds[static_cast<size_t>(i)],
                                          ids[static_cast<size_t>(i)],
                                          glyphs[static_cast<size_t>(i)],
                                          false,
                                          !in.locked});
            }
        }
        y += 29.f;

        // Divider before scrollable actions
        lo.dividerBeforeActionsY = y + 2.f;
        y += 7.f;

        // Compute total height of actions list
        float contentH = 0.f;
        for (size_t i = 0; i < in.actions.size(); ++i) {
            if (in.actions[i].separatorBefore && i > 0) {
                contentH += kSeparatorHeightDip;
            }
            contentH += kActionRowHeightDip;
            if (i + 1 < in.actions.size()) contentH += kActionRowGapDip;
        }
        lo.actionsContentHeightDip = contentH;

        const float maxH = std::max(260.f, in.maxHeightDip);
        const float availForActions = std::max(32.f, maxH - y - pad);
        const float viewportH = std::min(contentH, availForActions);
        lo.actionsViewportRect = {pad, y, pad + innerW, y + viewportH};
        lo.maxScrollDip = std::max(0.f, contentH - viewportH);
        lo.scrollOffsetDip = std::clamp(in.scrollOffsetDip, 0.f, lo.maxScrollDip);

        float rowY = lo.actionsViewportRect.top - lo.scrollOffsetDip;
        const float scrollbarReserve = (lo.maxScrollDip > 0.5f) ? 8.f : 0.f;
        for (size_t i = 0; i < in.actions.size(); ++i) {
            bool hasSep = in.actions[i].separatorBefore && i > 0;
            float sepY = 0.f;
            if (hasSep) {
                sepY = rowY + kSeparatorHeightDip * 0.5f;
                rowY += kSeparatorHeightDip;
            }
            RectF rc{pad, rowY, pad + innerW - scrollbarReserve, rowY + kActionRowHeightDip};
            const bool vis =
                rc.bottom > lo.actionsViewportRect.top + 1.f && rc.top < lo.actionsViewportRect.bottom - 1.f;
            lo.actionRows.push_back({rc, static_cast<int>(i), in.actions[i].commandId, vis, hasSep, sepY});
            rowY += kActionRowHeightDip + kActionRowGapDip;
        }

        lo.heightDip = lo.actionsViewportRect.bottom + pad;
        return lo;
    }

    bool isActionRowId(std::wstring_view id, const std::vector<PopoverActionItem>& actions) const noexcept {
        if (id.empty()) return false;
        for (const auto& row : actionRows) {
            if (row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= actions.size()) continue;
            if (actions[static_cast<size_t>(row.itemIndex)].id == id) return true;
        }
        return false;
    }

    float computeScrollOffsetForRect(const RectF& rowRect) const noexcept {
        if (maxScrollDip <= 0.f) return 0.f;
        float next = scrollOffsetDip;
        if (rowRect.top < actionsViewportRect.top) {
            next -= (actionsViewportRect.top - rowRect.top);
        } else if (rowRect.bottom > actionsViewportRect.bottom) {
            next += (rowRect.bottom - actionsViewportRect.bottom);
        }
        return std::clamp(next, 0.f, maxScrollDip);
    }

    std::optional<float> scrollOffsetToRevealAction(std::wstring_view id,
                                                    const std::vector<PopoverActionItem>& actions) const noexcept {
        if (id.empty() || maxScrollDip <= 0.f) return std::nullopt;
        for (const auto& row : actionRows) {
            if (row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= actions.size()) continue;
            if (actions[static_cast<size_t>(row.itemIndex)].id == id) {
                const float next = computeScrollOffsetForRect(row.rect);
                if (std::fabs(next - scrollOffsetDip) > 0.5f) {
                    return next;
                }
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    float computePageScrollOffset(int direction) const noexcept {
        if (maxScrollDip <= 0.f || direction == 0) return scrollOffsetDip;
        const float pageStep = std::max(kActionRowHeightDip, actionsViewportRect.height() - kActionRowHeightDip);
        const float delta = (direction > 0) ? pageStep : -pageStep;
        return std::clamp(scrollOffsetDip + delta, 0.f, maxScrollDip);
    }

    PopoverHitResult hitTest(float dipX, float dipY) const noexcept {
        if (closeBtnRect.contains(dipX, dipY)) {
            return {PopoverHitKind::CloseButton, 0, 0, 0.f, L"popover_close", closeBtnRect};
        }
        if (quickEditExpanded) {
            if (quickEditSaveRect.contains(dipX, dipY)) {
                return {PopoverHitKind::QuickEditSave, 0, 0, 0.f, L"quick_edit_save", quickEditSaveRect};
            }
            if (quickEditCancelRect.contains(dipX, dipY)) {
                return {PopoverHitKind::QuickEditCancel, 0, 0, 0.f, L"quick_edit_cancel", quickEditCancelRect};
            }
            if (quickEditInputRect.contains(dipX, dipY)) {
                return {PopoverHitKind::QuickEditInput, 0, 0, 0.f, L"quick_edit_input", quickEditInputRect};
            }
            for (size_t i = 0; i < quickEditPresetChips.size(); ++i) {
                if (quickEditPresetChips[i].rect.contains(dipX, dipY)) {
                    return {PopoverHitKind::QuickEditPresetChip, static_cast<int>(i),         0, 0.f,
                            quickEditPresetChips[i].id,          quickEditPresetChips[i].rect};
                }
            }
        }
        for (size_t i = 0; i < sizePills.size(); ++i) {
            if (sizePills[i].rect.contains(dipX, dipY)) {
                return {PopoverHitKind::SizePill, static_cast<int>(i), sizePills[i].commandId, 0.f,
                        sizePills[i].id,          sizePills[i].rect};
            }
        }
        for (size_t i = 0; i < themePills.size(); ++i) {
            if (themePills[i].rect.contains(dipX, dipY)) {
                return {PopoverHitKind::ThemePill, static_cast<int>(i), themePills[i].commandId, 0.f,
                        themePills[i].id,          themePills[i].rect};
            }
        }
        if (scaleTrackRect.contains(dipX, dipY)) {
            const float f = std::clamp((dipX - scaleTrackRect.left) / std::max(1.f, scaleTrackRect.width()), 0.f, 1.f);
            return {PopoverHitKind::ScaleSlider, 0, 0, f, L"slider_scale", scaleTrackRect};
        }
        if (opacityTrackRect.contains(dipX, dipY)) {
            const float f =
                std::clamp((dipX - opacityTrackRect.left) / std::max(1.f, opacityTrackRect.width()), 0.f, 1.f);
            return {PopoverHitKind::OpacitySlider, 0, 0, f, L"slider_opacity", opacityTrackRect};
        }
        for (size_t i = 0; i < moveButtons.size(); ++i) {
            if (moveButtons[i].enabled && moveButtons[i].rect.contains(dipX, dipY)) {
                return {PopoverHitKind::MoveButton, static_cast<int>(i), moveButtons[i].commandId, 0.f,
                        moveButtons[i].id,          moveButtons[i].rect};
            }
        }
        if (actionsViewportRect.contains(dipX, dipY)) {
            for (const auto& row : actionRows) {
                if (row.visible && row.rect.contains(dipX, dipY)) {
                    return {PopoverHitKind::ActionRow,
                            row.itemIndex,
                            row.commandId,
                            0.f,
                            L"action_" + std::to_wstring(row.commandId),
                            row.rect};
                }
            }
        }
        return {};
    }
};

// App-level motion gated open/expand spring for the Direct2D popover.
// Strictly uses island::a11y::isAppMotionAllowed(...) and never depends on SPI_GETCLIENTAREAANIMATION.
struct PopoverOpenAnim {
    static constexpr double kOmega = 34.0;
    static constexpr double kZeta = 0.88;

    AnalyticSpringAxis axis{1.0, 1.0, 0.0, 0.0, kOmega, kZeta};

    void startOpen(double nowSec, bool animationEnabled, bool reduceMotionEnabled,
                   bool persistentReducedMotion) noexcept {
        const bool motionAllowed =
            island::a11y::isAppMotionAllowed(animationEnabled, reduceMotionEnabled, persistentReducedMotion);
        if (!motionAllowed) {
            axis.snap(1.0, nowSec);
            return;
        }
        axis.snap(0.0, nowSec);
        axis.retarget(1.0, nowSec, kOmega, kZeta);
    }

    bool active(double nowSec) const noexcept { return !axis.settled(nowSec, 1e-3, 1e-3); }

    float progress(double nowSec) const noexcept {
        const auto [pos, vel] = axis.sample(nowSec);
        (void)vel;
        return static_cast<float>(std::clamp(pos, 0.0, 1.0));
    }

    float scale(double nowSec) const noexcept { return 0.96f + 0.04f * progress(nowSec); }

    float alpha(double nowSec) const noexcept { return progress(nowSec); }

    void settleIfDone(double nowSec) noexcept {
        if (axis.settled(nowSec, 1e-3, 1e-3)) {
            axis.snap(axis.to, nowSec);
        }
    }
};

} // namespace island::widget_popover
