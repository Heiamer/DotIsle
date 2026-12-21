#pragma once
#include "activity.h"
#include "apple_hig.h"
#include "surface_layout.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>

namespace island {
struct Artwork {
    static constexpr unsigned side = 192;
    std::array<unsigned char, side * side * 4> pixels;
};

struct Playback {
    std::wstring key, source, title, artist, line, translation, nextLine;
    std::wstring backend = L"Windows GSMTC";
    unsigned wordStart = 0, wordEnd = 0;
    double wordFraction = 0, wordDuration = 0;
    std::shared_ptr<const Artwork> artwork;
    double position = 0, duration = 0, coverVersion = 0, rate = 1;
    unsigned sessionCount = 0, sessionIndex = 0;
    bool playing = false, canSeek = false, ready = false, failed = false;
    bool operator==(const Playback&) const = default;

    std::wstring_view secondaryLyric(bool showTranslation, bool showNext) const {
        if (line.empty()) return {};
        if (showTranslation && !translation.empty() && translation != line) return translation;
        if (showNext && nextLine != line) return nextLine;
        return {};
    }
};

enum class Control {
    none,
    surface,
    like,
    previous,
    play,
    next,
    audio,
    seek,
    primary,
    auxiliary,
    cycle,
    translation,
    settings,
    sessionSwitch,
    close,
    todoNew,
    todoManage,
    inboxMarkAllRead,
    inboxSettings,
    residentFocus,
    residentTodo,
    residentCenter,
    clipboardSearch,
    clipboardPause,
    clipboardClear,
    clipboardPin,
    clipboardDelete,
    extensionFirst,
    extensionSecond,
    extensionThird,
    extensionFourth,
    shelfModeToggle,
    shelfClear,
    shelfDragAll,
    shelfItemRemove,
    inboxRowDismiss,
    aiSessionRowApprove,
    aiSessionRowReject,
    aiSessionRowFocus,
    aiSessionRowDismiss,
    imRowFocus,
    imRowMarkRead
};
inline constexpr float kMinHitTargetDip = 24.f;

// Expands any non-empty visual Box symmetrically around its center so its interactive
// pointer target meets at least minWidth x minHeight DIP (WCAG 2.2 2.5.8 Level AA).
inline constexpr Box inflateHitBox(Box box, float minWidth = kMinHitTargetDip, float minHeight = kMinHitTargetDip) {
    if (box.width <= 0.f || box.height <= 0.f) return {};
    if (box.width < minWidth) {
        const float dw = minWidth - box.width;
        box.left -= dw * 0.5f;
        box.width = minWidth;
    }
    if (box.height < minHeight) {
        const float dh = minHeight - box.height;
        box.top -= dh * 0.5f;
        box.height = minHeight;
    }
    return box;
}

// Inflates visual to at least minWidth x minHeight DIP while clamping against adjacent
// sibling boxes at the midpoint between their visual boundaries so targets never overlap.
inline constexpr Box inflateHitBoxClamped(Box visual, std::span<const Box> siblings, float minWidth = kMinHitTargetDip,
                                          float minHeight = kMinHitTargetDip) {
    Box target = inflateHitBox(visual, minWidth, minHeight);
    if (target.width <= 0.f || target.height <= 0.f) return {};
    for (const Box& sibVisual : siblings) {
        const Box sib = inflateHitBox(sibVisual, minWidth, minHeight);
        if (sib.width <= 0.f || sib.height <= 0.f) continue;
        const float tRight = target.left + target.width;
        const float tBottom = target.top + target.height;
        const float sRight = sib.left + sib.width;
        const float sBottom = sib.top + sib.height;
        if (!(target.left < sRight && tRight > sib.left && target.top < sBottom && tBottom > sib.top)) continue;

        const float vRight = visual.left + visual.width;
        const float vBottom = visual.top + visual.height;
        const float svRight = sibVisual.left + sibVisual.width;
        const float svBottom = sibVisual.top + sibVisual.height;
        const bool horizSeparated = (vRight <= sibVisual.left) || (svRight <= visual.left);
        const bool vertSeparated = (vBottom <= sibVisual.top) || (svBottom <= visual.top);

        if (horizSeparated) {
            if (vRight <= sibVisual.left) {
                const float midX = 0.5f * (vRight + sibVisual.left);
                target.width = std::max(0.f, std::min(tRight, midX) - target.left);
            } else {
                const float midX = 0.5f * (svRight + visual.left);
                const float newLeft = std::max(target.left, midX);
                target.width = std::max(0.f, tRight - newLeft);
                target.left = newLeft;
            }
        } else if (vertSeparated) {
            if (vBottom <= sibVisual.top) {
                const float midY = 0.5f * (vBottom + sibVisual.top);
                target.height = std::max(0.f, std::min(tBottom, midY) - target.top);
            } else {
                const float midY = 0.5f * (svBottom + visual.top);
                const float newTop = std::max(target.top, midY);
                target.height = std::max(0.f, tBottom - newTop);
                target.top = newTop;
            }
        }
    }
    return target;
}

inline constexpr Box inflateHitBoxClamped(Box visual, Box sibling, float minWidth = kMinHitTargetDip,
                                          float minHeight = kMinHitTargetDip) {
    const std::array<Box, 1> siblings{sibling};
    return inflateHitBoxClamped(visual, std::span<const Box>{siblings}, minWidth, minHeight);
}

// Inflates an edge-anchored strip or compact capsule to at least minWidth x minHeight DIP
// while keeping the resulting hit box clamped within [0, canvasW] x [0, canvasH].
inline constexpr Box inflateEdgeHitBox(Box visual, float canvasW, float canvasH, float minWidth = kMinHitTargetDip,
                                       float minHeight = kMinHitTargetDip) {
    Box hit = inflateHitBox(visual, minWidth, minHeight);
    if (hit.width <= 0.f || hit.height <= 0.f) return {};
    if (canvasW > 0.f) {
        if (hit.left < 0.f) hit.left = 0.f;
        if (hit.left + hit.width > canvasW) hit.left = std::max(0.f, canvasW - hit.width);
    }
    if (canvasH > 0.f) {
        if (hit.top < 0.f) hit.top = 0.f;
        if (hit.top + hit.height > canvasH) hit.top = std::max(0.f, canvasH - hit.height);
    }
    return hit;
}

inline constexpr std::pair<unsigned, Control> panelButtons[]{
    {35, Control::previous}, {36, Control::play}, {37, Control::next}, {38, Control::translation},
    {39, Control::settings}, {41, Control::like}, {48, Control::audio}};

inline Control panelHit(const PanelGeometry& panel, float xpos, float ypos) {
    for (auto [id, control] : panelButtons)
        if (panel.boxes[id].contains(xpos, ypos)) return control;
    if (panel.boxes[6].contains(xpos, ypos)) return Control::seek;
    return Control::surface;
}

inline Box extensionButtonBox(float w, float h, unsigned index, unsigned count) {
    if (count == 0 || index >= count || w < 72.f || h < 76.f) return {};
    const auto track = surface_layout::action(w, count, index);
    return {track.start, h - 43.f, track.length, 32.f};
}

inline Control extensionButtonControl(unsigned index) {
    switch (index) {
    case 0:
        return Control::extensionFirst;
    case 1:
        return Control::extensionSecond;
    case 2:
        return Control::extensionThird;
    default:
        return Control::extensionFourth;
    }
}

inline int extensionButtonIndex(Control control) {
    switch (control) {
    case Control::extensionFirst:
        return 0;
    case Control::extensionSecond:
        return 1;
    case Control::extensionThird:
        return 2;
    case Control::extensionFourth:
        return 3;
    default:
        return -1;
    }
}

inline std::wstring pluginActionKey(const Activity& card, Control control) {
    const int index = extensionButtonIndex(control);
    if (index < 0 || static_cast<size_t>(index) >= card.buttons.size() ||
        !card.buttons[static_cast<size_t>(index)].enabled)
        return {};
    const auto& buttonId = card.buttons[static_cast<size_t>(index)].id;
    if (card.id.starts_with(L"plugin:")) return card.id.substr(7) + L"/" + buttonId;
    if (card.id.starts_with(L"pcard:")) return card.id.substr(6) + L"/" + buttonId;
    if (card.id == L"calendar:reminder") return buttonId;
    if (card.id.starts_with(L"api:")) return card.id.substr(4) + L"/" + std::to_wstring(index);
    return {};
}

enum class AiSessionBottomMode {
    standard, // 全部已读 / 刷新会话 / 控制中心
    approval, // 批准 (#30D158) / 拒绝 (#FF453A) / 跳转终端或IDE (#0A84FF)
    focus,    // 跳转终端或IDE (#0A84FF) / 刷新会话 / 全部已读
};

struct AiSessionBottomTarget {
    AiSessionBottomMode mode = AiSessionBottomMode::standard;
    std::wstring approvalSessionId;
    std::wstring focusSessionId;
};

inline AiSessionBottomTarget resolveAiSessionBottomTarget(const Activity& card) {
    AiSessionBottomTarget out{};
    for (const auto& row : card.aiSessionRows) {
        if (row.awaitingApproval && out.approvalSessionId.empty()) {
            out.approvalSessionId = row.id;
            if (row.canFocus) out.focusSessionId = row.id;
        }
        if (row.canFocus && out.focusSessionId.empty()) {
            out.focusSessionId = row.id;
        }
    }
    if (!out.approvalSessionId.empty()) {
        out.mode = AiSessionBottomMode::approval;
    } else if (!out.focusSessionId.empty()) {
        out.mode = AiSessionBottomMode::focus;
    }
    return out;
}

struct ActivityPillMetrics {
    float todoNewW = 0.f;
    float todoFooterW = 0.f;
    float inboxMarkAllW = 0.f;
    float inboxFooterW = 0.f;
    float clipboardPauseW = 0.f;
    float clipboardClearW = 0.f;
    float aiApproveW = 0.f;
    float aiRejectW = 0.f;
    float aiFocusW = 0.f;
    float imFocusW = 0.f;
    float imReadW = 0.f;
};

struct ActivityLayout {
    using ActivityPillMetrics = island::ActivityPillMetrics;
    static constexpr float width = 404.f, height = 168.f;
    static float fitScale(float w, float h) { return surface_layout::fit(w, h, width, height); }
    static float fitScale(float w, float h, float cardH) {
        return surface_layout::fit(w, h, width, std::max(apple_hig::kExpandedMinHeightDip, cardH));
    }

