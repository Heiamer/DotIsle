#pragma once

#include "music.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::accessibility {

inline constexpr float kDefaultCanvasWidthDip = 840.f;
inline constexpr float kDefaultTopOffsetDip = 14.f;
inline constexpr float kSatelliteGapDip = 8.f;
inline constexpr float kSatelliteRadiusDip = 21.f;
inline constexpr float kExpandedHeightThresholdDip = 154.f;
inline constexpr float kHiddenStripWidthDip = 72.f;
inline constexpr float kHiddenStripHeightDip = 13.f;

struct RectD {
    double left = 0.0;
    double top = 0.0;
    double width = 0.0;
    double height = 0.0;

    bool empty() const noexcept {
        return width <= 0.0 || height <= 0.0;
    }

    bool contains(double x, double y) const noexcept {
        return !empty() && x >= left && x < left + width && y >= top && y < top + height;
    }

    bool operator==(const RectD&) const = default;
};

enum class ControlType : uint8_t {
    Pane = 0,
    Button = 1,
    ListItem = 2,
    Slider = 3,
    Text = 4,
    ProgressBar = 5,
    Window = 6,
    Dialog = 7,
    Document = 8,
    Edit = 9,
};

enum class LiveSetting : uint8_t {
    Off = 0,
    Polite = 1,
    Assertive = 2,
};

enum class NodeActionKind : uint8_t {
    None = 0,
    Control = 1,
    ExpandIsland = 2,
    CollapseIsland = 3,
    NoticeActivate = 4,
    NoticeDismiss = 5,
    TodoComplete = 6,
    ShelfClear = 7,
    AiSessionFocus = 8,
    ApiDisplayOpen = 9,
    ShelfRemove = 10,
    ShelfOpen = 11,
    StripTileActivate = 12,
    SeekStep = 13,
    SurfacePrimary = 14,
    SurfaceSecondary = 15,
    SurfaceDismiss = 16,
    WidgetAction = 17,
    AcceptConsent = 18,
    CancelConsent = 19,
    DismissSurface = 20,
    OpenContextMenu = 21,
    Workbench = 22,
};

struct SemanticNode {
    int32_t runtimeId = 0;
    std::wstring automationId;
    std::wstring name;
    std::wstring helpText;
    std::wstring valueText;
    ControlType controlType = ControlType::Button;
    LiveSetting liveSetting = LiveSetting::Off;
    RectD bounds{};
    double rangeValue = 0.0;
    double rangeMin = 0.0;
    double rangeMax = 100.0;
    NodeActionKind actionKind = NodeActionKind::None;
    Control control = Control::none;
    int32_t actionIndex = -1;
    std::wstring actionParam;
    double actionRevision = 0.0;
    bool rangeValueAction = false;
    bool enabled = true;
    bool offscreen = false;
    bool focusable = true;
    bool invokable = true;

    bool isNavigable() const noexcept {
        return enabled && focusable && !offscreen;
    }

    bool operator==(const SemanticNode&) const = default;
};

struct SemanticTree {
    SemanticNode root{};
    std::vector<SemanticNode> nodes;

    const SemanticNode* findByAutomationId(std::wstring_view id) const noexcept {
        if (id.empty()) return nullptr;
        for (const auto& node : nodes) {
            if (node.automationId == id) return &node;
        }
        return nullptr;
    }

    const SemanticNode* findByRuntimeId(int32_t runtimeId) const noexcept {
        if (runtimeId <= 0) return nullptr;
        for (const auto& node : nodes) {
            if (node.runtimeId == runtimeId) return &node;
        }
        return nullptr;
    }

    std::optional<std::size_t> indexOfAutomationId(std::wstring_view id) const noexcept {
        if (id.empty()) return std::nullopt;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].automationId == id) return i;
        }
        return std::nullopt;
    }

    const SemanticNode* hitTestScreenPoint(double x, double y) const noexcept {
        for (const auto& node : nodes) {
            if (!node.offscreen && node.bounds.contains(x, y)) {
                return &node;
            }
        }
        return nullptr;
    }

    bool structureEquals(const SemanticTree& other) const noexcept {
        if (nodes.size() != other.nodes.size()) return false;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].automationId != other.nodes[i].automationId ||
                nodes[i].runtimeId != other.nodes[i].runtimeId ||
                nodes[i].controlType != other.nodes[i].controlType ||
                nodes[i].enabled != other.nodes[i].enabled) {
                return false;
            }
        }
        return true;
    }

    bool operator==(const SemanticTree&) const = default;
};

struct IslandAccessibilitySnapshot {
    std::shared_ptr<const Activity> activity;
    std::shared_ptr<const Playback> live;
    unsigned tier = 0;
    bool visible = true;
    bool hiddenStrip = false;
    bool hiddenMini = false;
    bool dual = false;
    bool hasMedia = false;
    bool playing = false;
    bool liked = false;
    bool muted = false;
    bool likeAllowed = true;
    bool seekAllowed = true;
    int todoScroll = 0;
    float progress = 0.f;
    float shelfScrollX = 0.f;
    bool inlineStrip = false;
    std::vector<persistent::StripTile> stripTiles;
    bool workbenchOpen = false, workbenchPinned = false, workbenchPending = false;
    std::wstring workbenchDraft, workbenchMessage;
    std::wstring workbenchActionMessage;
    bool workbenchPreviewed = false;
    Box workbenchEntry{}, workbenchPanel{};
    WorkbenchView workbenchView{};
    WorkbenchPage workbenchPreviousPage = WorkbenchPage::home;
    float workbenchPageMix = 1.f;
    float canvasWidthDip = kDefaultCanvasWidthDip;
    float topOffsetDip = kDefaultTopOffsetDip;
    float frameWidthDip = 250.f;
    float frameHeightDip = 42.f;
    float framePosYDip = kDefaultTopOffsetDip;
    float dpiScale = 1.f;
    double windowScreenLeft = 0.0;
    double windowScreenTop = 0.0;
};

inline constexpr float kMinTargetDip = 24.f;

/// 居中外扩交互热区至至少 minDip×minDip（默认 24×24 DIP），不改变视觉绘制坐标。
inline constexpr Box enforceMinTargetSize(const Box& b, float minDip = kMinTargetDip) noexcept {
    const float w = b.width < minDip ? minDip : b.width;
    const float h = b.height < minDip ? minDip : b.height;
    const float cx = b.left + b.width * 0.5f;
    const float cy = b.top + b.height * 0.5f;
    return {cx - w * 0.5f, cy - h * 0.5f, w, h};
}

/// 居中外扩屏幕坐标热区至至少 minDip×dpiScale 物理像素。
inline RectD enforceMinScreenTarget(const RectD& r, double dpiScale, double minDip = 24.0) noexcept {
    const double scale = std::max(0.25, dpiScale);
    const double minPx = minDip * scale;
    const double w = std::max(r.width, minPx);
    const double h = std::max(r.height, minPx);
    const double cx = r.left + r.width * 0.5;
    const double cy = r.top + r.height * 0.5;
    return {cx - w * 0.5, cy - h * 0.5, w, h};
}

