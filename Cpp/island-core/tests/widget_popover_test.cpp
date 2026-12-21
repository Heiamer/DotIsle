#include "a11y_policy.h"
#include "i18n.h"
#include "widget_i18n.h"
#include "widget_popover.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

std::filesystem::path findRepoRoot() {
#ifdef DOTISLE_REPO_ROOT
    {
        std::filesystem::path configured(DOTISLE_REPO_ROOT);
        if (std::filesystem::is_regular_file(configured / "Assets" / "Locales" / "zh-CN.json")) {
            return configured;
        }
    }
#endif
    auto cur = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) {
            return cur;
        }
        if (!cur.has_parent_path() || cur == cur.parent_path()) break;
        cur = cur.parent_path();
    }
    return {};
}

bool containsCjk(std::wstring_view s) {
    for (wchar_t ch : s) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x3000u && cp <= 0x303Fu)) {
            return true;
        }
    }
    return false;
}

void testWorkAreaClamping() {
    using namespace island::widget_popover;
    const WorkAreaI work{0, 0, 1920, 1040};

    // Inside bounds stays unchanged.
    const auto p1 = clampPopoverToWorkArea({400, 300}, 288, 420, work, 8);
    EXPECT(p1.x == 400 && p1.y == 300);

    // Overflow right and bottom clamps inside margin.
    const auto p2 = clampPopoverToWorkArea({1850, 950}, 288, 420, work, 8);
    EXPECT(p2.x == 1920 - 288 - 8);
    EXPECT(p2.y == 1040 - 420 - 8);

    // Overflow left and top clamps to margin.
    const auto p3 = clampPopoverToWorkArea({-50, -20}, 288, 420, work, 8);
    EXPECT(p3.x == 8 && p3.y == 8);

    // Negative secondary monitor coordinates (left of primary).
    const WorkAreaI leftMon{-1920, 0, 0, 1080};
    const auto p4 = clampPopoverToWorkArea({-100, 900}, 288, 420, leftMon, 8);
    EXPECT(p4.x == -288 - 8);
    EXPECT(p4.y == 1080 - 420 - 8);
}

void testSliderValueMapping() {
    using namespace island::widget_popover;

    EXPECT(std::fabs(scaleToFraction(0.75f) - 0.0f) < 1e-5f);
    EXPECT(std::fabs(scaleToFraction(2.00f) - 1.0f) < 1e-5f);
    EXPECT(std::fabs(scaleToFraction(0.50f) - 0.0f) < 1e-5f);
    EXPECT(std::fabs(scaleToFraction(3.00f) - 1.0f) < 1e-5f);
    EXPECT(std::fabs(fractionToScale(0.0f) - 0.75f) < 1e-5f);
    EXPECT(std::fabs(fractionToScale(1.0f) - 2.00f) < 1e-5f);
    EXPECT(std::fabs(fractionToScale(0.4f) - 1.25f) < 1e-5f);

    EXPECT(std::fabs(opacityToFraction(0.05f) - 0.0f) < 1e-5f);
    EXPECT(std::fabs(opacityToFraction(1.00f) - 1.0f) < 1e-5f);
    EXPECT(std::fabs(fractionToOpacity(0.0f) - 0.05f) < 1e-5f);
    EXPECT(std::fabs(fractionToOpacity(1.0f) - 1.00f) < 1e-5f);
    EXPECT(std::fabs(fractionToOpacity(-1.0f) - 0.05f) < 1e-5f);
    EXPECT(std::fabs(fractionToOpacity(2.0f) - 1.00f) < 1e-5f);
}