    // Apple HIG live-activities.md：非音乐展开卡片动态自适应高度（展开态音乐卡片 100% 保留基线 168px）
    static float expandedHeight(const Activity& card) {
        switch (card.card) {
        case Card::music:
            return height;
        case Card::timer:
            return apple_hig::adaptiveExpandedHeight(3, true, true, true);
        case Card::notice:
            return 92.f;
        case Card::aiSession:
            return apple_hig::adaptiveExpandedHeight(std::min<size_t>(card.aiSessionRows.size(), 3u), true,
                                                     !card.aiSessionQuotaBadge.empty());
        case Card::im:
            return apple_hig::adaptiveExpandedHeight(std::min<size_t>(card.imRows.size(), 3u), true, false);
        case Card::todo:
            return apple_hig::adaptiveExpandedHeight(std::min<size_t>(card.todoRows.size(), 3u), false, false);
        case Card::inbox:
            return apple_hig::adaptiveExpandedHeight(std::min<size_t>(card.inboxRows.size(), 3u), true, false);
        case Card::shelf:
            return apple_hig::adaptiveExpandedHeight(
                card.shelfRows.empty() ? 0u : (card.shelfRows.size() <= 2u ? 1u : 2u), true, false);
        case Card::clipboard:
            return apple_hig::adaptiveExpandedHeight(
                std::min<size_t>(card.clipboardRows.size(), static_cast<size_t>(clipboardVisibleRows)), false, true);
        case Card::quota:
            return apple_hig::adaptiveExpandedHeight(
                card.quotaRows.empty() ? 0u : (card.quotaRows.size() <= 2u ? 2u : 3u), true, false);
        case Card::extension: {
            const size_t items = card.blocks.empty() ? (card.detail.empty() && card.value.empty() ? 0u : 1u)
                                                     : std::min<size_t>(card.blocks.size(), 3u);
            const bool hasProgress = card.displayProgress >= 0.f || card.displayIndeterminate;
            return apple_hig::adaptiveExpandedHeight(items, !card.buttons.empty(), hasProgress);
        }
        case Card::clock:
        default:
            return apple_hig::kExpandedDefaultHeightDip;
        }
    }

