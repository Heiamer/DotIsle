#include "floating_menu.h"
#include "quick_bar_model.h"
#include "accessible_palette.h"
#include "activity_pills.h"
#include "a11y_policy.h"
#include "i18n.h"
#include "music.h"

#include <cmath>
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

bool hasCjk(std::wstring_view s) {
    for (wchar_t ch : s) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x3000u && cp <= 0x303Fu) ||
            (cp >= 0xFF00u && cp <= 0xFFEFu)) {
            return true;
        }
    }
    return false;
}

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
        if (std::filesystem::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) return cur;
        if (!cur.has_parent_path() || cur == cur.parent_path()) break;
        cur = cur.parent_path();
    }
    return {};
}

bool boxesOverlap(const island::Box& a, const island::Box& b) noexcept {
    if (a.width <= 0.f || a.height <= 0.f || b.width <= 0.f || b.height <= 0.f) return false;
    return a.left < b.left + b.width && a.left + a.width > b.left && a.top < b.top + b.height &&
           a.top + a.height > b.top;
}

void testFloatingMenuLayoutAndClamping() {
    using namespace island::floating_menu;

    std::vector<FloatingMenuItem> items{
        {1u, L"Open File", true, false, false, false},
        {2u, L"Show in Explorer", false, false, false, false},
        FloatingMenuItem::makeSeparator(),
        {3u, L"Launch at Startup", true, true, false, false},
        {4u, L"Exit", true, false, false, true},
    };
    const auto lo = FloatingMenuLayout::build(items);
    EXPECT(lo.widthDip >= kMenuMinWidthDip && lo.widthDip <= kMenuMaxWidthDip);
    EXPECT(lo.heightDip > 100.f);
    EXPECT(lo.rows.size() == items.size());

    // Hit testing: enabled row hits; disabled row and separator return -1.
    const auto& r0 = lo.rows[0].rect;
    EXPECT(lo.hitTest((r0.left + r0.right) * 0.5f, (r0.top + r0.bottom) * 0.5f) == 0);
    const auto& r1 = lo.rows[1].rect;
    EXPECT(lo.hitTest((r1.left + r1.right) * 0.5f, (r1.top + r1.bottom) * 0.5f) == -1);
    const auto& r2 = lo.rows[2].rect;
    EXPECT(lo.hitTest((r2.left + r2.right) * 0.5f, (r2.top + r2.bottom) * 0.5f) == -1);
    const auto& r3 = lo.rows[3].rect;
    EXPECT(lo.hitTest((r3.left + r3.right) * 0.5f, (r3.top + r3.bottom) * 0.5f) == 3);

    // Keyboard navigation skips disabled items and separators.
    FloatingMenuNavState nav{};
    EXPECT(nav.selectFirst(items) == 0);
    EXPECT(nav.activeCommandId(items) == 1u);
    EXPECT(nav.move(items, +1) == 3);
    EXPECT(nav.activeCommandId(items) == 3u);
    EXPECT(nav.move(items, +1) == 4);
    EXPECT(nav.move(items, +1) == 0); // wrap around
    EXPECT(nav.move(items, -1) == 4); // reverse wrap
    EXPECT(nav.selectLast(items) == 4);

    // Multi-monitor clamping: bottom-right corner flips inside work area.
    const WorkAreaI primary{0, 0, 1920, 1080};
    const auto p1 = clampToWorkArea({1910, 1070}, 240, 220, primary);
    EXPECT(p1.x >= primary.left && p1.x + 240 <= primary.right);
    EXPECT(p1.y >= primary.top && p1.y + 220 <= primary.bottom);

    // Secondary monitor with negative coordinates (left of primary).
    const WorkAreaI leftMon{-1920, 0, 0, 1080};
    const auto p2 = clampToWorkArea({-1915, 50}, 240, 220, leftMon);
    EXPECT(p2.x >= leftMon.left && p2.x + 240 <= leftMon.right);
    EXPECT(p2.y >= leftMon.top && p2.y + 220 <= leftMon.bottom);

    // Motion gating via a11y::isAppMotionAllowed
    FloatingMenuAnim anim{};
    anim.startOpen(10.0, false, false, false);
    EXPECT(!anim.active(10.0));
    EXPECT(anim.alpha(10.0) == 1.0f);

    anim.startOpen(10.0, true, true, false);
    EXPECT(!anim.active(10.0));
    EXPECT(anim.scale(10.0) == 1.0f);

    anim.startOpen(10.0, true, false, true);
    EXPECT(!anim.active(10.0));
    EXPECT(anim.alpha(10.0) == 1.0f);

    anim.startOpen(10.0, true, false, false);
    EXPECT(anim.active(10.0));
    EXPECT(anim.alpha(10.0) < 0.1f);
    EXPECT(anim.alpha(10.5) > 0.95f);
}