void testLayoutHitTestingAndScroll() {
    using namespace island::widget_popover;

    PopoverLayoutInput in{};
    in.supportsLarge = true;
    in.size = L"medium";
    in.theme = island::accessible::WidgetTheme::CouiDark;
    in.scale = 1.25f;
    in.opacity = 0.85f;
    in.locked = false;
    in.quickEditExpanded = true;
    in.quickEditHasHintOrError = true;
    in.maxHeightDip = 480.f;
    for (int i = 0; i < 12; ++i) {
        in.actions.push_back(
            {100 + i, L"act_" + std::to_wstring(i), L"Action " + std::to_wstring(i), false, false, false, i == 6});
    }

    const auto lo = PopoverLayout::build(in);
    EXPECT(lo.heightDip <= in.maxHeightDip + 1.f);
    EXPECT(lo.sizePills.size() == 3u);
    EXPECT(lo.themePills.size() == 4u);
    EXPECT(lo.moveButtons.size() == 8u);
    EXPECT(lo.maxScrollDip > 0.f);

    // Hit test close button
    {
        const auto h = lo.hitTest(lo.closeBtnRect.left + 4.f, lo.closeBtnRect.top + 4.f);
        EXPECT(h.kind == PopoverHitKind::CloseButton);
    }
    // Hit test quick-edit input, save, cancel
    {
        const auto hIn = lo.hitTest(lo.quickEditInputRect.left + 10.f, lo.quickEditInputRect.top + 10.f);
        EXPECT(hIn.kind == PopoverHitKind::QuickEditInput);
        const auto hSave = lo.hitTest(lo.quickEditSaveRect.left + 10.f, lo.quickEditSaveRect.top + 10.f);
        EXPECT(hSave.kind == PopoverHitKind::QuickEditSave);
        const auto hCancel = lo.hitTest(lo.quickEditCancelRect.left + 10.f, lo.quickEditCancelRect.top + 10.f);
        EXPECT(hCancel.kind == PopoverHitKind::QuickEditCancel);
    }
    // Hit test size pill #2 (large)
    {
        const auto& pill = lo.sizePills[2];
        const auto h = lo.hitTest(pill.rect.left + 8.f, pill.rect.top + 8.f);
        EXPECT(h.kind == PopoverHitKind::SizePill && h.index == 2 && h.commandId == 32);
    }
    // Theme pills must be arranged in a 2x2 grid with width > 120 dip each so English labels fit cleanly
    {
        EXPECT(lo.themePills.size() == 4u);
        for (const auto& pill : lo.themePills) {
            EXPECT(pill.rect.width() > 120.f);
            EXPECT(std::fabs(pill.rect.width() - 130.f) < 1.f);
        }
        // Row 0: pills 0 and 1 share top; Row 1: pills 2 and 3 share top below Row 0
        EXPECT(std::fabs(lo.themePills[0].rect.top - lo.themePills[1].rect.top) < 0.5f);
        EXPECT(std::fabs(lo.themePills[2].rect.top - lo.themePills[3].rect.top) < 0.5f);
        EXPECT(lo.themePills[2].rect.top > lo.themePills[0].rect.bottom);
        EXPECT(std::fabs(lo.themePills[0].rect.left - lo.themePills[2].rect.left) < 0.5f);
        EXPECT(std::fabs(lo.themePills[1].rect.left - lo.themePills[3].rect.left) < 0.5f);
    }
    // Hit test theme pill #3 (couiDark)
    {
        const auto& pill = lo.themePills[3];
        const auto h = lo.hitTest(pill.rect.left + 8.f, pill.rect.top + 8.f);
        EXPECT(h.kind == PopoverHitKind::ThemePill && h.index == 3 && h.commandId == 44);
    }
    // Hit test scale slider midpoint
    {
        const float midX = (lo.scaleTrackRect.left + lo.scaleTrackRect.right) * 0.5f;
        const float midY = (lo.scaleTrackRect.top + lo.scaleTrackRect.bottom) * 0.5f;
        const auto h = lo.hitTest(midX, midY);
        EXPECT(h.kind == PopoverHitKind::ScaleSlider && std::fabs(h.sliderFraction - 0.5f) < 0.02f);
    }
    // Hit test move button #4 (snapTopLeft -> command 54)
    {
        const auto& mb = lo.moveButtons[4];
        const auto h = lo.hitTest(mb.rect.left + 5.f, mb.rect.top + 5.f);
        EXPECT(h.kind == PopoverHitKind::MoveButton && h.commandId == 54);
    }
    // Locked widget disables move buttons from hit-testing
    {
        auto lockedIn = in;
        lockedIn.locked = true;
        const auto lockedLo = PopoverLayout::build(lockedIn);
        const auto& mb = lockedLo.moveButtons[0];
        const auto h = lockedLo.hitTest(mb.rect.left + 5.f, mb.rect.top + 5.f);
        EXPECT(h.kind == PopoverHitKind::None);
    }
    // Scrolling down exposes the last action row
    {
        auto scrolledIn = in;
        scrolledIn.scrollOffsetDip = lo.maxScrollDip + 500.f;
        const auto scrolledLo = PopoverLayout::build(scrolledIn);
        EXPECT(std::fabs(scrolledLo.scrollOffsetDip - scrolledLo.maxScrollDip) < 0.5f);
        EXPECT(scrolledLo.actionRows.back().visible);
    }
}