    // Apple HIG 交互克制：展开卡片底部优先 1~2 个核心直达按钮，避免误触
    static std::array<Box, 2> coreTwoButtons(float w, float h) {
        const auto left = surface_layout::action(w, 2, 0);
        const auto right = surface_layout::action(w, 2, 1);
        const float y = std::max(64.f, h - 46.f);
        return {{{left.start, y, left.length, 32.f}, {right.start, y, right.length, 32.f}}};
    }

    static float measurePillWidth(std::wstring_view label, float fontSizeDip, float padX = 10.f, float minWidth = 36.f,
                                  float maxWidth = 140.f) noexcept {
        if (label.empty()) return minWidth;
        float textW = 0.f;
        for (wchar_t ch : label) {
            const uint32_t cp = static_cast<uint32_t>(ch);
            if (cp >= 0x2E80u) {
                textW += fontSizeDip * 1.02f;
            } else if (ch == L' ' || ch == L'.' || ch == L',' || ch == L':' || ch == L'!' || ch == L'|' || ch == L'/' ||
                       ch == L'i' || ch == L'l' || ch == L'I' || ch == L'1') {
                textW += fontSizeDip * 0.36f;
            } else if (ch >= L'A' && ch <= L'Z') {
                textW += fontSizeDip * 0.68f;
            } else {
                textW += fontSizeDip * 0.56f;
            }
        }
        return std::clamp(std::ceil(textW + padX * 2.f), minWidth, maxWidth);
    }