void testMenuBuildersInBothLocales() {
    using namespace island::floating_menu;
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    // en-US: zero CJK across all 3 menus
    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");

    const auto shelfEn = buildShelfMenuItems(true, false, false, false);
    EXPECT(shelfEn.size() == 6);
    for (const auto& it : shelfEn) {
        if (!it.separator) EXPECT(!it.label.empty() && !hasCjk(it.label));
    }

    const auto trayEn = buildTrayMenuItems(true, true, true, false);
    bool sawBreakerDisabled = false;
    bool sawRetryCmd8 = false;
    bool sawAutoStartChecked = false;
    for (const auto& it : trayEn) {
        if (!it.separator) EXPECT(!it.label.empty() && !hasCjk(it.label));
        if (it.id == 0u && !it.separator && !it.enabled) sawBreakerDisabled = true;
        if (it.id == 8u && it.enabled) sawRetryCmd8 = true;
        if (it.id == 7u && it.checked) sawAutoStartChecked = true;
    }
    EXPECT(sawBreakerDisabled && sawRetryCmd8 && sawAutoStartChecked);

    const auto caps = island::single_pointer::resolveIslandMenuCapabilities(false, false, false, false, false, true);
    const auto islandEn = buildIslandActionMenuItems(false, false, false, false, caps);
    EXPECT(!islandEn.empty());
    for (const auto& it : islandEn) {
        if (!it.separator) EXPECT(!it.label.empty() && !hasCjk(it.label));
    }

    // zh-CN: localized Chinese labels
    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    island::i18n::setLanguage("zh-CN");
    const auto shelfZh = buildShelfMenuItems(true, true, true, true);
    EXPECT(shelfZh[0].id == 1u && !shelfZh[0].enabled); // missing chip disables open
    EXPECT(shelfZh[0].label == L"\u6253\u5f00\u6587\u4ef6");
    EXPECT(shelfZh.back().id == 5u && !shelfZh.back().enabled); // empty shelf disables clear

    island::i18n::setSystemLocaleOverrideForTest("");
}