void testQuickEditValidation() {
    using namespace island::widget_popover;
    using island::widget_i18n::SimpleDateTime;

    const SimpleDateTime now{2026, 12, 19, 17, 30};

    // Pin en-US to verify zero CJK leaks in validation errors.
    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::setLanguage("en-US");

    // Numeric field: focus minutes (1..240)
    {
        const auto spec = primaryFieldSpec(L"focus");
        const auto ok = validateQuickEditValue(L"focus", spec, L"45", now);
        EXPECT(ok.valid && ok.isNumeric && ok.numericValue == 45);

        const auto badNonDigit = validateQuickEditValue(L"focus", spec, L"25m", now);
        EXPECT(!badNonDigit.valid && !badNonDigit.errorMessage.empty() && !containsCjk(badNonDigit.errorMessage));

        const auto badRange = validateQuickEditValue(L"focus", spec, L"500", now);
        EXPECT(!badRange.valid && !badRange.errorMessage.empty() && !containsCjk(badRange.errorMessage));
    }

    // Drive letter normalization & validation
    {
        const auto spec = primaryFieldSpec(L"storage");
        const auto okSingle = validateQuickEditValue(L"storage", spec, L" d ", now);
        EXPECT(okSingle.valid && okSingle.normalizedText == L"D:");

        const auto okColon = validateQuickEditValue(L"storage", spec, L"e:", now);
        EXPECT(okColon.valid && okColon.normalizedText == L"E:");

        const auto badDrive = validateQuickEditValue(L"storage", spec, L"1:", now);
        EXPECT(!badDrive.valid && !containsCjk(badDrive.errorMessage));
    }

    // Date & deadline validation (decoupled from Chinese display strings)
    {
        const auto dateSpec = primaryFieldSpec(L"countdown");
        const auto okDate = validateQuickEditValue(L"countdown", dateSpec, L"2027-01-01", now);
        EXPECT(okDate.valid && okDate.normalizedText == L"2027-01-01");

        const auto badCalendar = validateQuickEditValue(L"countdown", dateSpec, L"2026-02-30", now);
        EXPECT(!badCalendar.valid && !containsCjk(badCalendar.errorMessage));

        const auto deadlineSpec = primaryFieldSpec(L"schedule");
        const auto okDeadline = validateQuickEditValue(L"schedule", deadlineSpec, L"2026-12-25 09:00", now);
        EXPECT(okDeadline.valid);

        const auto badHour = validateQuickEditValue(L"schedule", deadlineSpec, L"2026-12-25 25:00", now);
        EXPECT(!badHour.valid && !containsCjk(badHour.errorMessage));
    }

    // World clock accepts both English and Chinese city names including expanded catalog
    {
        const auto wcSpec = primaryFieldSpec(L"worldClock");
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"Tokyo", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"new york", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"UTC", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"\u5317\u4eac", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"Paris", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"Singapore", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"Los Angeles", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"\u65b0\u52a0\u5761", now).valid);
        EXPECT(validateQuickEditValue(L"worldClock", wcSpec, L"\u5df4\u9ece", now).valid);
        const auto badCity = validateQuickEditValue(L"worldClock", wcSpec, L"Atlantis", now);
        EXPECT(!badCity.valid && !containsCjk(badCity.errorMessage));
    }

    // Weather city allows empty string (global fallback) and rejects >100 chars
    {
        const auto wSpec = primaryFieldSpec(L"weather");
        EXPECT(validateQuickEditValue(L"weather", wSpec, L"   ", now).valid);
        const std::wstring tooLong(101, L'a');
        const auto badLong = validateQuickEditValue(L"weather", wSpec, tooLong, now);
        EXPECT(!badLong.valid && !containsCjk(badLong.errorMessage));
    }
}