namespace detail {

inline int32_t stableRuntimeId(std::wstring_view automationId) noexcept {
    // FNV-1a 32-bit mapped to positive non-zero int32_t [2, 0x7fffffff] (1 reserved for root).
    uint32_t hash = 2166136261u;
    for (wchar_t ch : automationId) {
        const uint32_t v = static_cast<uint32_t>(ch);
        hash ^= (v & 0xFFu);
        hash *= 16777619u;
        hash ^= ((v >> 8u) & 0xFFu);
        hash *= 16777619u;
    }
    const int32_t id = static_cast<int32_t>(hash & 0x7FFFFFFFu);
    return id < 2 ? (id + 2) : id;
}

inline RectD toScreenRectFromCanvas(const IslandAccessibilitySnapshot& snap,
                                    double canvasLeftDip,
                                    double canvasTopDip,
                                    double widthDip,
                                    double heightDip) noexcept {
    const double scale = std::max(0.25, static_cast<double>(snap.dpiScale));
    return {
        snap.windowScreenLeft + canvasLeftDip * scale,
        snap.windowScreenTop + canvasTopDip * scale,
        std::max(0.0, widthDip * scale),
        std::max(0.0, heightDip * scale),
    };
}

inline RectD toScreenRectFromFrame(const IslandAccessibilitySnapshot& snap,
                                   const Box& localBox) noexcept {
    const double frameLeftDip = (static_cast<double>(snap.canvasWidthDip) - static_cast<double>(snap.frameWidthDip)) * 0.5;
    return toScreenRectFromCanvas(
        snap,
        frameLeftDip + static_cast<double>(localBox.left),
        static_cast<double>(snap.topOffsetDip) + static_cast<double>(localBox.top),
        static_cast<double>(localBox.width),
        static_cast<double>(localBox.height));
}

inline RectD toScreenRectFromActivityCard(const IslandAccessibilitySnapshot& snap,
                                          const Box& cardBox,
                                          Card cardType = Card::clock) noexcept {
    const float cardW = ActivityLayout::widthFor(cardType);
    const float cardH = ActivityLayout::heightFor(cardType);
    const float fit = std::max(0.01f, ActivityLayout::fitScale(snap.frameWidthDip, snap.frameHeightDip, cardType));
    const double frameLeftDip = (static_cast<double>(snap.canvasWidthDip) - static_cast<double>(snap.frameWidthDip)) * 0.5;
    const double centerX = frameLeftDip + static_cast<double>(snap.frameWidthDip) * 0.5;
    const double centerY = static_cast<double>(snap.framePosYDip) + static_cast<double>(snap.frameHeightDip) * 0.5;
    const double leftDip = centerX + (static_cast<double>(cardBox.left) - static_cast<double>(cardW) * 0.5) * static_cast<double>(fit);
    const double topDip = centerY + (static_cast<double>(cardBox.top) - static_cast<double>(cardH) * 0.5) * static_cast<double>(fit);
    return toScreenRectFromCanvas(
        snap,
        leftDip,
        topDip,
        static_cast<double>(cardBox.width) * static_cast<double>(fit),
        static_cast<double>(cardBox.height) * static_cast<double>(fit));
}

inline bool isOtpNotice(const Activity& card) noexcept {
    if (card.card != Card::notice || card.device != DeviceKind::none) return false;
    if (card.value.size() < 4 || card.value.size() > 8) return false;
    return std::ranges::all_of(card.value, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

inline std::wstring cardSummaryText(const IslandAccessibilitySnapshot& snap) {
    if (!snap.activity) return L"点屿灵动岛";
    const auto& card = *snap.activity;
    if (card.card == Card::music) {
        if (snap.live && !snap.live->title.empty()) {
            if (!snap.live->artist.empty()) {
                return snap.live->title + L" - " + snap.live->artist;
            }
            return snap.live->title;
        }
        if (!card.title.empty()) return card.title;
        return L"音乐播放";
    }
    if (!card.title.empty()) {
        if (!card.value.empty() && card.card == Card::timer) {
            return card.title + L" " + card.value;
        }
        return card.title;
    }
    switch (card.card) {
    case Card::timer: return L"计时器";
    case Card::todo: return L"待办事项";
    case Card::clock: return L"常驻面板";
    case Card::notice: return L"系统通知";
    case Card::quota: return L"AI 配额";
    case Card::calendar: return L"日程提醒";
    case Card::extension: return L"扩展卡片";
    case Card::music: return L"音乐播放";
    }
    return L"点屿灵动岛";
}

inline std::wstring actionLabelForCommand(std::wstring_view cmd, std::wstring_view fallback) {
    if (cmd == L"pause" || cmd == L"timerPause") return L"暂停";
    if (cmd == L"resume" || cmd == L"timerResume" || cmd == L"start") return L"继续";
    if (cmd == L"reset" || cmd == L"timerReset") return L"重置";
    if (cmd == L"delete" || cmd == L"timerDelete") return L"结束计时";
    if (cmd == L"quotaNext") return L"切换配额";
    if (cmd == L"quotaRefresh") return L"刷新配额";
    if (cmd == L"calendarOpen" || cmd == L"calendarJoin") return L"打开日程";
    if (cmd == L"calendarNext") return L"下一日程";
    return std::wstring(fallback);
}

inline void appendNode(SemanticTree& tree, SemanticNode node) {
    if (node.runtimeId <= 0) {
        node.runtimeId = stableRuntimeId(node.automationId);
    }
    // Guarantee uniqueness even in the unlikely event of a hash collision.
    for (;;) {
        bool clash = false;
        for (const auto& existing : tree.nodes) {
            if (existing.runtimeId == node.runtimeId) {
                clash = true;
                break;
            }
        }
        if (!clash) break;
        node.runtimeId = (node.runtimeId >= 0x7FFFFFFE) ? 2 : (node.runtimeId + 1);
    }
    tree.nodes.push_back(std::move(node));
}

inline bool isMusicControlEnabled(const IslandAccessibilitySnapshot& snap, Control ctrl) noexcept {
    if (!snap.hasMedia) return true;
    if (ctrl == Control::cycle || ctrl == Control::settings || ctrl == Control::translation) return true;
    if (!snap.live || snap.live->key.empty()) return false;
    if (ctrl == Control::like && !snap.likeAllowed) return false;
    if (ctrl == Control::seek && !snap.seekAllowed) return false;
    return true;
}

inline void buildMusicExpandedNodes(SemanticTree& tree, const IslandAccessibilitySnapshot& snap, const Activity& card) {
    const float scale = std::max(0.25f, snap.dpiScale);
    const MusicCardMode mode = parseMusicCardMode(card.musicCardMode);
    const MusicLayout layout(snap.frameWidthDip, scale, mode);

    auto makeMusicButton = [&](std::wstring id, std::wstring name, Control ctrl, const Box& box, bool enabled) {
        SemanticNode node;
        node.automationId = std::move(id);
        node.name = std::move(name);
        node.controlType = ControlType::Button;
        node.bounds = toScreenRectFromFrame(snap, box);
        node.actionKind = NodeActionKind::Control;
        node.control = ctrl;
        node.enabled = enabled;
        node.focusable = enabled;
        node.invokable = true;
        appendNode(tree, std::move(node));
    };

    if (card.panel) {
        const auto& panel = *card.panel;
        auto addPanelButton = [&](unsigned boxIndex, std::wstring id, std::wstring name, Control ctrl) {
            if (boxIndex >= panel.boxes.size()) return;
            const Box& b = panel.boxes[boxIndex];
            if (b.width <= 0.f || b.height <= 0.f) return;
            if (ctrl == Control::translation && !card.translationButton) return;
            makeMusicButton(std::move(id), std::move(name), ctrl, enforceMinTargetSize(b), isMusicControlEnabled(snap, ctrl));
        };
        addPanelButton(41, L"dotisle.media.like", snap.liked ? L"取消收藏" : L"收藏歌曲", Control::like);
        addPanelButton(35, L"dotisle.media.previous", L"上一曲", Control::previous);
        addPanelButton(36, L"dotisle.media.play", snap.playing ? L"暂停播放" : L"开始播放", Control::play);
        addPanelButton(37, L"dotisle.media.next", L"下一曲", Control::next);
        addPanelButton(48, L"dotisle.media.audio", snap.muted ? L"取消静音" : L"音量与静音", Control::audio);
        addPanelButton(38, L"dotisle.media.translation", L"切换歌词翻译", Control::translation);
        addPanelButton(39, L"dotisle.action.settings", L"打开设置", Control::settings);
        if (6 < panel.boxes.size() && panel.boxes[6].width > 0.f && panel.boxes[6].height > 0.f) {
            const int pct = static_cast<int>(std::lround(std::clamp(snap.progress, 0.f, 1.f) * 100.f));
            SemanticNode seek;
            seek.automationId = L"dotisle.media.seek";
            seek.name = L"播放进度";
            seek.valueText = std::to_wstring(pct) + L"%";
            seek.rangeValue = static_cast<double>(pct);
            seek.rangeMin = 0.0;
            seek.rangeMax = 100.0;
            seek.controlType = ControlType::Slider;
            seek.bounds = toScreenRectFromFrame(snap, enforceMinTargetSize(panel.boxes[6]));
            seek.actionKind = NodeActionKind::SeekStep;
            seek.control = Control::seek;
            seek.enabled = isMusicControlEnabled(snap, Control::seek);
            seek.focusable = seek.enabled;
            seek.invokable = seek.enabled;
            appendNode(tree, std::move(seek));
        }
    } else {
        if (layout.hasButtons) {
            for (size_t i = 0; i < layout.buttonCount && i < layout.buttons.size(); ++i) {
                const auto& btn = layout.buttons[i];
                const Box b{
                    btn.center - btn.size * 0.5f,
                    layout.row - btn.size * 0.5f,
                    btn.size,
                    btn.size,
                };
                switch (btn.control) {
                case Control::like:
                    makeMusicButton(L"dotisle.media.like", snap.liked ? L"取消收藏" : L"收藏歌曲",
                                    Control::like, b, isMusicControlEnabled(snap, Control::like));
                    break;
                case Control::previous:
                    makeMusicButton(L"dotisle.media.previous", L"上一曲",
                                    Control::previous, b, isMusicControlEnabled(snap, Control::previous));
                    break;
                case Control::play:
                    makeMusicButton(L"dotisle.media.play", snap.playing ? L"暂停播放" : L"开始播放",
                                    Control::play, b, isMusicControlEnabled(snap, Control::play));
                    break;
                case Control::next:
                    makeMusicButton(L"dotisle.media.next", L"下一曲",
                                    Control::next, b, isMusicControlEnabled(snap, Control::next));
                    break;
                case Control::audio:
                    makeMusicButton(L"dotisle.media.audio", snap.muted ? L"取消静音" : L"音量与静音",
                                    Control::audio, b, isMusicControlEnabled(snap, Control::audio));
                    break;
                default:
                    break;
                }
            }
        }
        // 音乐播放进度条（仅带进度条的模式注册；满足 24 DIP 最小命中高度）
        if (layout.hasRail) {
            const int pct = static_cast<int>(std::lround(std::clamp(snap.progress, 0.f, 1.f) * 100.f));
            const Box railHit{layout.railLeft, layout.railY - 12.f, std::max(24.f, layout.railWidth), 24.f};
            SemanticNode seek;
            seek.automationId = L"dotisle.media.seek";
            seek.name = L"播放进度";
            seek.valueText = std::to_wstring(pct) + L"%";
            seek.rangeValue = static_cast<double>(pct);
            seek.rangeMin = 0.0;
            seek.rangeMax = 100.0;
            seek.controlType = ControlType::Slider;
            seek.bounds = toScreenRectFromFrame(snap, railHit);
            seek.actionKind = NodeActionKind::SeekStep;
            seek.control = Control::seek;
            seek.enabled = isMusicControlEnabled(snap, Control::seek);
            seek.focusable = seek.enabled;
            seek.invokable = seek.enabled;
            appendNode(tree, std::move(seek));
        }
        if (layout.hasModeBar) {
            const std::wstring modeLabel = mode == MusicCardMode::LyricsOnly
                ? L"切换音乐卡片样式（当前：纯歌词）"
                : (mode == MusicCardMode::PlayerOnly ? L"切换音乐卡片样式（当前：纯播放器）"
                                                     : L"切换音乐卡片样式（当前：并列）");
            makeMusicButton(L"dotisle.media.modeSwitch", modeLabel,
                            Control::musicModeSwitch, MusicLayout::modeSwitchBox(snap.frameWidthDip), true);
        }
        if (layout.hasSessionTarget && snap.live && snap.live->sessionCount > 1) {
            makeMusicButton(L"dotisle.media.sessionSwitch", L"切换媒体源",
                            Control::sessionSwitch, MusicLayout::sessionHitBox(snap.frameWidthDip, mode), true);
        }
    }

    // 展开态始终提供收起灵动岛的无障碍入口
    SemanticNode collapse;
    collapse.automationId = L"dotisle.action.collapse";
    collapse.name = L"收起灵动岛";
    collapse.controlType = ControlType::Button;
    collapse.bounds = toScreenRectFromFrame(snap, {0.f, 0.f, snap.frameWidthDip, 36.f});
    collapse.actionKind = NodeActionKind::CollapseIsland;
    collapse.control = Control::surface;
    collapse.enabled = true;
    collapse.focusable = true;
    collapse.invokable = true;
    appendNode(tree, std::move(collapse));
}

inline void buildNoticeNodes(SemanticTree& tree, const IslandAccessibilitySnapshot& snap, const Activity& card) {
    const std::wstring summary = cardSummaryText(snap);
    const bool otp = isOtpNotice(card);

    SemanticNode primary;
    primary.automationId = L"dotisle.notice.activate";
    primary.name = otp ? (L"复制验证码 " + card.value)
                       : (L"查看通知：" + summary);
    primary.helpText = card.detail;
    primary.controlType = ControlType::Button;
    primary.bounds = toScreenRectFromFrame(
        snap,
        {0.f, 0.f, std::max(40.f, snap.frameWidthDip - 54.f), snap.frameHeightDip});
    primary.actionKind = NodeActionKind::NoticeActivate;
    primary.control = Control::surface;
    primary.enabled = true;
    primary.focusable = true;
    primary.invokable = true;
    appendNode(tree, std::move(primary));

    SemanticNode dismiss;
    dismiss.automationId = L"dotisle.notice.dismiss";
    dismiss.name = L"关闭通知";
    dismiss.controlType = ControlType::Button;
    dismiss.bounds = toScreenRectFromFrame(
        snap,
        {std::max(0.f, snap.frameWidthDip - 54.f), 0.f, std::min(54.f, snap.frameWidthDip), snap.frameHeightDip});
    dismiss.actionKind = NodeActionKind::NoticeDismiss;
    dismiss.control = Control::close;
    dismiss.enabled = true;
    dismiss.focusable = true;
    dismiss.invokable = true;
    appendNode(tree, std::move(dismiss));
}

inline void buildActivityExpandedNodes(SemanticTree& tree, const IslandAccessibilitySnapshot& snap, const Activity& card) {
    const float cardW = ActivityLayout::widthFor(card.card);
    const float cardH = ActivityLayout::heightFor(card.card);

    auto addCardButton = [&](std::wstring id, std::wstring name, Control ctrl, const Box& box,
                             NodeActionKind kind = NodeActionKind::Control, bool enabled = true,
                             int32_t actionIdx = -1, std::wstring param = {},
                             ControlType type = ControlType::Button) {
        SemanticNode node;
        node.automationId = std::move(id);
        node.name = std::move(name);
        node.controlType = type;
        node.bounds = toScreenRectFromActivityCard(snap, box, card.card);
        node.actionKind = kind;
        node.control = ctrl;
        node.actionIndex = actionIdx;
        node.actionParam = std::move(param);
        node.enabled = enabled;
        node.focusable = enabled;
        node.invokable = true;
        appendNode(tree, std::move(node));
    };

    if (card.card == Card::extension) {
        if (card.id.starts_with(L"ai_session:")) {
            addCardButton(L"dotisle.extension.aiFocus", L"聚焦 AI 会话：" + cardSummaryText(snap),
                          Control::surface, {18.f, 12.f, cardW - 68.f, 52.f},
                          NodeActionKind::AiSessionFocus, true, -1, card.id.substr(11));
        } else if (card.id.starts_with(L"api:") && !card.displayLink.empty()) {
            addCardButton(L"dotisle.extension.apiOpen", L"打开链接：" + cardSummaryText(snap),
                          Control::surface, {18.f, 12.f, cardW - 68.f, 52.f},
                          NodeActionKind::ApiDisplayOpen, true, -1, card.id.substr(4));
        } else if (card.id == L"shelf:main" && !card.shelfTiles.empty()) {
            addCardButton(L"dotisle.shelf.clear", L"清空文件中转站",
                          Control::surface, ActivityLayout::shelfClearBox(cardW),
                          NodeActionKind::ShelfClear, true);
            for (std::size_t i = 0; i < card.shelfTiles.size(); ++i) {
                const auto& tile = card.shelfTiles[i];
                const Box itemBox = ActivityLayout::ShelfGrid::cardBox(i, snap.shelfScrollX);
                if (itemBox.left + itemBox.width < 12.f || itemBox.left > cardW - 12.f) continue;
                const std::wstring tileName = !tile.name.empty() ? tile.name : (L"暂存文件 " + std::to_wstring(i + 1));
                addCardButton(L"dotisle.shelf.item." + std::to_wstring(i),
                              L"打开暂存文件：" + tileName,
                              Control::surface, itemBox,
                              NodeActionKind::ShelfOpen, true, static_cast<int32_t>(i), tile.id,
                              ControlType::ListItem);
                addCardButton(L"dotisle.shelf.delete." + std::to_wstring(i),
                              L"移除暂存文件：" + tileName,
                              Control::close, ActivityLayout::ShelfGrid::deleteHitBox(itemBox),
                              NodeActionKind::ShelfRemove, true, static_cast<int32_t>(i), tile.id,
                              ControlType::Button);
            }
        }

        const unsigned btnCount = static_cast<unsigned>(
            std::min<std::size_t>(card.buttons.size(), static_cast<std::size_t>(kMaxExtensionButtons)));
        for (unsigned i = 0; i < btnCount; ++i) {
            const auto& btn = card.buttons[i];
            const Control ctrl = extensionButtonControl(i);
            const Box box = extensionButtonBox(cardW, cardH, i, btnCount);
            std::wstring autoId = L"dotisle.extension.btn." + std::to_wstring(i);
            std::wstring label = !btn.label.empty() ? btn.label : (!btn.id.empty() ? btn.id : (L"操作 " + std::to_wstring(i + 1)));
            addCardButton(std::move(autoId), std::move(label), ctrl, box,
                          NodeActionKind::Control, btn.enabled, static_cast<int32_t>(i),
                          pluginActionKey(card, ctrl));
        }
    } else if (card.card == Card::timer) {
        if (!card.primary.empty()) {
            const auto btns = ActivityLayout::timerButtons(cardH);
            addCardButton(L"dotisle.timer.primary",
                          actionLabelForCommand(card.primary, card.running ? L"暂停计时" : L"开始计时"),
                          btns[0].first, btns[0].second);
            if (!card.auxiliary.empty()) {
                addCardButton(L"dotisle.timer.auxiliary",
                              actionLabelForCommand(card.auxiliary, L"重置计时"),
                              btns[1].first, btns[1].second);
            }
            addCardButton(L"dotisle.action.settings", L"专注设置", btns[2].first, btns[2].second);
        }
    } else if (card.card == Card::todo) {
        addCardButton(L"dotisle.todo.new", L"新建待办", Control::todoNew,
                      ActivityLayout::todoNewBox(cardW));
        if (!card.todoRows.empty()) {
            const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            const int start = std::clamp(snap.todoScroll, 0, maxScroll);
            for (int row = 0; row < 3 && start + row < static_cast<int>(card.todoRows.size()); ++row) {
                const auto& item = card.todoRows[static_cast<std::size_t>(start + row)];
                SemanticNode node;
                node.automationId = L"dotisle.todo.item." + std::to_wstring(start + row);
                node.name = L"完成待办：" + (item.title.empty() ? L"未命名待办" : item.title);
                node.controlType = ControlType::ListItem;
                node.bounds = toScreenRectFromActivityCard(
                    snap, ActivityLayout::todoRowBox(cardW, static_cast<unsigned>(row)), card.card);
                node.actionKind = NodeActionKind::TodoComplete;
                node.control = Control::surface;
                node.actionIndex = start + row;
                node.actionParam = item.id;
                node.enabled = true;
                node.focusable = true;
                node.invokable = true;
                appendNode(tree, std::move(node));
            }
        }
        addCardButton(L"dotisle.todo.manage", L"管理待办", Control::todoManage,
                      ActivityLayout::todoManageBox(cardW));
    } else if (card.card == Card::clock) {
        const auto btns = ActivityLayout::residentButtons(cardW, cardH);
        addCardButton(L"dotisle.resident.focus", L"开始番茄钟", btns[0].first, btns[0].second);
        addCardButton(L"dotisle.resident.todo", L"新建待办", btns[1].first, btns[1].second);
        addCardButton(L"dotisle.resident.center", L"设置中心", btns[2].first, btns[2].second);
    } else if (card.card == Card::quota || card.card == Card::calendar) {
        const auto btns = (card.card == Card::quota) ? ActivityLayout::quotaHeaderButtons(cardW) : ActivityLayout::quotaButtons(cardW, cardH);
        if (!card.primary.empty()) {
            addCardButton(L"dotisle.action.primary",
                          actionLabelForCommand(card.primary, card.card == Card::quota ? L"主操作" : L"查看日程"),
                          Control::primary, btns[0]);
        }
        if (!card.auxiliary.empty()) {
            addCardButton(L"dotisle.action.auxiliary",
                          actionLabelForCommand(card.auxiliary, L"次操作"),
                          Control::auxiliary, btns[1]);
        }
    }

    // 卡片右上角关闭/收起按钮
    const std::wstring closeName = (card.card == Card::timer) ? L"删除计时器"
        : (card.card == Card::todo ? L"关闭待办卡片" : L"收起灵动岛");
    addCardButton(L"dotisle.action.close", closeName, Control::close,
                  ActivityLayout::closeBox(cardW));
}

}  // namespace detail

inline std::vector<Box> workbenchSurfaceBoxes(Box panel, WorkbenchPage page = WorkbenchPage::home) {
    const auto fit = WorkbenchLayout::fit(panel.width, panel.height, page);
    std::vector<Box> result;
    for (const auto& box : {Box{0.f, 0.f, WorkbenchLayout::widthFor(page), WorkbenchLayout::bodyHeightFor(page)},
            WorkbenchLayout::dock(page)}) {
        result.push_back({panel.left + fit.left + box.left * fit.scale, panel.top + fit.top + box.top * fit.scale,
            box.width * fit.scale, box.height * fit.scale});
    }
    return result;
}

struct WorkbenchContourPoint { float x = 0.f, y = 0.f; };
using WorkbenchContour = std::vector<WorkbenchContourPoint>;

// 与非常驻灵动岛展开卡片一致的 G2 连续曲率超椭圆轮廓 + 底部胶囊导航条。
inline std::vector<WorkbenchContour> workbenchSurfaceContours(Box panel, WorkbenchPage page) {
    const auto fit = WorkbenchLayout::fit(panel.width, panel.height, page);
    const auto boxes = workbenchSurfaceBoxes(panel, page);
    std::vector<WorkbenchContour> contours;
    if (boxes.size() != 2) return contours;
    const auto appendCurve = [](WorkbenchContour& points, WorkbenchContourPoint a, WorkbenchContourPoint b,
                                WorkbenchContourPoint c, WorkbenchContourPoint d) {
        for (int index = 1; index <= 24; ++index) {
            const float t = static_cast<float>(index) / 24.f, u = 1.f - t;
            points.push_back({u*u*u*a.x + 3.f*u*u*t*b.x + 3.f*u*t*t*c.x + t*t*t*d.x,
                              u*u*u*a.y + 3.f*u*u*t*b.y + 3.f*u*t*t*c.y + t*t*t*d.y});
        }
    };
    const auto b = boxes.front();
    const float w = std::max(1.f, b.width), h = std::max(1.f, b.height);
    const float r = std::clamp(WorkbenchLayout::bodyRadius * fit.scale, 0.f, std::min(w, h) * .5f);
    // 与 renderer.cpp createSquircleGeometry 保持一致的 1.28x 延伸与 0.36 三次贝塞尔控制点
    const float extX = std::min(w * .5f, r * 1.28f);
    const float extY = std::min(h * .5f, r * 1.28f);
    const float cX = extX * .36f, cY = extY * .36f;
    const float left = b.left, right = b.left + b.width, upperEdge = b.top, bottom = b.top + b.height;
    WorkbenchContour contour{{left + extX, upperEdge}, {right - extX, upperEdge}};
    appendCurve(contour, {right - extX, upperEdge}, {right - cX, upperEdge}, {right, upperEdge + cY}, {right, upperEdge + extY});
    contour.push_back({right, bottom - extY});
    appendCurve(contour, {right, bottom - extY}, {right, bottom - cY}, {right - cX, bottom}, {right - extX, bottom});
    contour.push_back({left + extX, bottom});
    appendCurve(contour, {left + extX, bottom}, {left + cX, bottom}, {left, bottom - cY}, {left, bottom - extY});
    contour.push_back({left, upperEdge + extY});
    appendCurve(contour, {left, upperEdge + extY}, {left, upperEdge + cY}, {left + cX, upperEdge}, {left + extX, upperEdge});
    contours.push_back(std::move(contour));
    const auto dock = boxes.back();
    const float radius = dock.height * .5f;
    WorkbenchContour pill;
    for (int side = 0; side < 2; ++side) {
        const float cx = side == 0 ? dock.left + dock.width - radius : dock.left + radius;
        const float cy = dock.top + radius;
        for (int index = 0; index <= 32; ++index) {
            const float angle = (side == 0 ? -.5f : .5f) * 3.14159265358979323846f +
                static_cast<float>(index) * 3.14159265358979323846f / 32.f;
            pill.push_back({cx + radius * std::cos(angle), cy + radius * std::sin(angle)});
        }
    }
    contours.push_back(std::move(pill));
    return contours;
}

inline bool workbenchContourContains(const WorkbenchContour& contour, float x, float y) noexcept {
    bool inside = false;
    if (contour.size() < 3) return false;
    for (std::size_t i = 0, j = contour.size() - 1; i < contour.size(); j = i++) {
        const auto a = contour[j], b = contour[i];
        const float cross = (x-a.x)*(b.y-a.y) - (y-a.y)*(b.x-a.x);
        if (std::abs(cross) <= .001f && x >= std::min(a.x,b.x) && x <= std::max(a.x,b.x) &&
            y >= std::min(a.y,b.y) && y <= std::max(a.y,b.y)) return true;
        if ((a.y > y) != (b.y > y) && x < (b.x-a.x)*(y-a.y)/(b.y-a.y)+a.x) inside = !inside;
    }
    return inside;
}

inline bool workbenchSurfaceContains(Box panel, WorkbenchPage page, float x, float y) {
    const auto contours = workbenchSurfaceContours(panel, page);
    return std::ranges::any_of(contours, [&](const auto& contour) { return workbenchContourContains(contour, x, y); });
}

inline float semanticSeekProgress(float current, const SemanticNode& node) noexcept {
    return node.rangeValueAction ? static_cast<float>(std::clamp(node.rangeValue / 100., 0., 1.)) : std::clamp(current + .05f, 0.f, 1.f);
}

inline std::wstring workbenchActionName(WorkbenchAction action, const IslandAccessibilitySnapshot& snap) {
    switch (action) {
    case WorkbenchAction::open: return L"打开工作台";
    case WorkbenchAction::close: return L"收起工作台";
    case WorkbenchAction::pin: return snap.workbenchPinned ? L"解除本次固定" : L"固定本次工作台";
    case WorkbenchAction::focus: case WorkbenchAction::focusTodo: return L"开始专注";
    case WorkbenchAction::timer:
        if (snap.activity->workbench->timerAction == L"next") return L"下一阶段";
        if (snap.activity->workbench->timerAction == L"restart") return L"重新开始专注";
        return snap.activity->workbench->timerRunning ? L"暂停专注" : L"继续专注";
    case WorkbenchAction::complete: return L"完成待办";
    case WorkbenchAction::snooze: return L"延后十分钟";
    case WorkbenchAction::meeting: return L"加入会议";
    case WorkbenchAction::previous: return L"上一首";
    case WorkbenchAction::play: return snap.playing ? L"暂停播放" : L"播放";
    case WorkbenchAction::next: return L"下一首";
    case WorkbenchAction::like: return snap.liked ? L"取消收藏" : L"收藏";
    case WorkbenchAction::seek: return L"播放进度";
    case WorkbenchAction::edit: return L"工作台速记";
    case WorkbenchAction::add: return L"添加普通待办";
    case WorkbenchAction::save: return snap.workbenchPreviewed ? L"确认保存提醒" : L"预览提醒";
    case WorkbenchAction::homePage: return L"首页";
    case WorkbenchAction::musicPage: return L"音乐";
    case WorkbenchAction::calendarPage: return L"日程";
    case WorkbenchAction::focusPage: return L"专注";
    case WorkbenchAction::todosPage: return L"待办";
    case WorkbenchAction::quotaPage: return L"AI 额度";
    case WorkbenchAction::previousTodos: return L"上一项待办";
    case WorkbenchAction::nextTodos: return L"下一项待办";
    case WorkbenchAction::shuffle: return L"随机播放";
    case WorkbenchAction::volume: return snap.muted ? L"取消静音" : L"静音";
    case WorkbenchAction::focusMode: return L"专注模式";
    case WorkbenchAction::restMode: return L"休息模式";
    case WorkbenchAction::duration: return L"设置分钟数";
    case WorkbenchAction::audioLevel: return L"调整音量";
    case WorkbenchAction::newTodo: return L"新建待办";
    case WorkbenchAction::quotaRefresh: return L"刷新 AI 额度";
    case WorkbenchAction::quotaSettings: return L"打开控制中心";
    case WorkbenchAction::quotaSelect: return L"切换 AI 额度来源";
    default: return {};
    }
}

inline void appendWorkbenchNodes(SemanticTree& tree, const IslandAccessibilitySnapshot& snap) {
    if (!snap.visible || !snap.activity || !snap.activity->workbench) return;
    const auto& workbench = *snap.activity->workbench;
    auto append = [&](WorkbenchTarget target, Box box) {
        SemanticNode node;
        node.automationId = L"dotisle.workbench." + std::to_wstring(static_cast<int>(target.action));
        if (target.action >= WorkbenchAction::homePage && target.action <= WorkbenchAction::quotaPage &&
            target.box.top < WorkbenchLayout::bodyHeightFor(snap.workbenchView.page)) node.automationId += L".content";
        node.name = workbenchActionName(target.action, snap);
        node.actionKind = NodeActionKind::Workbench;
        node.actionIndex = static_cast<int32_t>(target.action);
        if (target.action == WorkbenchAction::quotaSelect && target.row >= 0 && static_cast<std::size_t>(target.row) < workbench.quotaRows.size()) {
            const auto& qr = workbench.quotaRows[static_cast<std::size_t>(target.row)];
            node.actionParam = qr.provider.empty() ? std::to_wstring(target.row) : qr.provider;
            node.automationId += L"." + std::to_wstring(target.row);
            node.name += L"：" + (qr.name.empty() ? qr.provider : qr.name);
        } else if (target.action == WorkbenchAction::audioLevel && target.row >= 0 && static_cast<std::size_t>(target.row) < workbench.audioRows.size()) {
            const auto& audio = workbench.audioRows[static_cast<std::size_t>(target.row)];
            node.actionParam = audio.actionId;
            node.automationId += L"." + audio.id;
            node.name += L"：" + audio.name;
            node.controlType = ControlType::Slider;
            node.rangeValue = audio.level;
        } else if (target.row >= 0 && static_cast<std::size_t>(target.row) < workbench.todos.size()) {
            node.actionParam = workbench.todos[static_cast<std::size_t>(target.row)].id;
            node.name += L"：" + workbench.todos[static_cast<std::size_t>(target.row)].title;
            node.automationId += L"." + node.actionParam;
        } else if (target.action == WorkbenchAction::timer) {
            node.actionParam = workbench.timerId;
            node.actionRevision = workbench.timerRevision;
        } else if (target.action == WorkbenchAction::meeting) node.actionParam = workbench.meetingId;
        node.bounds = detail::toScreenRectFromCanvas(snap, box.left, box.top, box.width, box.height);
        if (target.action == WorkbenchAction::edit) {
            node.controlType = ControlType::Edit;
            node.valueText = snap.workbenchDraft;
            node.helpText = L"回车预览，再次回车保存；输入法先处理回车和 Esc";
        } else if (target.action == WorkbenchAction::seek) {
            node.controlType = ControlType::Slider;
            node.rangeValue = std::clamp(static_cast<double>(snap.progress), 0.0, 1.0) * 100.0;
        } else if (target.action == WorkbenchAction::duration) {
            node.controlType = ControlType::Slider;
            node.rangeMin = 1.; node.rangeMax = snap.workbenchView.rest ? 30. : 60.;
            node.rangeValue = snap.workbenchView.rest ? snap.workbenchView.restMinutes : snap.workbenchView.focusMinutes;
        }
        const bool pageAction = target.action >= WorkbenchAction::homePage && target.action <= WorkbenchAction::quotaPage;
        node.enabled = target.action == WorkbenchAction::open || target.action == WorkbenchAction::close ||
            target.action == WorkbenchAction::pin || pageAction || !snap.workbenchPending;
        if (pageAction) node.valueText = static_cast<int>(target.action) - static_cast<int>(WorkbenchAction::homePage) ==
            static_cast<int>(snap.workbenchView.page) ? L"当前页" : L"切换页面";
        if (target.action == WorkbenchAction::quotaRefresh) node.enabled = node.enabled && !workbench.quotaPending;
        if (target.action == WorkbenchAction::shuffle) node.enabled = node.enabled && snap.live && snap.live->canChangeShuffle;
        if (target.action == WorkbenchAction::audioLevel) node.enabled = node.enabled && !node.actionParam.empty();
        if (target.action == WorkbenchAction::focusMode || target.action == WorkbenchAction::restMode || target.action == WorkbenchAction::duration)
            node.enabled = node.enabled && workbench.timerId.empty();
        if (target.action == WorkbenchAction::add || target.action == WorkbenchAction::save)
            node.enabled = node.enabled && workbench.todosEnabled && snap.workbenchDraft.find_first_not_of(L" \t\r\n　") != std::wstring::npos;
        detail::appendNode(tree, std::move(node));
    };
    if (snap.workbenchEntry.width > 0.f && snap.workbenchEntry.height > 0.f)
        append({WorkbenchAction::open, -1, {}}, snap.workbenchEntry);
    if (!snap.workbenchOpen || snap.workbenchPanel.width <= 0.f || snap.workbenchPanel.height <= 0.f) return;
    const auto fit = WorkbenchLayout::fit(snap.workbenchPanel.width, snap.workbenchPanel.height, snap.workbenchView.page);
    for (auto target : WorkbenchLayout::targets(workbench, snap.live.get(), snap.workbenchView)) {
        const bool pageAction = target.action >= WorkbenchAction::homePage && target.action <= WorkbenchAction::quotaPage;
        const bool navigation = pageAction && target.box.top >= WorkbenchLayout::bodyHeightFor(snap.workbenchView.page);
        if (navigation) target.box = WorkbenchLayout::navigationSlot(static_cast<unsigned>(static_cast<int>(target.action) -
            static_cast<int>(WorkbenchAction::homePage)), snap.workbenchView.page, snap.workbenchPreviousPage, snap.workbenchPageMix);
        const auto& b = target.box;
        append(target, {snap.workbenchPanel.left + fit.left + b.left * fit.scale,
                        snap.workbenchPanel.top + fit.top + b.top * fit.scale,
                        b.width * fit.scale, b.height * fit.scale});
    }
    if (snap.workbenchView.page == WorkbenchPage::home && !snap.workbenchActionMessage.empty()) {
        SemanticNode status; status.automationId = L"dotisle.workbench.action_status"; status.name = snap.workbenchActionMessage;
        status.controlType = ControlType::Text; status.focusable = status.invokable = false; status.liveSetting = LiveSetting::Polite;
        const float width = WorkbenchLayout::widthFor(snap.workbenchView.page), height = WorkbenchLayout::bodyHeightFor(snap.workbenchView.page);
        status.bounds = detail::toScreenRectFromCanvas(snap, snap.workbenchPanel.left + fit.left, snap.workbenchPanel.top + fit.top, width * fit.scale, height * fit.scale);
        detail::appendNode(tree, std::move(status));
    }
}

inline SemanticTree buildSemanticTree(const IslandAccessibilitySnapshot& snap) {
    SemanticTree tree;

    const double frameLeftDip = (static_cast<double>(snap.canvasWidthDip) - static_cast<double>(snap.frameWidthDip)) * 0.5;
    double rootWidthDip = static_cast<double>(snap.frameWidthDip);
    double rootHeightDip = static_cast<double>(snap.frameHeightDip);
    double rootLeftDip = frameLeftDip;
    double rootTopDip = static_cast<double>(snap.framePosYDip);

    if (snap.hiddenStrip) {
        rootLeftDip = (static_cast<double>(snap.canvasWidthDip) - static_cast<double>(kHiddenStripWidthDip)) * 0.5;
        rootWidthDip = static_cast<double>(kHiddenStripWidthDip);
        rootHeightDip = static_cast<double>(kHiddenStripHeightDip);
    } else if (snap.tier == 0 && snap.dual) {
        rootWidthDip += static_cast<double>(kSatelliteGapDip + kSatelliteRadiusDip * 2.f);
    }

    tree.root.runtimeId = 1;
    tree.root.automationId = L"dotisle.island.root";
    tree.root.controlType = ControlType::Pane;
    tree.root.bounds = detail::toScreenRectFromCanvas(snap, rootLeftDip, rootTopDip, rootWidthDip, rootHeightDip);
    tree.root.enabled = snap.visible && snap.activity != nullptr;
    tree.root.offscreen = !snap.visible || snap.activity == nullptr;
    tree.root.focusable = snap.visible && snap.activity != nullptr;
    tree.root.invokable = false;

    if (!snap.activity || !snap.visible) {
        tree.root.name = L"点屿灵动岛";
        return tree;
    }

    const auto& card = *snap.activity;
    const std::wstring summary = detail::cardSummaryText(snap);
    tree.root.name = summary == L"点屿灵动岛" ? summary : (L"点屿灵动岛 - " + summary);
    tree.root.liveSetting = (card.card == Card::notice || ActivityLayout::isCompactAiApproval(card))
        ? LiveSetting::Assertive : LiveSetting::Polite;

    if (snap.workbenchOpen && card.workbench) {
        tree.root.name = L"点屿工作台";
        appendWorkbenchNodes(tree, snap);
        return tree;
    }
    if (!snap.hiddenStrip && !snap.hiddenMini) appendWorkbenchNodes(tree, snap);

    // 1. 隐藏微条或隐藏迷你条状态：暴露“展开灵动岛”按钮，保障 24×24 DIP 最小无障碍命中热区
    if (snap.hiddenStrip || snap.hiddenMini) {
        SemanticNode expand;
        expand.automationId = L"dotisle.action.expand";
        expand.name = L"展开灵动岛";
        expand.controlType = ControlType::Button;
        expand.bounds = enforceMinScreenTarget(tree.root.bounds, static_cast<double>(snap.dpiScale), 24.0);
        expand.actionKind = NodeActionKind::ExpandIsland;
        expand.control = Control::surface;
        expand.enabled = true;
        expand.focusable = true;
        expand.invokable = true;
        detail::appendNode(tree, std::move(expand));
        return tree;
    }

    // 2. 通知卡片（折叠/展开均暴露查看/复制与关闭）
    if (card.card == Card::notice) {
        detail::buildNoticeNodes(tree, snap, card);
        return tree;
    }

    // 3. 展开态（tier == 2 且高度满足展开卡片）
    if (snap.tier == 2 && snap.frameHeightDip > kExpandedHeightThresholdDip) {
        if (card.card == Card::music) {
            detail::buildMusicExpandedNodes(tree, snap, card);
        } else {
            detail::buildActivityExpandedNodes(tree, snap, card);
        }
        return tree;
    }

    // 4. 折叠态（tier == 0）：暴露主胶囊展开按钮，以及常驻条瓦片、紧凑 AI 审批与可选双岛切换卫星按钮
    {
        SemanticNode expand;
        expand.automationId = L"dotisle.action.expand";
        expand.name = L"展开灵动岛：" + summary;
        expand.controlType = ControlType::Button;
        expand.bounds = enforceMinScreenTarget(
            detail::toScreenRectFromCanvas(
                snap, frameLeftDip, static_cast<double>(snap.framePosYDip),
                static_cast<double>(snap.frameWidthDip), static_cast<double>(snap.frameHeightDip)),
            static_cast<double>(snap.dpiScale), 24.0);
        expand.actionKind = NodeActionKind::ExpandIsland;
        expand.control = Control::surface;
        expand.enabled = true;
        expand.focusable = true;
        expand.invokable = true;
        detail::appendNode(tree, std::move(expand));
    }

    // 常驻条瓦片（TierS_Strip）语义节点
    if (snap.inlineStrip && !snap.stripTiles.empty()) {
        for (std::size_t i = 0; i < snap.stripTiles.size(); ++i) {
            const auto& tile = snap.stripTiles[i];
            if (tile.width <= 0.f) continue;
            const Box tileBox = enforceMinTargetSize({tile.x, 0.f, tile.width, snap.frameHeightDip});
            SemanticNode tn;
            tn.automationId = L"dotisle.strip.tile." + (!tile.id.empty() ? tile.id : std::to_wstring(i));
            tn.name = tile.isOverflow
                ? L"展开更多常驻微件"
                : (!tile.id.empty() ? (L"常驻微件：" + tile.id) : (L"常驻微件 " + std::to_wstring(i + 1)));
            tn.helpText = tile.isOverflow ? L"查看完整常驻条" : L"点击或按回车交互";
            tn.controlType = ControlType::Button;
            tn.bounds = detail::toScreenRectFromCanvas(
                snap, frameLeftDip + static_cast<double>(tileBox.left),
                static_cast<double>(snap.framePosYDip) + static_cast<double>(tileBox.top),
                static_cast<double>(tileBox.width), static_cast<double>(tileBox.height));
            tn.actionKind = NodeActionKind::StripTileActivate;
            tn.control = Control::surface;
            tn.actionIndex = static_cast<int32_t>(i);
            tn.actionParam = tile.id;
            tn.enabled = true;
            tn.focusable = true;
            tn.invokable = true;
            detail::appendNode(tree, std::move(tn));
        }
    }

    // 折叠态紧凑 AI 审批按钮（允许 / 拒绝）
    if (ActivityLayout::isCompactAiApproval(card)) {
        const auto [allowBox, rejectBox] = ActivityLayout::compactSessionApprovalBoxes(snap.frameWidthDip, snap.frameHeightDip);
        auto addCompactBtn = [&](std::wstring id, std::wstring name, Control ctrl, const Box& b, int32_t idx) {
            SemanticNode bn;
            bn.automationId = std::move(id);
            bn.name = std::move(name);
            bn.controlType = ControlType::Button;
            const Box hit = enforceMinTargetSize(b);
            bn.bounds = detail::toScreenRectFromCanvas(
                snap, frameLeftDip + static_cast<double>(hit.left),
                static_cast<double>(snap.framePosYDip) + static_cast<double>(hit.top),
                static_cast<double>(hit.width), static_cast<double>(hit.height));
            bn.actionKind = NodeActionKind::Control;
            bn.control = ctrl;
            bn.actionIndex = idx;
            bn.actionParam = pluginActionKey(card, ctrl);
            bn.enabled = true;
            bn.focusable = true;
            bn.invokable = true;
            detail::appendNode(tree, std::move(bn));
        };
        addCompactBtn(L"dotisle.ai.compact.approve",
                      !card.buttons[0].label.empty() ? card.buttons[0].label : L"允许执行",
                      Control::extensionFirst, allowBox, 0);
        addCompactBtn(L"dotisle.ai.compact.reject",
                      !card.buttons[1].label.empty() ? card.buttons[1].label : L"拒绝执行",
                      Control::extensionSecond, rejectBox, 1);
    }

    if (snap.dual) {
        const double satCenterDip = (static_cast<double>(snap.canvasWidthDip) + static_cast<double>(snap.frameWidthDip)) * 0.5
            + static_cast<double>(kSatelliteGapDip + kSatelliteRadiusDip);
        const double satSizeDip = static_cast<double>(kSatelliteRadiusDip * 2.f);
        SemanticNode cycle;
        cycle.automationId = L"dotisle.action.cycle";
        cycle.name = card.satelliteLabel.empty() ? L"切换活动" : (L"切换活动：" + card.satelliteLabel);
        cycle.controlType = ControlType::Button;
        cycle.bounds = detail::toScreenRectFromCanvas(
            snap,
            satCenterDip - static_cast<double>(kSatelliteRadiusDip),
            static_cast<double>(snap.topOffsetDip),
            satSizeDip,
            satSizeDip);
        cycle.actionKind = NodeActionKind::Control;
        cycle.control = Control::cycle;
        cycle.enabled = true;
        cycle.focusable = true;
        cycle.invokable = true;
        detail::appendNode(tree, std::move(cycle));
    }

    return tree;
}

enum class KeyboardKey : uint8_t {
    Unknown = 0,
    Tab = 1,
    Left = 2,
    Right = 3,
    Up = 4,
    Down = 5,
    Home = 6,
    End = 7,
    Enter = 8,
    Space = 9,
    Escape = 10,
};

inline KeyboardKey keyboardKeyFromWin32Vk(uint32_t vk) noexcept {
    switch (vk) {
    case 0x09u: return KeyboardKey::Tab;     // VK_TAB
    case 0x0Du: return KeyboardKey::Enter;   // VK_RETURN
    case 0x1Bu: return KeyboardKey::Escape;  // VK_ESCAPE
    case 0x20u: return KeyboardKey::Space;   // VK_SPACE
    case 0x23u: return KeyboardKey::End;     // VK_END
    case 0x24u: return KeyboardKey::Home;    // VK_HOME
    case 0x25u: return KeyboardKey::Left;    // VK_LEFT
    case 0x26u: return KeyboardKey::Up;      // VK_UP
    case 0x27u: return KeyboardKey::Right;   // VK_RIGHT
    case 0x28u: return KeyboardKey::Down;    // VK_DOWN
    default: return KeyboardKey::Unknown;
    }
}

struct KeyboardNavOutcome {
    bool handled = false;
    bool focusChanged = false;
    bool requestCollapse = false;
    bool requestExitFocus = false;
    std::optional<SemanticNode> activateNode;
};

class KeyboardNavigationState {
public:
    bool isFocusActive() const noexcept { return focusActive_; }
    const std::wstring& focusedAutomationId() const noexcept { return focusedId_; }

    std::optional<std::size_t> focusedIndex(const SemanticTree& tree) const noexcept {
        if (!focusActive_ || focusedId_.empty()) return std::nullopt;
        const auto idx = tree.indexOfAutomationId(focusedId_);
        if (idx && tree.nodes[*idx].isNavigable()) return idx;
        return std::nullopt;
    }

    const SemanticNode* focusedNode(const SemanticTree& tree) const noexcept {
        const auto idx = focusedIndex(tree);
        return idx ? &tree.nodes[*idx] : nullptr;
    }

    bool enterFocus(const SemanticTree& tree, std::wstring_view preferredAutomationId = {}) {
        const std::wstring prevId = focusedId_;
        const bool prevActive = focusActive_;
        focusActive_ = true;
        if (!preferredAutomationId.empty()) {
            const auto prefIdx = tree.indexOfAutomationId(preferredAutomationId);
            if (prefIdx && tree.nodes[*prefIdx].isNavigable()) {
                focusedId_ = tree.nodes[*prefIdx].automationId;
                return !prevActive || prevId != focusedId_;
            }
        }
        if (const auto first = findFirstNavigable(tree)) {
            focusedId_ = tree.nodes[*first].automationId;
        } else {
            focusedId_.clear();
        }
        return !prevActive || prevId != focusedId_;
    }

    bool exitFocus() noexcept {
        const bool changed = focusActive_ || !focusedId_.empty();
        focusActive_ = false;
        focusedId_.clear();
        return changed;
    }

    bool syncTree(const SemanticTree& tree) {
        if (!focusActive_) {
            if (!focusedId_.empty()) {
                focusedId_.clear();
                return true;
            }
            return false;
        }
        if (tree.root.offscreen) {
            return exitFocus();
        }
        if (!focusedId_.empty()) {
            const auto idx = tree.indexOfAutomationId(focusedId_);
            if (idx && tree.nodes[*idx].isNavigable()) {
                return false;
            }
        }
        const std::wstring prevId = focusedId_;
        if (const auto first = findFirstNavigable(tree)) {
            focusedId_ = tree.nodes[*first].automationId;
        } else {
            focusedId_.clear();
        }
        return prevId != focusedId_;
    }

    KeyboardNavOutcome handleKeyDown(KeyboardKey key,
                                     bool shiftPressed,
                                     bool isExpanded,
                                     const SemanticTree& tree) {
        KeyboardNavOutcome out{};
        if (key == KeyboardKey::Unknown) return out;

        if (key == KeyboardKey::Escape) {
            out.handled = true;
            if (isExpanded) {
                out.requestCollapse = true;
            } else {
                out.focusChanged = exitFocus();
                out.requestExitFocus = true;
            }
            return out;
        }

        const auto navigable = collectNavigableIndices(tree);
        if (navigable.empty()) {
            if (key == KeyboardKey::Tab || key == KeyboardKey::Left || key == KeyboardKey::Right ||
                key == KeyboardKey::Up || key == KeyboardKey::Down ||
                key == KeyboardKey::Home || key == KeyboardKey::End ||
                key == KeyboardKey::Enter || key == KeyboardKey::Space) {
                out.handled = true;
                if (!focusedId_.empty()) {
                    focusedId_.clear();
                    out.focusChanged = true;
                }
            }
            return out;
        }

        auto moveFocusToPos = [&](std::size_t navPos) {
            const std::wstring& nextId = tree.nodes[navigable[navPos]].automationId;
            if (!focusActive_ || focusedId_ != nextId) {
                focusActive_ = true;
                focusedId_ = nextId;
                out.focusChanged = true;
            }
            out.handled = true;
        };

        const auto currentNavPos = findCurrentNavPosition(tree, navigable);

        switch (key) {
        case KeyboardKey::Tab:
        case KeyboardKey::Right:
        case KeyboardKey::Down:
        case KeyboardKey::Left:
        case KeyboardKey::Up: {
            const bool backward = (key == KeyboardKey::Tab && shiftPressed) ||
                                  key == KeyboardKey::Left || key == KeyboardKey::Up;
            if (!currentNavPos) {
                moveFocusToPos(backward ? (navigable.size() - 1) : 0);
            } else if (backward) {
                const std::size_t nextPos = (*currentNavPos == 0) ? (navigable.size() - 1) : (*currentNavPos - 1);
                moveFocusToPos(nextPos);
            } else {
                const std::size_t nextPos = (*currentNavPos + 1) % navigable.size();
                moveFocusToPos(nextPos);
            }
            return out;
        }
        case KeyboardKey::Home:
            moveFocusToPos(0);
            return out;
        case KeyboardKey::End:
            moveFocusToPos(navigable.size() - 1);
            return out;
        case KeyboardKey::Enter:
        case KeyboardKey::Space: {
            out.handled = true;
            std::size_t targetIdx = navigable[0];
            if (currentNavPos) {
                targetIdx = navigable[*currentNavPos];
            } else {
                focusActive_ = true;
                focusedId_ = tree.nodes[targetIdx].automationId;
                out.focusChanged = true;
            }
            if (tree.nodes[targetIdx].invokable && tree.nodes[targetIdx].enabled) {
                out.activateNode = tree.nodes[targetIdx];
            }
            return out;
        }
        default:
            return out;
        }
    }

private:
    static std::optional<std::size_t> findFirstNavigable(const SemanticTree& tree) noexcept {
        for (std::size_t i = 0; i < tree.nodes.size(); ++i) {
            if (tree.nodes[i].isNavigable()) return i;
        }
        return std::nullopt;
    }

    static std::vector<std::size_t> collectNavigableIndices(const SemanticTree& tree) {
        std::vector<std::size_t> indices;
        indices.reserve(tree.nodes.size());
        for (std::size_t i = 0; i < tree.nodes.size(); ++i) {
            if (tree.nodes[i].isNavigable()) {
                indices.push_back(i);
            }
        }
        return indices;
    }

    std::optional<std::size_t> findCurrentNavPosition(
        const SemanticTree& tree,
        const std::vector<std::size_t>& navigable) const noexcept {
        if (!focusActive_ || focusedId_.empty()) return std::nullopt;
        for (std::size_t pos = 0; pos < navigable.size(); ++pos) {
            if (tree.nodes[navigable[pos]].automationId == focusedId_) {
                return pos;
            }
        }
        return std::nullopt;
    }

    bool focusActive_ = false;
    std::wstring focusedId_;
};

/// 将焦点节点的屏幕坐标换算回渲染器画布 DIP 坐标与圆角半径（供 Renderer::draw 绘制清晰焦点环）。
struct CanvasFocusVisual {
    bool visible = false;
    Box rect{};
    float radius = 10.f;
};

inline CanvasFocusVisual computeCanvasFocusRect(const IslandAccessibilitySnapshot& snap,
                                                const SemanticNode* node) noexcept {
    CanvasFocusVisual out{};
    if (!node || node->offscreen || node->bounds.empty()) return out;
    const double scale = std::max(0.25, static_cast<double>(snap.dpiScale));
    out.rect.left = static_cast<float>((node->bounds.left - snap.windowScreenLeft) / scale);
    out.rect.top = static_cast<float>((node->bounds.top - snap.windowScreenTop) / scale);
    out.rect.width = static_cast<float>(node->bounds.width / scale);
    out.rect.height = static_cast<float>(node->bounds.height / scale);
    if (out.rect.width <= 1.f || out.rect.height <= 1.f) return out;
    const float minSide = std::min(out.rect.width, out.rect.height);
    if (node->controlType == ControlType::ListItem) {
        out.radius = std::min(12.f, minSide * 0.45f);
    } else if (std::fabs(out.rect.width - out.rect.height) <= 2.f) {
        out.radius = minSide * 0.5f;
    } else {
        out.radius = std::min(minSide * 0.5f, 16.f);
    }
    out.visible = true;
    return out;
}

/// UIA 实时状态播报结果（含去重键与礼貌/紧急级别）。
struct LiveAnnouncement {
    bool shouldAnnounce = false;
    LiveSetting setting = LiveSetting::Polite;
    std::wstring dedupKey;
    std::wstring text;
};

inline LiveAnnouncement computeLiveAnnouncement(const IslandAccessibilitySnapshot& snap,
                                                std::wstring_view lastAnnouncedKey = {}) {
    LiveAnnouncement out{};
    if (!snap.visible || !snap.activity) return out;
    const auto& card = *snap.activity;
    if (card.card == Card::notice) {
        const std::wstring summary = detail::cardSummaryText(snap);
        const bool otp = detail::isOtpNotice(card);
        out.setting = LiveSetting::Assertive;
        out.dedupKey = L"notice:" + card.id + L":" + card.value + L":" + summary;
        out.text = otp ? (L"收到验证码：" + card.value)
                       : (card.detail.empty() ? (L"新通知：" + summary) : (L"新通知：" + summary + L"，" + card.detail));
    } else if (ActivityLayout::isCompactAiApproval(card)) {
        out.setting = LiveSetting::Assertive;
        out.dedupKey = L"ai_approval:" + card.id + L":" + card.title;
        out.text = L"AI 请求操作审批：" + detail::cardSummaryText(snap);
    } else if (card.card == Card::music && snap.live && !snap.live->title.empty()) {
        out.setting = LiveSetting::Polite;
        out.dedupKey = L"music:" + snap.live->key + L":" + snap.live->title + L":" + (snap.playing ? L"1" : L"0");
        out.text = (snap.playing ? L"正在播放：" : L"已暂停：") + detail::cardSummaryText(snap);
    } else if (card.card == Card::timer && !card.title.empty()) {
        out.setting = LiveSetting::Polite;
        out.dedupKey = L"timer:" + card.id + L":" + (card.running ? L"1" : L"0");
        out.text = card.title + (card.running ? L" 计时进行中" : L" 计时已暂停");
    }
    if (!out.text.empty() && out.dedupKey != lastAnnouncedKey) {
        out.shouldAnnounce = true;
    }
    return out;
}

/// 短时自动关闭提示的悬停/聚焦暂停策略（WCAG 2.2 2.2.1 / 1.4.13）。
struct AutoDismissPausePolicy {
    uint64_t durationMs = 1600ULL;
    uint64_t elapsedMs = 0ULL;
    bool active = false;

    void start(uint64_t dismissAfterMs = 1600ULL) noexcept {
        durationMs = dismissAfterMs;
        elapsedMs = 0ULL;
        active = true;
    }

    void reset() noexcept {
        elapsedMs = 0ULL;
        active = false;
    }

    /// 推进 dtMs 毫秒；若 hovered 或 focused 为 true，则冻结计时并返回 false。
    /// 返回 true 表示已达到自动关闭时长。
    bool tick(uint64_t dtMs, bool hovered, bool focused) noexcept {
        if (!active) return false;
        if (hovered || focused) {
            return false;
        }
        elapsedMs += dtMs;
        return elapsedMs >= durationMs;
    }
};

/// 遵循减弱动效设置：仅当开启动画且未开启 reducedMotion 时允许持续循环动画。
inline constexpr bool shouldAnimateContinuousLoop(bool animationEnabled, bool reducedMotion) noexcept {
    return animationEnabled && !reducedMotion;
}

/// 7 类 C++23 原生表面统一语义树构建器（纯 C++23，供 Win32 宿主与 Linux/Windows 自动化单测共用）。
enum class NativeSurfaceKind : uint8_t {
    ConsentDialog = 0,
    DesktopWidget = 1,
    TaskbarBar = 2,
    SideDock = 3,
    UpdaterOverlay = 4,
    BottomHint = 5,
    SecondaryIsland = 6,
};

struct NativeSurfaceAction {
    std::wstring automationId;
    std::wstring name;
    std::wstring helpText;
    NodeActionKind actionKind = NodeActionKind::SurfacePrimary;
    std::wstring actionParam;
    RectD bounds{};
    bool enabled = true;
    ControlType controlType = ControlType::Button;
};

struct NativeSurfaceDescriptor {
    NativeSurfaceKind kind = NativeSurfaceKind::BottomHint;
    bool visible = true;
    bool expanded = false;
    std::wstring title;
    std::wstring summary;
    RectD windowBounds{};
    double dpiScale = 1.0;
    float progress = -1.f;
    LiveSetting liveSetting = LiveSetting::Off;
    std::vector<NativeSurfaceAction> actions;
};

inline SemanticTree buildNativeSurfaceTree(const NativeSurfaceDescriptor& desc) {
    SemanticTree tree;
    tree.root.runtimeId = 1;
    switch (desc.kind) {
    case NativeSurfaceKind::ConsentDialog:
        tree.root.automationId = L"dotisle.surface.consent";
        tree.root.controlType = ControlType::Dialog;
        tree.root.name = desc.title.empty() ? L"点屿使用声明" : desc.title;
        break;
    case NativeSurfaceKind::DesktopWidget:
        tree.root.automationId = L"dotisle.surface.desktop_widget";
        tree.root.controlType = ControlType::Pane;
        tree.root.name = desc.title.empty() ? L"点屿桌面小组件" : desc.title;
        break;
    case NativeSurfaceKind::TaskbarBar:
        tree.root.automationId = L"dotisle.surface.taskbar";
        tree.root.controlType = ControlType::Pane;
        tree.root.name = desc.title.empty() ? L"点屿任务栏灵动条" : desc.title;
        break;
    case NativeSurfaceKind::SideDock:
        tree.root.automationId = L"dotisle.surface.side_dock";
        tree.root.controlType = ControlType::Pane;
        tree.root.name = desc.title.empty() ? L"点屿侧边悬浮窗" : desc.title;
        break;
    case NativeSurfaceKind::UpdaterOverlay:
        tree.root.automationId = L"dotisle.surface.updater";
        tree.root.controlType = ControlType::Window;
        tree.root.name = desc.title.empty() ? L"点屿更新服务" : desc.title;
        break;
    case NativeSurfaceKind::BottomHint:
        tree.root.automationId = L"dotisle.surface.bottom_hint";
        tree.root.controlType = ControlType::Pane;
        tree.root.name = desc.title.empty() ? L"点屿系统状态提示" : desc.title;
        break;
    case NativeSurfaceKind::SecondaryIsland:
        tree.root.automationId = L"dotisle.surface.secondary_island";
        tree.root.controlType = ControlType::Pane;
        tree.root.name = desc.title.empty() ? L"点屿副屏灵动岛" : desc.title;
        break;
    }
    tree.root.helpText = desc.summary;
    tree.root.liveSetting = desc.liveSetting;
    tree.root.bounds = desc.windowBounds;
    tree.root.enabled = desc.visible;
    tree.root.offscreen = !desc.visible;
    tree.root.focusable = desc.visible;
    tree.root.invokable = false;

    if (!desc.visible) return tree;

    for (const auto& act : desc.actions) {
        SemanticNode node;
        node.automationId = act.automationId;
        node.name = act.name;
        node.helpText = act.helpText;
        node.controlType = act.controlType;
        node.bounds = enforceMinScreenTarget(act.bounds, desc.dpiScale, 24.0);
        node.actionKind = act.actionKind;
        node.actionParam = act.actionParam;
        node.enabled = act.enabled;
        node.focusable = act.enabled && (act.controlType != ControlType::Text && act.controlType != ControlType::ProgressBar);
        node.invokable = act.enabled && (act.controlType == ControlType::Button || act.controlType == ControlType::ListItem);
        detail::appendNode(tree, std::move(node));
    }

    // 若调用方未提供自定义操作列表，为不同原生表面自动补全标准无障碍子节点
    if (desc.actions.empty()) {
        if (desc.kind == NativeSurfaceKind::DesktopWidget) {
            SemanticNode menuBtn;
            menuBtn.automationId = L"dotisle.widget.context_menu";
            menuBtn.name = tree.root.name + L" 操作菜单";
            menuBtn.helpText = L"按回车或空格打开小组件右键菜单";
            menuBtn.controlType = ControlType::Button;
            menuBtn.bounds = enforceMinScreenTarget(desc.windowBounds, desc.dpiScale, 24.0);
            menuBtn.actionKind = NodeActionKind::OpenContextMenu;
            menuBtn.enabled = true;
            menuBtn.focusable = true;
            menuBtn.invokable = true;
            detail::appendNode(tree, std::move(menuBtn));
        } else if (desc.kind == NativeSurfaceKind::TaskbarBar || desc.kind == NativeSurfaceKind::SideDock) {
            SemanticNode primaryBtn;
            primaryBtn.automationId = (desc.kind == NativeSurfaceKind::TaskbarBar)
                ? L"dotisle.taskbar.primary" : L"dotisle.sidedock.primary";
            primaryBtn.name = desc.summary.empty() ? tree.root.name : (tree.root.name + L"：" + desc.summary);
            primaryBtn.helpText = L"按回车或空格激活";
            primaryBtn.controlType = ControlType::Button;
            primaryBtn.bounds = enforceMinScreenTarget(desc.windowBounds, desc.dpiScale, 24.0);
            primaryBtn.actionKind = desc.expanded ? NodeActionKind::CollapseIsland : NodeActionKind::ExpandIsland;
            primaryBtn.enabled = true;
            primaryBtn.focusable = true;
            primaryBtn.invokable = true;
            detail::appendNode(tree, std::move(primaryBtn));
        } else if (desc.kind == NativeSurfaceKind::BottomHint) {
            SemanticNode dismissBtn;
            dismissBtn.automationId = L"dotisle.bottom_hint.dismiss";
            dismissBtn.name = desc.summary.empty() ? L"关闭状态提示" : (desc.summary + L"（按 Esc 关闭）");
            dismissBtn.controlType = ControlType::Button;
            dismissBtn.liveSetting = desc.liveSetting;
            dismissBtn.bounds = enforceMinScreenTarget(desc.windowBounds, desc.dpiScale, 24.0);
            dismissBtn.actionKind = NodeActionKind::DismissSurface;
            dismissBtn.enabled = true;
            dismissBtn.focusable = true;
            dismissBtn.invokable = true;
            detail::appendNode(tree, std::move(dismissBtn));
        } else if (desc.kind == NativeSurfaceKind::UpdaterOverlay) {
            SemanticNode prog;
            prog.automationId = L"dotisle.updater.progress";
            prog.name = desc.summary.empty() ? tree.root.name : (tree.root.name + L"：" + desc.summary);
            prog.controlType = ControlType::ProgressBar;
            prog.liveSetting = desc.liveSetting;
            prog.bounds = desc.windowBounds;
            if (desc.progress >= 0.f) {
                prog.rangeValue = static_cast<double>(std::clamp(desc.progress, 0.f, 1.f) * 100.f);
                prog.rangeMin = 0.0;
                prog.rangeMax = 100.0;
                prog.valueText = std::to_wstring(static_cast<int>(std::lround(prog.rangeValue))) + L"%";
            }
            prog.enabled = true;
            prog.focusable = false;
            prog.invokable = false;
            detail::appendNode(tree, std::move(prog));
        } else if (desc.kind == NativeSurfaceKind::SecondaryIsland) {
            SemanticNode info;
            info.automationId = L"dotisle.secondary_island.status";
            info.name = desc.summary.empty() ? tree.root.name : (tree.root.name + L"：" + desc.summary);
            info.controlType = ControlType::Text;
            info.bounds = desc.windowBounds;
            info.enabled = true;
            info.focusable = false;
            info.invokable = false;
            detail::appendNode(tree, std::move(info));
        }
    }
    return tree;
}

}  // namespace island::accessibility