    static Control hit(const Activity& card, float w, float h, float x, float y,
                       const ActivityPillMetrics& pills = {}) {
        for (unsigned index = 0; index < card.buttons.size(); ++index) {
            if (extensionButtonBox(w, h, index, static_cast<unsigned>(card.buttons.size())).contains(x, y))
                return card.buttons[index].enabled ? extensionButtonControl(index) : Control::none;
        }
        return hit(card.card, w, h, x, y, !card.primary.empty(), pills);
    }
    static Box closeBox(float w) { return {w - 40.f, 12.f, 22.f, 22.f}; }
    static Box todoNewBox(float w, const ActivityPillMetrics& pills = {}) {
        const float pw = std::clamp(pills.todoNewW > 0.f ? pills.todoNewW : 52.f, 52.f, 96.f);
        return {w - 46.f - pw, 12.f, pw, 22.f};
    }
    static Box todoFooterBox(float w, float h, const ActivityPillMetrics& pills = {}) {
        const float fw = std::clamp(pills.todoFooterW > 0.f ? pills.todoFooterW : 80.f, 80.f, 132.f);
        return {w - 18.f - fw, h - 28.f, fw, 20.f};
    }
    static Box closeHitBox(float w, const ActivityPillMetrics& pills = {}) {
        return inflateHitBoxClamped(closeBox(w), todoNewBox(w, pills));
    }
    static Box todoNewHitBox(float w, const ActivityPillMetrics& pills = {}) {
        return inflateHitBoxClamped(todoNewBox(w, pills), closeBox(w));
    }
    static Box todoFooterHitBox(float w, float h, const ActivityPillMetrics& pills = {}) {
        return inflateHitBox(todoFooterBox(w, h, pills));
    }
    static Box todoViewport(float w, float h) {
        return {18.f, 40.f, std::max(80.f, w - 36.f), std::max(64.f, h - 72.f)};
    }
    static Box inboxMarkAllBox(float w, const ActivityPillMetrics& pills = {}) {
        const float pw = std::clamp(pills.inboxMarkAllW > 0.f ? pills.inboxMarkAllW : 68.f, 68.f, 118.f);
        return {w - 46.f - pw, 12.f, pw, 22.f};
    }
    static Box inboxMarkAllHitBox(float w, const ActivityPillMetrics& pills = {}) {
        return inflateHitBoxClamped(inboxMarkAllBox(w, pills), closeBox(w));
    }
    static Box inboxFooterBox(float w, float h, const ActivityPillMetrics& pills = {}) {
        const float fw = std::clamp(pills.inboxFooterW > 0.f ? pills.inboxFooterW : 98.f, 98.f, 140.f);
        return {w - 18.f - fw, h - 28.f, fw, 20.f};
    }
    static Box inboxFooterHitBox(float w, float h, const ActivityPillMetrics& pills = {}) {
        return inflateHitBox(inboxFooterBox(w, h, pills));
    }
    static Box inboxRowDismissBox(float w, int visibleRow) {
        return {w - 40.f, 40.f + visibleRow * 32.f + 5.f, 22.f, 22.f};
    }
    static Box inboxRowDismissHitBox(float w, int visibleRow) {
        return inflateHitBox(inboxRowDismissBox(w, visibleRow));
    }
    enum class AiSessionRowAction { none, ack, approve, reject, focus, dismiss };
    struct AiSessionRowGeometry {
        Box rowBox{};
        Box approveBox{};
        Box rejectBox{};
        Box focusBox{};
        Box dismissBox{};
        Box approveHitBox{};
        Box rejectHitBox{};
        Box focusHitBox{};
        Box dismissHitBox{};
        float textMaxWidth = 160.f;