void testMotionPolicyStaticFallback() {
    using namespace island::widget_popover;

    // Even if Windows SPI_GETCLIENTAREAANIMATION is false (Battery Saver / RDP),
    // app-level motion stays enabled when DotIsle settings allow animation.
    island::a11y::setSystemClientAreaAnimationForTest(false);
    PopoverOpenAnim anim;
    anim.startOpen(1.0, true, false, false);
    EXPECT(anim.active(1.01));
    EXPECT(anim.progress(1.01) < 1.0f);
    EXPECT(!anim.active(3.0));
    EXPECT(std::fabs(anim.progress(3.0) - 1.0f) < 1e-3f);

    // When ReduceMotionEnabled is true, snaps immediately to 1.0 with zero animation frames.
    PopoverOpenAnim reduced;
    reduced.startOpen(5.0, true, true, false);
    EXPECT(!reduced.active(5.0));
    EXPECT(std::fabs(reduced.progress(5.0) - 1.0f) < 1e-5f);
    EXPECT(std::fabs(reduced.scale(5.0) - 1.0f) < 1e-5f);

    // When Animation is disabled, also snaps immediately.
    PopoverOpenAnim disabled;
    disabled.startOpen(6.0, false, false, false);
    EXPECT(!disabled.active(6.0));
    EXPECT(std::fabs(disabled.progress(6.0) - 1.0f) < 1e-5f);

    island::a11y::setSystemClientAreaAnimationForTest(true);
}

void testDeleteConfirmationAndWorldCityChips() {
    using namespace island::widget_popover;

    // Two-step delete confirmation state machine
    DeleteConfirmState confirm{};
    EXPECT(!confirm.isArmed(10.0));
    // First click arms and does NOT confirm removal
    EXPECT(!confirm.activate(10.0));
    EXPECT(confirm.isArmed(10.0));
    EXPECT(confirm.isArmed(13.5));
    // Second click within timeout confirms and disarms
    EXPECT(confirm.activate(12.0));
    EXPECT(!confirm.isArmed(12.0));

    // Arm again, then verify timeout expiration disarms safely
    EXPECT(!confirm.activate(20.0));
    EXPECT(confirm.isArmed(21.0));
    EXPECT(!confirm.expireIfNeeded(21.0));
    EXPECT(confirm.expireIfNeeded(25.0));
    EXPECT(!confirm.isArmed(25.0));

    // Arm again, then verify explicit disarm (Escape / other control / scroll)
    EXPECT(!confirm.activate(30.0));
    EXPECT(confirm.disarm());
    EXPECT(!confirm.isArmed(30.5));
    EXPECT(!confirm.disarm());

    // World Clock preset chips layout, selection, and hit-testing
    PopoverLayoutInput wcIn{};
    wcIn.quickEditExpanded = true;
    wcIn.quickEditHasHintOrError = true;
    wcIn.quickEditShowWorldCityPresets = true;
    wcIn.quickEditCurrentValue = L"Paris";
    wcIn.hasActionError = true;
    wcIn.actions.push_back({38, L"action_38", L"Remove Widget", false, true, false, true, false});

    const auto wcLo = PopoverLayout::build(wcIn);
    EXPECT(!wcLo.actionErrorRect.empty());
    EXPECT(wcLo.quickEditPresetChips.size() == 9u);
    int selectedCount = 0;
    int parisIdx = -1;
    for (size_t i = 0; i < wcLo.quickEditPresetChips.size(); ++i) {
        const auto& chip = wcLo.quickEditPresetChips[i];
        EXPECT(chip.rect.width() >= 75.f);
        if (chip.selected) {
            ++selectedCount;
            parisIdx = static_cast<int>(i);
        }
    }
    EXPECT(selectedCount == 1 && parisIdx >= 0);
    if (parisIdx >= 0) {
        const auto& parisChip = wcLo.quickEditPresetChips[static_cast<size_t>(parisIdx)];
        const auto hit = wcLo.hitTest(parisChip.rect.left + 10.f, parisChip.rect.top + 8.f);
        EXPECT(hit.kind == PopoverHitKind::QuickEditPresetChip && hit.index == parisIdx &&
               hit.a11yId == L"quick_edit_preset_paris");
    }
}

