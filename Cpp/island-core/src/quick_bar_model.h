#pragma once

#include "a11y_policy.h"
#include "i18n.h"
#include "morph.h"
#include "tokens60.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::quick_bar {

struct RectF {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;

    float width() const noexcept { return std::max(0.f, right - left); }
    float height() const noexcept { return std::max(0.f, bottom - top); }
    bool empty() const noexcept { return right <= left || bottom <= top; }
    bool contains(float x, float y) const noexcept {
        return !empty() && x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct WorkAreaI {
    long left = 0;
    long top = 0;
    long right = 1920;
    long bottom = 1080;
};

struct PointI {
    long x = 0;
    long y = 0;
};

inline constexpr float kBarWidthDip = 468.f;
inline constexpr float kBarPadDip = 16.f;
inline constexpr size_t kMaxInputChars = 512u;

enum class HitTarget {
    None = 0,
    Input,
    CancelButton,
    SubmitButton,
    CloseButton,
};

enum class KeyAction {
    None = 0,
    Close,
    Submit,
};

inline KeyAction resolveButtonActivationKey(HitTarget focused, uint32_t vk, bool imeComposing) noexcept {
    if (imeComposing) return KeyAction::None;
    constexpr uint32_t kVkReturn = 0x0Du;
    constexpr uint32_t kVkSpace = 0x20u;
    if (vk == kVkReturn) {
        return focused == HitTarget::CancelButton ? KeyAction::Close : KeyAction::Submit;
    }
    if (vk == kVkSpace) {
        if (focused == HitTarget::CancelButton) return KeyAction::Close;
        if (focused == HitTarget::SubmitButton) return KeyAction::Submit;
    }
    return KeyAction::None;
}

inline bool shouldIgnoreCharInput(HitTarget focused, wchar_t ch, bool busy) noexcept {
    if (busy) return true;
    const uint32_t cp = static_cast<uint32_t>(ch);
    if (cp < 0x20u || cp == 0x7Fu) return true;
    if (ch == L' ' && (focused == HitTarget::CancelButton || focused == HitTarget::SubmitButton)) {
        return true;
    }
    return false;
}

inline constexpr dotisle::tokens60::AlphaColor quickBarSurfaceBorder(const dotisle::tokens60::Palette& pal) noexcept {
    return pal.borderSurface;
}

inline constexpr dotisle::tokens60::AlphaColor
quickBarUnfocusedInputBorder(const dotisle::tokens60::Palette& pal) noexcept {
    return pal.borderSurface;
}

inline constexpr dotisle::tokens60::AlphaColor quickBarCancelBorder(const dotisle::tokens60::Palette& pal) noexcept {
    return pal.borderSurface;
}

inline constexpr dotisle::tokens60::AlphaColor
quickBarPlaceholderColor(const dotisle::tokens60::Palette& pal) noexcept {
    return dotisle::tokens60::AlphaColor{pal.textTertiary, 1.0f};
}

inline PointI centerInWorkArea(long widthPx, long heightPx, WorkAreaI work, long marginPx = 12) noexcept {
    const long w = std::max<long>(1, widthPx);
    const long h = std::max<long>(1, heightPx);
    const long workW = std::max<long>(1, work.right - work.left);
    const long workH = std::max<long>(1, work.bottom - work.top);
    const long effMarginX = (workW > w + marginPx * 2) ? marginPx : 0;
    const long effMarginY = (workH > h + marginPx * 2) ? marginPx : 0;

    const long cx = work.left + (workW - w) / 2;
    const long cy = work.top + (workH - h) / 2;
    const long minX = work.left + effMarginX;
    const long maxX = std::max(minX, work.right - w - effMarginX);
    const long minY = work.top + effMarginY;
    const long maxY = std::max(minY, work.bottom - h - effMarginY);
    return {std::clamp(cx, minX, maxX), std::clamp(cy, minY, maxY)};
}

struct QuickBarStrings {
    std::wstring title;
    std::wstring placeholder;
    std::wstring cancel;
    std::wstring parse;
    std::wstring confirm;
    std::wstring busy;
    std::wstring submitFailed;
    std::wstring parsing;
    std::wstring inputName;
    std::wstring hintKeys;

    static QuickBarStrings current() {
        const bool en = i18n::isEnglish();
        return {
            .title = i18n::tr("quick.title", en ? L"DotIsle · Quick Reminder" : L"点屿 · 一句话提醒"),
            .placeholder =
                i18n::tr("quick.placeholder", en ? L"e.g., Drink water in 20m, or Submit report tomorrow 9:00"
                                                 : L"例如：20分钟后喝水，或明天9:00交稿"),
            .cancel = i18n::tr("quick.cancel", en ? L"Cancel" : L"取消"),
            .parse = i18n::tr("quick.parse", en ? L"Parse Time" : L"解析时间"),
            .confirm = i18n::tr("quick.confirm", en ? L"Confirm" : L"确认创建"),
            .busy = i18n::tr("quick.busy", en ? L"Busy right now, please try again" : L"当前忙，请稍后重试"),
            .submitFailed = i18n::tr("quick.submitFailed", en ? L"Failed to submit reminder" : L"提醒提交失败"),
            .parsing = i18n::tr("quick.parsing", en ? L"Parsing…" : L"正在解析…"),
            .inputName = i18n::tr("quick.inputName", en ? L"Reminder input" : L"提醒内容输入框"),
            .hintKeys = i18n::tr("quick.hintKeys",
                                 en ? L"Enter to parse/confirm · Esc to close" : L"Enter 解析/确认 · Esc 关闭"),
        };
    }
};

struct QuickBarLayout {
    float widthDip = kBarWidthDip;
    float heightDip = 148.f;
    RectF headerRect{};
    RectF closeBtnRect{};
    RectF inputRect{};
    RectF statusRect{};
    RectF hintRect{};
    RectF cancelBtnRect{};
    RectF submitBtnRect{};

    static QuickBarLayout build(bool hasStatusMessage) noexcept {
        QuickBarLayout lo{};
        lo.widthDip = kBarWidthDip;
        const float pad = kBarPadDip;
        const float innerW = lo.widthDip - pad * 2.f;
        float y = pad;

        lo.headerRect = {pad, y, pad + innerW - 28.f, y + 22.f};
        lo.closeBtnRect = {lo.widthDip - pad - 22.f, y, lo.widthDip - pad, y + 22.f};
        y += 30.f;

        lo.inputRect = {pad, y, pad + innerW, y + 36.f};
        y += 44.f;

        if (hasStatusMessage) {
            lo.statusRect = {pad, y, pad + innerW, y + 34.f};
            y += 40.f;
        } else {
            lo.statusRect = {};
        }

        const float btnH = 30.f;
        const float submitW = 104.f;
        const float cancelW = 84.f;
        const float btnGap = 8.f;
        lo.submitBtnRect = {pad + innerW - submitW, y, pad + innerW, y + btnH};
        lo.cancelBtnRect = {lo.submitBtnRect.left - btnGap - cancelW, y, lo.submitBtnRect.left - btnGap, y + btnH};
        lo.hintRect = {pad, y, std::max(pad, lo.cancelBtnRect.left - 10.f), y + btnH};
        lo.heightDip = y + btnH + pad;
        return lo;
    }

    HitTarget hitTest(float dipX, float dipY) const noexcept {
        if (closeBtnRect.contains(dipX, dipY)) return HitTarget::CloseButton;
        if (submitBtnRect.contains(dipX, dipY)) return HitTarget::SubmitButton;
        if (cancelBtnRect.contains(dipX, dipY)) return HitTarget::CancelButton;
        if (inputRect.contains(dipX, dipY)) return HitTarget::Input;
        return HitTarget::None;
    }
};

struct QuickBarState {
    std::wstring inputText;
    std::wstring compositionText;
    std::wstring token;
    std::wstring statusMessage;
    size_t caret = 0;
    bool selectAll = false;
    bool busy = false;
    bool hasError = false;
    unsigned request = 0;

    void reset() {
        inputText.clear();
        compositionText.clear();
        token.clear();
        statusMessage.clear();
        caret = 0;
        selectAll = false;
        busy = false;
        hasError = false;
    }

    void invalidateParsedToken() {
        if (!token.empty() || !statusMessage.empty() || hasError) {
            token.clear();
            statusMessage.clear();
            hasError = false;
        }
    }

    void setInputText(std::wstring_view text) {
        std::wstring cleaned(text);
        std::erase_if(cleaned, [](wchar_t ch) { return ch == L'\r' || ch == L'\n'; });
        if (cleaned.size() > kMaxInputChars) cleaned.resize(kMaxInputChars);
        inputText = std::move(cleaned);
        caret = inputText.size();
        selectAll = false;
        compositionText.clear();
        invalidateParsedToken();
    }

    bool deleteSelection() {
        if (!selectAll) return false;
        inputText.clear();
        caret = 0;
        selectAll = false;
        invalidateParsedToken();
        return true;
    }

    void insertText(std::wstring_view text) {
        if (busy || text.empty()) return;
        std::wstring cleaned(text);
        std::erase_if(cleaned, [](wchar_t ch) { return ch == L'\r' || ch == L'\n'; });
        if (cleaned.empty()) return;
        deleteSelection();
        const size_t room = (inputText.size() < kMaxInputChars) ? (kMaxInputChars - inputText.size()) : 0u;
        if (cleaned.size() > room) cleaned.resize(room);
        if (cleaned.empty()) return;
        caret = std::min(caret, inputText.size());
        inputText.insert(caret, cleaned);
        caret += cleaned.size();
        invalidateParsedToken();
    }

    void backspace() {
        if (busy) return;
        if (deleteSelection()) return;
        if (caret > 0 && caret <= inputText.size()) {
            inputText.erase(caret - 1, 1);
            --caret;
            invalidateParsedToken();
        }
    }

    void delForward() {
        if (busy) return;
        if (deleteSelection()) return;
        if (caret < inputText.size()) {
            inputText.erase(caret, 1);
            invalidateParsedToken();
        }
    }

    void moveCaretLeft() {
        selectAll = false;
        if (caret > 0) --caret;
    }

    void moveCaretRight() {
        selectAll = false;
        if (caret < inputText.size()) ++caret;
    }

    void moveCaretHome() {
        selectAll = false;
        caret = 0;
    }

    void moveCaretEnd() {
        selectAll = false;
        caret = inputText.size();
    }

    void setComposition(std::wstring_view comp) { compositionText = std::wstring(comp); }

    void commitComposition(std::wstring_view committed) {
        compositionText.clear();
        if (!committed.empty()) insertText(committed);
    }

    std::wstring displayInputText() const {
        if (compositionText.empty()) return inputText;
        const size_t pos = std::min(caret, inputText.size());
        std::wstring out;
        out.reserve(inputText.size() + compositionText.size());
        out.append(inputText, 0, pos);
        out.append(compositionText);
        out.append(inputText, pos, std::wstring::npos);
        return out;
    }

    std::wstring primaryButtonLabel() const {
        const auto s = QuickBarStrings::current();
        if (busy) return s.parsing;
        return token.empty() ? s.parse : s.confirm;
    }
};

// App-level motion gated open animation for the Direct2D Quick Reminder bar.
// Strictly uses island::a11y::isAppMotionAllowed(...) and never SPI_GETCLIENTAREAANIMATION.
struct QuickBarOpenAnim {
    static constexpr double kOmega = 34.0;
    static constexpr double kZeta = 0.88;

    AnalyticSpringAxis axis{1.0, 1.0, 0.0, 0.0, kOmega, kZeta};

    void startOpen(double nowSec, bool animationEnabled, bool reduceMotionEnabled,
                   bool persistentReducedMotion) noexcept {
        if (!island::a11y::isAppMotionAllowed(animationEnabled, reduceMotionEnabled, persistentReducedMotion)) {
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

} // namespace island::quick_bar