        AiSessionRowAction hitTest(float x, float y) const {
            if (!rowBox.contains(x, y)) return AiSessionRowAction::none;
            if (approveHitBox.width > 0.f && approveHitBox.contains(x, y)) return AiSessionRowAction::approve;
            if (rejectHitBox.width > 0.f && rejectHitBox.contains(x, y)) return AiSessionRowAction::reject;
            if (focusHitBox.width > 0.f && focusHitBox.contains(x, y)) return AiSessionRowAction::focus;
            if (dismissHitBox.width > 0.f && dismissHitBox.contains(x, y)) return AiSessionRowAction::dismiss;
            return AiSessionRowAction::ack;
        }
    };
    static Box aiSessionRowDismissBox(float w, int visibleRow) {
        return {w - 40.f, 38.f + visibleRow * 32.f + 5.f, 22.f, 22.f};
    }
    static AiSessionRowGeometry aiSessionRowGeometry(float w, int visibleRow, bool awaitingApproval, bool canFocus,
                                                     const ActivityPillMetrics& pills = {}) {
        AiSessionRowGeometry g{};
        const float ry = 38.f + static_cast<float>(visibleRow) * 32.f;
        g.rowBox = {18.f, ry, std::max(80.f, w - 36.f), 29.f};
        const float btnY = ry + 4.5f;
        const float btnH = 20.f;
        float cursorRight = w - 22.f;

        const float focusW = std::clamp(pills.aiFocusW > 0.f ? pills.aiFocusW : 36.f, 36.f, 56.f);
        const float rejectW = std::clamp(pills.aiRejectW > 0.f ? pills.aiRejectW : 36.f, 36.f, 60.f);
        const float approveW = std::clamp(pills.aiApproveW > 0.f ? pills.aiApproveW : 36.f, 36.f, 68.f);

        if (!awaitingApproval) {
            g.dismissBox = {cursorRight - 20.f, btnY, 20.f, btnH};
            cursorRight = g.dismissBox.left - 4.f;
        }
        if (canFocus) {
            g.focusBox = {cursorRight - focusW, btnY, focusW, btnH};
            cursorRight = g.focusBox.left - 4.f;
        }
        if (awaitingApproval) {
            g.rejectBox = {cursorRight - rejectW, btnY, rejectW, btnH};
            cursorRight = g.rejectBox.left - 4.f;
            g.approveBox = {cursorRight - approveW, btnY, approveW, btnH};
            cursorRight = g.approveBox.left - 6.f;
        } else {
            cursorRight -= 4.f;
        }
        const std::array<Box, 3> approveSibs{g.rejectBox, g.focusBox, g.dismissBox};
        const std::array<Box, 3> rejectSibs{g.approveBox, g.focusBox, g.dismissBox};
        const std::array<Box, 3> focusSibs{g.approveBox, g.rejectBox, g.dismissBox};
        const std::array<Box, 3> dismissSibs{g.approveBox, g.rejectBox, g.focusBox};
        g.approveHitBox = inflateHitBoxClamped(g.approveBox, std::span<const Box>{approveSibs});
        g.rejectHitBox = inflateHitBoxClamped(g.rejectBox, std::span<const Box>{rejectSibs});
        g.focusHitBox = inflateHitBoxClamped(g.focusBox, std::span<const Box>{focusSibs});
        g.dismissHitBox = inflateHitBoxClamped(g.dismissBox, std::span<const Box>{dismissSibs});
        g.textMaxWidth = std::max(44.f, cursorRight - 40.f);
        return g;
    }
    enum class ImRowAction { none, focus, markRead };
    struct ImRowGeometry {
        Box rowBox{};
        Box focusBox{};
        Box readBox{};
        Box focusHitBox{};
        Box readHitBox{};
        float textMaxWidth = 160.f;