void testCouiPopoverSurfaceAndRadius() {
    using namespace island::widget_popover;
    using namespace island::accessible;

    const HighContrastPalette noHc{};
    const auto couiLight = widgetTokens(WidgetTheme::CouiLight, 1.0f, noHc);
    const auto couiDark = widgetTokens(WidgetTheme::CouiDark, 1.0f, noHc);
    const auto solidLight = widgetTokens(WidgetTheme::SolidLight, 1.0f, noHc);
    const auto solidDark = widgetTokens(WidgetTheme::SolidDark, 1.0f, noHc);

    // COUI 17 popovers use 24dp outer radius, 16dp nested quick-edit radius, and #FFFFFF / #1E1E1E floating surfaces.
    EXPECT(std::fabs(popoverOuterRadius(WidgetTheme::CouiLight) - 24.f) < 1e-5f);
    EXPECT(std::fabs(popoverOuterRadius(WidgetTheme::CouiDark) - 24.f) < 1e-5f);
    EXPECT(std::fabs(popoverQuickEditRadius(true) - 16.f) < 1e-5f);
    EXPECT(popoverSurfaceBg(couiLight) == 0xffffffu);
    EXPECT(popoverSurfaceBg(couiDark) == 0x1e1e1eu);
    EXPECT(std::fabs(popoverBorderAlpha(couiLight) - 20.f / 255.f) < 1e-4f);
    EXPECT(std::fabs(popoverBorderAlpha(couiDark) - 34.f / 255.f) < 1e-4f);

    // Classic solidLight / solidDark popovers remain 16dp outer, 12dp nested, cardBg surface, >= 0.22 border floor.
    EXPECT(std::fabs(popoverOuterRadius(WidgetTheme::SolidLight) - 16.f) < 1e-5f);
    EXPECT(std::fabs(popoverOuterRadius(WidgetTheme::SolidDark) - 16.f) < 1e-5f);
    EXPECT(std::fabs(popoverQuickEditRadius(false) - 12.f) < 1e-5f);
    EXPECT(popoverSurfaceBg(solidLight) == solidLight.cardBg);
    EXPECT(popoverSurfaceBg(solidDark) == solidDark.cardBg);
    EXPECT(popoverBorderAlpha(solidLight) >= 0.22f);
    EXPECT(popoverBorderAlpha(solidDark) >= 0.22f);

    // High Contrast forces full-opacity border while preserving COUI 24dp outer radius.
    HighContrastPalette hc{};
    hc.active = true;
    const auto couiHc = widgetTokens(WidgetTheme::CouiDark, 1.0f, hc);
    EXPECT(std::fabs(popoverOuterRadius(WidgetTheme::CouiDark) - 24.f) < 1e-5f);
    EXPECT(std::fabs(popoverBorderAlpha(couiHc) - 1.0f) < 1e-5f);
}