void testQuickBarModelLayoutImeAndMotion() {
    using namespace island::quick_bar;
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    // Layout and centering/clamping on primary and secondary monitors
    const auto loCompact = QuickBarLayout::build(false);
    const auto loStatus = QuickBarLayout::build(true);
    EXPECT(loCompact.widthDip == kBarWidthDip);
    EXPECT(loStatus.heightDip > loCompact.heightDip);
    EXPECT(loCompact.cancelBtnRect.right < loCompact.submitBtnRect.left);
    EXPECT(loCompact.hitTest(loCompact.inputRect.left + 10.f, loCompact.inputRect.top + 10.f) == HitTarget::Input);
    EXPECT(loCompact.hitTest(loCompact.submitBtnRect.left + 10.f, loCompact.submitBtnRect.top + 10.f) ==
           HitTarget::SubmitButton);

    const WorkAreaI primary{0, 0, 1920, 1080};
    const auto p1 = centerInWorkArea(936, 300, primary, 12);
    EXPECT(p1.x >= primary.left && p1.x + 936 <= primary.right);
    EXPECT(p1.y >= primary.top && p1.y + 300 <= primary.bottom);

    const WorkAreaI smallMon{-800, 0, 0, 600};
    const auto p2 = centerInWorkArea(936, 300, smallMon, 12);
    EXPECT(p2.x == smallMon.left);

    // Keyboard editing & IME composition
    QuickBarState st{};
    st.insertText(L"drink water");
    EXPECT(st.inputText == L"drink water" && st.caret == 11);
    for (int i = 0; i < 5; ++i)
        st.moveCaretLeft();
    st.insertText(L"more ");
    EXPECT(st.inputText == L"drink more water");
    st.selectAll = true;
    st.insertText(L"20min ");
    EXPECT(st.inputText == L"20min ");

    // IME composition lifecycle: start -> update -> commit
    st.setComposition(L"he'shui");
    EXPECT(!st.compositionText.empty() && st.displayInputText() == L"20min he'shui");
    st.commitComposition(L"\u559d\u6c34");
    EXPECT(st.compositionText.empty() && st.inputText == L"20min \u559d\u6c34");

    // Two-step parse -> confirm flow; editing invalidates parsed token
    st.token = L"draft-token-1";
    st.statusMessage = L"09:20 Drink water";
    EXPECT(!st.token.empty());
    st.backspace();
    EXPECT(st.token.empty() && st.statusMessage.empty());

    // Motion gating
    QuickBarOpenAnim anim{};
    anim.startOpen(5.0, false, false, false);
    EXPECT(!anim.active(5.0) && anim.alpha(5.0) == 1.0f);
    anim.startOpen(5.0, true, false, true);
    EXPECT(!anim.active(5.0) && anim.alpha(5.0) == 1.0f);
    anim.startOpen(5.0, true, false, false);
    EXPECT(anim.active(5.0) && anim.alpha(5.0) < 0.1f && anim.alpha(5.5) > 0.95f);

    // Keyboard button activation (SC 2.1.1): Space activates focused Cancel/Submit without hijacking focus via WM_CHAR
    constexpr uint32_t kVkReturn = 0x0Du;
    constexpr uint32_t kVkSpace = 0x20u;
    EXPECT(resolveButtonActivationKey(HitTarget::CancelButton, kVkSpace, false) == KeyAction::Close);
    EXPECT(resolveButtonActivationKey(HitTarget::SubmitButton, kVkSpace, false) == KeyAction::Submit);
    EXPECT(resolveButtonActivationKey(HitTarget::Input, kVkSpace, false) == KeyAction::None);
    EXPECT(resolveButtonActivationKey(HitTarget::CancelButton, kVkReturn, false) == KeyAction::Close);
    EXPECT(resolveButtonActivationKey(HitTarget::SubmitButton, kVkReturn, false) == KeyAction::Submit);
    EXPECT(resolveButtonActivationKey(HitTarget::Input, kVkReturn, false) == KeyAction::Submit);
    EXPECT(resolveButtonActivationKey(HitTarget::SubmitButton, kVkSpace, true) == KeyAction::None);
    EXPECT(resolveButtonActivationKey(HitTarget::Input, kVkReturn, true) == KeyAction::None);

    EXPECT(shouldIgnoreCharInput(HitTarget::CancelButton, L' ', false));
    EXPECT(shouldIgnoreCharInput(HitTarget::SubmitButton, L' ', false));
    EXPECT(!shouldIgnoreCharInput(HitTarget::Input, L' ', false));
    EXPECT(!shouldIgnoreCharInput(HitTarget::CancelButton, L'a', false));
    EXPECT(!shouldIgnoreCharInput(HitTarget::SubmitButton, L'a', false));
    EXPECT(shouldIgnoreCharInput(HitTarget::Input, L'a', true));
    EXPECT(shouldIgnoreCharInput(HitTarget::Input, L'\r', false));

    // WCAG 2.2 AA contrast for Quick Reminder Bar & Floating Menu (SC 1.4.3 text >= 4.5:1, SC 1.4.11 UI >= 3.0:1)
    for (bool dark : {false, true}) {
        const auto& pal = dotisle::tokens60::palette(dark);
        const auto bgSurface = island::accessible::unpackRgb(pal.bgSurface);
        const auto bgInset = island::accessible::unpackRgb(pal.bgInset);

        const auto placeholder = quickBarPlaceholderColor(pal);
        const auto placeholderFg = island::accessible::compositeOver(placeholder.rgb, placeholder.alpha, bgInset);
        EXPECT(island::accessible::contrastRatio(placeholderFg, bgInset) >= 4.5);

        const auto surfaceBorder = quickBarSurfaceBorder(pal);
        const auto surfaceBorderOnBg =
            island::accessible::compositeOver(surfaceBorder.rgb, surfaceBorder.alpha, bgSurface);
        EXPECT(island::accessible::contrastRatio(surfaceBorderOnBg, bgSurface) >= 3.0);

        const auto inputBorder = quickBarUnfocusedInputBorder(pal);
        const auto inputBorderOnInset = island::accessible::compositeOver(inputBorder.rgb, inputBorder.alpha, bgInset);
        const auto inputBorderOnSurface =
            island::accessible::compositeOver(inputBorder.rgb, inputBorder.alpha, bgSurface);
        EXPECT(island::accessible::contrastRatio(inputBorderOnInset, bgInset) >= 3.0);
        EXPECT(island::accessible::contrastRatio(inputBorderOnSurface, bgSurface) >= 3.0);

        const auto cancelBorder = quickBarCancelBorder(pal);
        const auto cancelBorderOnInset =
            island::accessible::compositeOver(cancelBorder.rgb, cancelBorder.alpha, bgInset);
        const auto cancelBorderOnSurface =
            island::accessible::compositeOver(cancelBorder.rgb, cancelBorder.alpha, bgSurface);
        EXPECT(island::accessible::contrastRatio(cancelBorderOnInset, bgInset) >= 3.0);
        EXPECT(island::accessible::contrastRatio(cancelBorderOnSurface, bgSurface) >= 3.0);

        // Floating Menu outer border uses full pal.borderSurface alpha
        const auto menuBorderOnSurface =
            island::accessible::compositeOver(pal.borderSurface.rgb, pal.borderSurface.alpha, bgSurface);
        EXPECT(island::accessible::contrastRatio(menuBorderOnSurface, bgSurface) >= 3.0);
    }

    // en-US zero-CJK strings
    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");
    const auto s = QuickBarStrings::current();
    EXPECT(!s.title.empty() && !hasCjk(s.title));
    EXPECT(!s.placeholder.empty() && !hasCjk(s.placeholder));
    EXPECT(!s.cancel.empty() && !hasCjk(s.cancel));
    EXPECT(!s.parse.empty() && !hasCjk(s.parse));
    EXPECT(!s.confirm.empty() && !hasCjk(s.confirm));
    EXPECT(!s.busy.empty() && !hasCjk(s.busy));
    EXPECT(!s.submitFailed.empty() && !hasCjk(s.submitFailed));
    EXPECT(!s.parsing.empty() && !hasCjk(s.parsing));
    EXPECT(!s.inputName.empty() && !hasCjk(s.inputName));
    EXPECT(!s.hintKeys.empty() && !hasCjk(s.hintKeys));
    island::i18n::setSystemLocaleOverrideForTest("");
}