        ImRowAction hitTest(float x, float y) const {
            if (!rowBox.contains(x, y)) return ImRowAction::none;
            if (readHitBox.width > 0.f && readHitBox.contains(x, y)) return ImRowAction::markRead;
            if (focusHitBox.width > 0.f && focusHitBox.contains(x, y)) return ImRowAction::focus;
            return ImRowAction::focus;
        }
    };
    static ImRowGeometry imRowGeometry(float w, int visibleRow, bool hasUnread, const ActivityPillMetrics& pills = {}) {
        ImRowGeometry g{};
        const float ry = 38.f + static_cast<float>(visibleRow) * 32.f;
        g.rowBox = {18.f, ry, std::max(80.f, w - 36.f), 29.f};
        const float btnY = ry + 4.5f;
        const float btnH = 20.f;
        float cursorRight = w - 22.f;

        const float readW = std::clamp(pills.imReadW > 0.f ? pills.imReadW : 36.f, 36.f, 56.f);
        const float focusW = std::clamp(pills.imFocusW > 0.f ? pills.imFocusW : 36.f, 36.f, 56.f);

        if (hasUnread) {
            g.readBox = {cursorRight - readW, btnY, readW, btnH};
            cursorRight = g.readBox.left - 4.f;
        }
        g.focusBox = {cursorRight - focusW, btnY, focusW, btnH};
        cursorRight = g.focusBox.left - 6.f;
        g.focusHitBox = inflateHitBoxClamped(g.focusBox, g.readBox);
        g.readHitBox = inflateHitBoxClamped(g.readBox, g.focusBox);
        g.textMaxWidth = std::max(44.f, cursorRight - 40.f);
        return g;
    }
    static Box clipboardClearBox(float w, const ActivityPillMetrics& pills = {}) {
        const float cw = std::clamp(pills.clipboardClearW > 0.f ? pills.clipboardClearW : 48.f, 48.f, 76.f);
        return {w - 46.f - cw, 12.f, cw, 22.f};
    }
    static Box clipboardPauseBox(float w, const ActivityPillMetrics& pills = {}) {
        const Box clr = clipboardClearBox(w, pills);
        const float pw = std::clamp(pills.clipboardPauseW > 0.f ? pills.clipboardPauseW : 48.f, 48.f, 84.f);
        return {clr.left - 4.f - pw, 12.f, pw, 22.f};
    }
    static Box clipboardClearHitBox(float w, const ActivityPillMetrics& pills = {}) {
        const std::array<Box, 2> siblings{clipboardPauseBox(w, pills), closeBox(w)};
        return inflateHitBoxClamped(clipboardClearBox(w, pills), std::span<const Box>{siblings});
    }
    static Box clipboardPauseHitBox(float w, const ActivityPillMetrics& pills = {}) {
        return inflateHitBoxClamped(clipboardPauseBox(w, pills), clipboardClearBox(w, pills));
    }
    static Box clipboardSearchBox(float w) { return {18.f, 38.f, std::max(80.f, w - 36.f), 26.f}; }
    static constexpr float clipboardListTop = 68.f;
    static constexpr float clipboardRowHeight = 30.f;
    static constexpr int clipboardVisibleRows = 3;
    static Box clipboardPinBox(float w, int row) {
        return {w - 64.f, clipboardListTop + row * clipboardRowHeight + 4.f, 22.f, 22.f};
    }
    static Box clipboardDeleteBox(float w, int row) {
        return {w - 38.f, clipboardListTop + row * clipboardRowHeight + 4.f, 20.f, 22.f};
    }
    static Box clampClipboardRowHitBox(Box hit) {
        const float maxBottom =
            apple_hig::adaptiveExpandedHeight(static_cast<size_t>(clipboardVisibleRows), false, true);
        if (hit.top + hit.height > maxBottom) {
            hit.top = std::max(0.f, maxBottom - hit.height);
        }
        return hit;
    }
    static Box clipboardPinHitBox(float w, int row) {
        return clampClipboardRowHitBox(inflateHitBoxClamped(clipboardPinBox(w, row), clipboardDeleteBox(w, row)));
    }
    static Box clipboardDeleteHitBox(float w, int row) {
        return clampClipboardRowHitBox(inflateHitBoxClamped(clipboardDeleteBox(w, row), clipboardPinBox(w, row)));
    }

    static std::array<std::pair<Control, Box>, 3> timerButtons(float w, float h) {
        constexpr float x0 = surface_layout::cardInset;
        float avail = w - 2 * x0;
        constexpr float gap = surface_layout::actionGap;
        float primaryW = std::max(64.f, std::round((avail - gap * 2.f) * 0.44f));
        float sideW = std::max(44.f, std::floor((avail - primaryW - gap * 2.f) * 0.5f));
        float y = std::max(96.f, h - 16.f - 34.f);
        float thirdX = x0 + primaryW + gap + sideW + gap;
        return {{{Control::primary, {x0, y, primaryW, 34.f}},
                 {Control::auxiliary, {x0 + primaryW + gap, y, sideW, 34.f}},
                 {Control::settings, {thirdX, y, w - x0 - thirdX, 34.f}}}};
    }