void testPopoverTargetSizesAndKeyboardAutoScroll() {
    using namespace island::widget_popover;

    PopoverLayoutInput in{};
    in.supportsLarge = true;
    in.size = L"medium";
    in.theme = island::accessible::WidgetTheme::CouiLight;
    in.quickEditExpanded = true;
    in.quickEditHasHintOrError = true;
    in.quickEditShowWorldCityPresets = true;
    in.quickEditCurrentValue = L"Tokyo";
    in.maxHeightDip = 520.f;
    for (int i = 0; i < 10; ++i) {
        in.actions.push_back({30 + i, L"action_" + std::to_wstring(30 + i), L"Action " + std::to_wstring(i), false,
                              i == 9, false, i == 6});
    }

    const auto lo = PopoverLayout::build(in);

    // WCAG 2.2 SC 2.5.8: every interactive control in the popover must be >= 24x24 DIP.
    EXPECT(lo.closeBtnRect.width() >= 24.f && lo.closeBtnRect.height() >= 24.f);
    EXPECT(lo.scaleTrackRect.width() >= 24.f && lo.scaleTrackRect.height() >= 24.f);
    EXPECT(lo.opacityTrackRect.width() >= 24.f && lo.opacityTrackRect.height() >= 24.f);
    EXPECT(lo.quickEditCancelRect.width() >= 24.f && lo.quickEditCancelRect.height() >= 24.f);
    EXPECT(lo.quickEditSaveRect.width() >= 24.f && lo.quickEditSaveRect.height() >= 24.f);
    for (const auto& chip : lo.quickEditPresetChips) {
        EXPECT(chip.rect.width() >= 24.f && chip.rect.height() >= 24.f);
    }
    for (const auto& pill : lo.sizePills) {
        EXPECT(pill.rect.width() >= 24.f && pill.rect.height() >= 24.f);
    }
    for (const auto& pill : lo.themePills) {
        EXPECT(pill.rect.width() >= 24.f && pill.rect.height() >= 24.f);
    }
    for (const auto& btn : lo.moveButtons) {
        EXPECT(btn.rect.width() >= 24.f && btn.rect.height() >= 24.f);
    }
    for (const auto& row : lo.actionRows) {
        EXPECT(row.rect.width() >= 24.f && row.rect.height() >= 24.f);
    }

    // Action row identification distinguishes scrollable rows from header/slider controls.
    EXPECT(lo.isActionRowId(L"action_30", in.actions));
    EXPECT(lo.isActionRowId(L"action_39", in.actions));
    EXPECT(!lo.isActionRowId(L"popover_close", in.actions));
    EXPECT(!lo.isActionRowId(L"slider_scale", in.actions));

    // Focusing an offscreen bottom action row computes a scroll offset that brings it completely inside the viewport.
    EXPECT(lo.maxScrollDip > 0.f);
    EXPECT(!lo.actionRows.back().visible);
    const auto scrollToLast = lo.scrollOffsetToRevealAction(L"action_39", in.actions);
    EXPECT(scrollToLast.has_value() && *scrollToLast > 0.f && *scrollToLast <= lo.maxScrollDip + 0.5f);

    auto scrolledDownIn = in;
    scrolledDownIn.scrollOffsetDip = scrollToLast.value_or(0.f);
    const auto scrolledDownLo = PopoverLayout::build(scrolledDownIn);
    EXPECT(scrolledDownLo.actionRows.back().visible);
    EXPECT(scrolledDownLo.actionRows.back().rect.top >= scrolledDownLo.actionsViewportRect.top - 0.5f);
    EXPECT(scrolledDownLo.actionRows.back().rect.bottom <= scrolledDownLo.actionsViewportRect.bottom + 0.5f);
    // Already-visible row needs no scroll adjustment.
    EXPECT(!scrolledDownLo.scrollOffsetToRevealAction(L"action_39", in.actions).has_value());

    // Focusing the first row while scrolled down scrolls back up to reveal it completely.
    EXPECT(!scrolledDownLo.actionRows.front().visible);
    const auto scrollToFirst = scrolledDownLo.scrollOffsetToRevealAction(L"action_30", in.actions);
    EXPECT(scrollToFirst.has_value() && *scrollToFirst < scrolledDownLo.scrollOffsetDip);
    auto scrolledUpIn = in;
    scrolledUpIn.scrollOffsetDip = scrollToFirst.value_or(0.f);
    const auto scrolledUpLo = PopoverLayout::build(scrolledUpIn);
    EXPECT(scrolledUpLo.actionRows.front().visible);
    EXPECT(scrolledUpLo.actionRows.front().rect.top >= scrolledUpLo.actionsViewportRect.top - 0.5f);

    // PageDown (VK_NEXT) and PageUp (VK_PRIOR) scroll within [0, maxScrollDip].
    const float pagedDown = lo.computePageScrollOffset(1);
    EXPECT(pagedDown > lo.scrollOffsetDip && pagedDown <= lo.maxScrollDip);
    const float pagedUpFromTop = lo.computePageScrollOffset(-1);
    EXPECT(std::fabs(pagedUpFromTop - 0.f) < 1e-4f);
    const float pagedUpFromBottom = scrolledDownLo.computePageScrollOffset(-1);
    EXPECT(pagedUpFromBottom < scrolledDownLo.scrollOffsetDip && pagedUpFromBottom >= 0.f);
}

} // namespace

int main() {
    const auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (!root.empty()) {
        island::i18n::init(root, "en-US");
    }

    testWorkAreaClamping();
    testSliderValueMapping();
    testLayoutHitTestingAndScroll();
    testQuickEditValidation();
    testMotionPolicyStaticFallback();
    testDeleteConfirmationAndWorldCityChips();
    testCouiPopoverSurfaceAndRadius();
    testPopoverTargetSizesAndKeyboardAutoScroll();

    island::i18n::setSystemLocaleOverrideForTest("");
    if (gFailures > 0) {
        std::cerr << gFailures << " popover test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "[PASS] widget_popover_test\n";
    return 0;
}