void testDynamicActivityPillWidthsAndHitSync() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    const float w = island::ActivityLayout::width;
    const float h = island::ActivityLayout::height;

    for (const char* locale : {"en-US", "zh-CN"}) {
        island::i18n::setSystemLocaleOverrideForTest(locale);
        island::i18n::init(root, locale);

        const auto pillsActive = island::currentActivityPillMetrics(false);
        const auto pillsPaused = island::currentActivityPillMetrics(true);

        // en-US labels ("Mark All", "Manage List ›", "Approve", "Reject", "Pause", "Clear") must measure wider
        // than legacy narrow fixed widths (60dp / 40dp / 32dp) and never collide.
        const auto closeBox = island::ActivityLayout::closeBox(w);

        // 1. Todo card
        const auto todoNew = island::ActivityLayout::todoNewBox(w, pillsActive);
        const auto todoFooter = island::ActivityLayout::todoFooterBox(w, h, pillsActive);
        EXPECT(todoNew.width >= 52.f && !boxesOverlap(todoNew, closeBox));
        EXPECT(todoFooter.width >= 68.f && todoFooter.left >= 18.f);

        island::Activity todoCard{};
        todoCard.card = island::Card::todo;
        EXPECT(island::ActivityLayout::hit(todoCard, w, h, todoNew.left + todoNew.width * 0.5f,
                                           todoNew.top + todoNew.height * 0.5f,
                                           pillsActive) == island::Control::todoNew);
        EXPECT(island::ActivityLayout::hit(todoCard, w, h, todoFooter.left + todoFooter.width * 0.5f,
                                           todoFooter.top + todoFooter.height * 0.5f,
                                           pillsActive) == island::Control::todoManage);

        // 2. Inbox card
        const auto markAll = island::ActivityLayout::inboxMarkAllBox(w, pillsActive);
        const auto inboxFooter = island::ActivityLayout::inboxFooterBox(w, h, pillsActive);
        EXPECT(markAll.width >= 60.f && !boxesOverlap(markAll, closeBox));
        EXPECT(inboxFooter.width >= 68.f);

        island::Activity inboxCard{};
        inboxCard.card = island::Card::inbox;
        EXPECT(island::ActivityLayout::hit(inboxCard, w, h, markAll.left + markAll.width * 0.5f,
                                           markAll.top + markAll.height * 0.5f,
                                           pillsActive) == island::Control::inboxMarkAllRead);
        EXPECT(island::ActivityLayout::hit(inboxCard, w, h, inboxFooter.left + inboxFooter.width * 0.5f,
                                           inboxFooter.top + inboxFooter.height * 0.5f,
                                           pillsActive) == island::Control::inboxSettings);

        // 3. Clipboard card (active and paused states)
        for (const auto& pm : {pillsActive, pillsPaused}) {
            const auto clipClear = island::ActivityLayout::clipboardClearBox(w, pm);
            const auto clipPause = island::ActivityLayout::clipboardPauseBox(w, pm);
            EXPECT(!boxesOverlap(clipClear, closeBox));
            EXPECT(!boxesOverlap(clipPause, clipClear));
            EXPECT(clipPause.left > 140.f);

            island::Activity clipCard{};
            clipCard.card = island::Card::clipboard;
            EXPECT(island::ActivityLayout::hit(clipCard, w, h, clipPause.left + clipPause.width * 0.5f,
                                               clipPause.top + clipPause.height * 0.5f,
                                               pm) == island::Control::clipboardPause);
            EXPECT(island::ActivityLayout::hit(clipCard, w, h, clipClear.left + clipClear.width * 0.5f,
                                               clipClear.top + clipClear.height * 0.5f,
                                               pm) == island::Control::clipboardClear);
        }

        // 4. AI Session row pills (Approve + Reject + Focus + Dismiss)
        const auto aiGeom = island::ActivityLayout::aiSessionRowGeometry(w, 0, true, true, pillsActive);
        EXPECT(aiGeom.approveBox.width > 0.f && aiGeom.rejectBox.width > 0.f && aiGeom.focusBox.width > 0.f);
        EXPECT(!boxesOverlap(aiGeom.approveBox, aiGeom.rejectBox));
        EXPECT(!boxesOverlap(aiGeom.rejectBox, aiGeom.focusBox));
        EXPECT(!boxesOverlap(aiGeom.focusBox, aiGeom.dismissBox));
        EXPECT(aiGeom.textMaxWidth >= 48.f);
        EXPECT(aiGeom.hitTest(aiGeom.approveBox.left + aiGeom.approveBox.width * 0.5f,
                              aiGeom.approveBox.top + aiGeom.approveBox.height * 0.5f) ==
               island::ActivityLayout::AiSessionRowAction::approve);
        EXPECT(aiGeom.hitTest(aiGeom.rejectBox.left + aiGeom.rejectBox.width * 0.5f,
                              aiGeom.rejectBox.top + aiGeom.rejectBox.height * 0.5f) ==
               island::ActivityLayout::AiSessionRowAction::reject);
        EXPECT(aiGeom.hitTest(aiGeom.focusBox.left + aiGeom.focusBox.width * 0.5f,
                              aiGeom.focusBox.top + aiGeom.focusBox.height * 0.5f) ==
               island::ActivityLayout::AiSessionRowAction::focus);

        // 5. IM row pills (Focus + Mark Read)
        const auto imGeom = island::ActivityLayout::imRowGeometry(w, 0, true, pillsActive);
        EXPECT(imGeom.focusBox.width > 0.f && imGeom.readBox.width > 0.f);
        EXPECT(!boxesOverlap(imGeom.focusBox, imGeom.readBox));
        EXPECT(imGeom.textMaxWidth >= 60.f);
        EXPECT(imGeom.hitTest(imGeom.focusBox.left + imGeom.focusBox.width * 0.5f,
                              imGeom.focusBox.top + imGeom.focusBox.height * 0.5f) ==
               island::ActivityLayout::ImRowAction::focus);
        EXPECT(imGeom.hitTest(imGeom.readBox.left + imGeom.readBox.width * 0.5f,
                              imGeom.readBox.top + imGeom.readBox.height * 0.5f) ==
               island::ActivityLayout::ImRowAction::markRead);
    }

    island::i18n::setSystemLocaleOverrideForTest("");
}

} // namespace

int main() {
    testFloatingMenuLayoutAndClamping();
    testMenuBuildersInBothLocales();
    testQuickBarModelLayoutImeAndMotion();
    testDynamicActivityPillWidthsAndHitSync();
    if (gFailures > 0) {
        std::cerr << gFailures << " test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "All island overlays, quick bar, and dynamic pill tests passed.\n";
    return 0;
}