    static std::array<Box, 2> quotaButtons(float w, float h) {
        const auto left = surface_layout::action(w, 2, 0);
        const auto right = surface_layout::action(w, 2, 1);
        return {{{left.start, h - 48.f, left.length, 34.f}, {right.start, h - 48.f, right.length, 34.f}}};
    }

    static std::array<std::pair<Control, Box>, 3> residentButtons(float w, float h) {
        auto button = [=](unsigned i) {
            auto track = surface_layout::action(w, 3, i);
            return Box{track.start, h - 48.f, track.length, 34.f};
        };
        return {{{Control::residentFocus, button(0)},
                 {Control::residentTodo, button(1)},
                 {Control::residentCenter, button(2)}}};
    }

    static std::array<std::pair<Control, Box>, 2> shelfButtons(float w, float h) {
        const auto btns = coreTwoButtons(w, h);
        return {{{Control::shelfDragAll, btns[0]}, {Control::shelfClear, btns[1]}}};
    }

    static Box shelfChipBox(float w, float h, unsigned index, unsigned count) {
        if (count == 0 || index >= count || index >= 4) return {};
        const unsigned cols = (count == 1) ? 1u : 2u;
        const float padX = 18.f, gapX = 8.f, gapY = 8.f, topY = 40.f;
        const float chipW = (w - padX * 2.f - gapX * static_cast<float>(cols - 1u)) / static_cast<float>(cols);
        const float availH = std::max(34.f, (h - 54.f) - topY);
        const unsigned rows = (count + cols - 1u) / cols;
        const float chipH = (availH - gapY * static_cast<float>(rows - 1u)) / static_cast<float>(rows);
        const unsigned col = index % cols;
        const unsigned row = index / cols;
        return {padX + static_cast<float>(col) * (chipW + gapX), topY + static_cast<float>(row) * (chipH + gapY), chipW,
                chipH};
    }

    static Box shelfChipRemoveBox(const Box& chip) {
        if (chip.width < 36.f || chip.height < 18.f) return {};
        return {chip.left + chip.width - 24.f, chip.top + (chip.height - 18.f) * 0.5f, 18.f, 18.f};
    }
    static Box shelfChipRemoveHitBox(const Box& chip) { return inflateHitBox(shelfChipRemoveBox(chip)); }

    static Control hit(Card card, float w, float h, float xpos, float ypos, bool interactive,
                       const ActivityPillMetrics& pills = {}) {
        if (closeHitBox(w, pills).contains(xpos, ypos)) return Control::close;
        if (card == Card::timer) {
            if (interactive) {
                for (const auto& [ctrl, box] : timerButtons(w, h)) {
                    if (box.contains(xpos, ypos)) return ctrl;
                }
            }
            return Control::surface;
        }
        if (card == Card::todo) {
            if (todoNewHitBox(w, pills).contains(xpos, ypos)) return Control::todoNew;
            if (todoFooterHitBox(w, h, pills).contains(xpos, ypos)) return Control::todoManage;
            return Control::surface;
        }
        if (card == Card::inbox) {
            if (inboxMarkAllHitBox(w, pills).contains(xpos, ypos)) return Control::inboxMarkAllRead;
            if (inboxFooterHitBox(w, h, pills).contains(xpos, ypos)) return Control::inboxSettings;
            return Control::surface;
        }
        if (card == Card::clock) {
            for (const auto& [ctrl, box] : residentButtons(w, h)) {
                if (box.contains(xpos, ypos)) return ctrl;
            }
            return Control::surface;
        }
        if (card == Card::quota) {
            if (closeHitBox(w, pills).contains(xpos, ypos)) return Control::close;
            auto btns = quotaButtons(w, h);
            if (btns[0].contains(xpos, ypos)) return Control::primary;
            if (btns[1].contains(xpos, ypos)) return Control::auxiliary;
            return Control::surface;
        }
        if (card == Card::aiSession || card == Card::im) {
            if (closeHitBox(w, pills).contains(xpos, ypos)) return Control::close;
            const auto btns = coreTwoButtons(w, h);
            if (btns[0].contains(xpos, ypos)) return Control::primary;
            if (btns[1].contains(xpos, ypos)) return Control::auxiliary;
            return Control::surface;
        }
        if (card == Card::clipboard) {
            if (clipboardPauseHitBox(w, pills).contains(xpos, ypos)) return Control::clipboardPause;
            if (clipboardClearHitBox(w, pills).contains(xpos, ypos)) return Control::clipboardClear;
            if (clipboardSearchBox(w).contains(xpos, ypos)) return Control::clipboardSearch;
            return Control::surface;
        }
        if (card == Card::shelf) {
            for (const auto& [ctrl, box] : shelfButtons(w, h)) {
                if (box.contains(xpos, ypos)) return ctrl;
            }
            return Control::surface;
        }
        return Control::surface;
    }
};

struct Button {
    Control control;
    float center, size;
};

struct MusicLayout {
    static constexpr float row = 128, railLeft = 63, railY = 84;
    float railWidth;
    std::array<Button, 5> buttons;

    MusicLayout(float width, float scale) : railWidth(width - railLeft * 2) {
        auto snap = [scale](float value) { return std::nearbyint(value * scale) / scale; };
        float like = snap(45), play = snap(width / 2), audio = snap(width - 45);
        buttons = {Button{Control::like, like, 38},
                   {Control::previous, snap((like + play) / 2), 38},
                   {Control::play, play, 52},
                   {Control::next, snap((play + audio) / 2), 38},
                   {Control::audio, audio, 38}};
    }

    static Box sessionBox(float width) { return {width - 122.f, 20.f, 70.f, 20.f}; }
    static Box sessionHitBox(float width) { return inflateHitBox(sessionBox(width)); }

    Control hit(float xpos, float ypos) const {
        if (sessionHitBox(railWidth + railLeft * 2.f).contains(xpos, ypos)) return Control::sessionSwitch;
        if (std::abs(ypos - railY) < 14 && xpos >= railLeft - 4 && xpos < railLeft + railWidth + 4)
            return Control::seek;
        for (const auto& button : buttons) {
            if (std::abs(xpos - button.center) < button.size / 2 && std::abs(ypos - row) < button.size / 2)
                return button.control;
        }
        return Control::surface;
    }
};

struct Spring {
    double position, velocity = 0;
    double target = position, age = 0, origin = position;
    std::optional<std::array<double, 4>> trajectory{};
    bool step(double destination, double seconds, bool opening, const Motion& motion) {
        if (target != destination || trajectory != motion.curve) {
            origin = position;
            trajectory = motion.curve;
            target = destination;
            age = 0;
        }
        if (position == target && velocity == 0) return false;
        age += seconds;
        if (trajectory) {
            const double rawDur = (opening ? motion.duration : motion.collapse);
            const double duration = apple_hig::clampAnimationDurationMs(rawDur) / 1000.0;
            if (age >= duration) {
                position = target;
                velocity = 0;
                return false;
            }
            auto [firstX, firstY, secondX, secondY] = *trajectory;
            auto cubic = [](double first, double second, double time) {
                double back = 1 - time;
                return time * (3 * back * back * first + time * (3 * back * second + time));
            };
            double low = 0, high = 1;
            for (int index = 0; index < 28; ++index) {
                auto mid = (low + high) / 2;
                if (cubic(firstX, secondX, mid) < age / duration)
                    low = mid;
                else
                    high = mid;
            }
            auto next = std::lerp(origin, target, cubic(firstY, secondY, (low + high) / 2));
            velocity = seconds > 0 ? (next - position) / seconds : 0;
            position = next;
            return true;
        }
        const double frequency = std::sqrt(motion.stiffness / motion.mass) * 360.0 /
                                 apple_hig::clampAnimationDurationMs(opening ? motion.duration : motion.collapse);
        const double ratio = std::max(1., motion.damping / (2 * std::sqrt(motion.stiffness * motion.mass)));
        const double factor = ratio + std::sqrt(ratio * ratio - 1);
        if (age >= std::min(12.0 * factor / frequency, apple_hig::kMaxAnimationDurationSec)) {
            position = target;
            velocity = 0;
            return false;
        }
        double offset = position - target;
        if (factor > 1.00001) {
            double slow = frequency / factor, fast = frequency * factor;
            double first = (velocity + fast * offset) / (fast - slow);
            double second = (offset - first) * std::exp(-fast * seconds);
            first *= std::exp(-slow * seconds);
            position = target + first + second;
            velocity = -slow * first - fast * second;
            return true;
        }
        double linear = velocity + frequency * offset;
        double decay = std::exp(-frequency * seconds);
        position = target + (offset + linear * seconds) * decay;
        velocity = (velocity - frequency * linear * seconds) * decay;
        return true;
    }
};
} // namespace island
