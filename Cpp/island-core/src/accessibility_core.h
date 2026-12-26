#pragma once

#include "music.h"
#include "usb_system_core.h"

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
inline constexpr float kNoticeActionWidthDip = 54.f;

enum class NoticeHitZone : uint8_t {
    None = 0,
    Primary = 1,
    Eject = 2,
    Dismiss = 3,
};

struct NoticeHotzones {
    Box primary{};
    Box eject{};
    Box dismiss{};
    bool hasEject = false;
};

// 通知/移动磁盘提醒卡片的单一事实来源无重叠几何切分：
// - 最右侧最多 54 DIP 严格归属关闭按钮（dismiss），绝不被弹出动作劫持；
// - 启用安全弹出（hasEject）时，紧邻 dismiss 左侧分配最多 54 DIP 作为弹出热区（eject）；
// - 剩余左侧区域归属主动作热区（primary），三者严格相邻且零重叠。
[[nodiscard]] inline NoticeHotzones computeNoticeHotzones(
    float frameWidthDip,
    float frameHeightDip,
    bool hasEject) noexcept {
    NoticeHotzones out{};
    out.hasEject = hasEject;
    const float w = std::max(0.f, frameWidthDip);
    const float h = std::max(0.f, frameHeightDip);
    const float dismissW = std::min(kNoticeActionWidthDip, w);
    const float dismissX = w - dismissW;
    const float ejectW = hasEject ? std::min(kNoticeActionWidthDip, dismissX) : 0.f;
    const float ejectX = dismissX - ejectW;
    const float primaryW = ejectX;

    out.primary = {0.f, 0.f, primaryW, h};
    out.eject = {ejectX, 0.f, ejectW, h};
    out.dismiss = {dismissX, 0.f, dismissW, h};
    return out;
}

[[nodiscard]] inline NoticeHitZone hitTestNoticeHotzones(
    const NoticeHotzones& zones,
    float xDip,
    float yDip) noexcept {
    auto contains = [](const Box& b, float x, float y) noexcept {
        return b.width > 0.f && b.height > 0.f && b.contains(x, y);
    };
    if (contains(zones.dismiss, xDip, yDip)) return NoticeHitZone::Dismiss;
    if (zones.hasEject && contains(zones.eject, xDip, yDip)) return NoticeHitZone::Eject;
    if (contains(zones.primary, xDip, yDip)) return NoticeHitZone::Primary;
    return NoticeHitZone::None;
}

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
    NoticeEject = 10,
};

struct SemanticNode {
    int32_t runtimeId = 0;
    std::wstring automationId;
    std::wstring name;
    std::wstring helpText;
    ControlType controlType = ControlType::Button;
    RectD bounds{};
    NodeActionKind actionKind = NodeActionKind::None;
    Control control = Control::none;
    int32_t actionIndex = -1;
    std::wstring actionParam;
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
    float canvasWidthDip = kDefaultCanvasWidthDip;
    float topOffsetDip = kDefaultTopOffsetDip;
    float frameWidthDip = 250.f;
    float frameHeightDip = 42.f;
    float framePosYDip = kDefaultTopOffsetDip;
    float dpiScale = 1.f;
    double windowScreenLeft = 0.0;
    double windowScreenTop = 0.0;
    usb_system::SystemDriveContext systemDriveContext{};
};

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
                                          const Box& cardBox) noexcept {
    const float fit = std::max(0.01f, ActivityLayout::fitScale(snap.frameWidthDip, snap.frameHeightDip));
    const double frameLeftDip = (static_cast<double>(snap.canvasWidthDip) - static_cast<double>(snap.frameWidthDip)) * 0.5;
    const double centerX = frameLeftDip + static_cast<double>(snap.frameWidthDip) * 0.5;
    const double centerY = static_cast<double>(snap.framePosYDip) + static_cast<double>(snap.frameHeightDip) * 0.5;
    const double leftDip = centerX + (static_cast<double>(cardBox.left) - static_cast<double>(ActivityLayout::width) * 0.5) * static_cast<double>(fit);
    const double topDip = centerY + (static_cast<double>(cardBox.top) - static_cast<double>(ActivityLayout::height) * 0.5) * static_cast<double>(fit);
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
    const MusicLayout layout(snap.frameWidthDip, scale);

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
            makeMusicButton(std::move(id), std::move(name), ctrl, b, isMusicControlEnabled(snap, ctrl));
        };
        addPanelButton(41, L"dotisle.media.like", snap.liked ? L"取消收藏" : L"收藏歌曲", Control::like);
        addPanelButton(35, L"dotisle.media.previous", L"上一曲", Control::previous);
        addPanelButton(36, L"dotisle.media.play", snap.playing ? L"暂停播放" : L"开始播放", Control::play);
        addPanelButton(37, L"dotisle.media.next", L"下一曲", Control::next);
        addPanelButton(48, L"dotisle.media.audio", snap.muted ? L"取消静音" : L"音量与静音", Control::audio);
        addPanelButton(38, L"dotisle.media.translation", L"切换歌词翻译", Control::translation);
        addPanelButton(39, L"dotisle.action.settings", L"打开设置", Control::settings);
    } else {
        for (const auto& btn : layout.buttons) {
            const Box b{
                btn.center - btn.size * 0.5f,
                MusicLayout::row - btn.size * 0.5f,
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
        if (snap.live && snap.live->sessionCount > 1) {
            makeMusicButton(L"dotisle.media.sessionSwitch", L"切换媒体源",
                            Control::sessionSwitch, MusicLayout::sessionBox(snap.frameWidthDip), true);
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
    const auto volumeBinding = usb_system::resolveVolumeNoticeActions(
        card.device == DeviceKind::volume, card.running, card.id, card.detail, snap.systemDriveContext);
    const auto zones = computeNoticeHotzones(snap.frameWidthDip, snap.frameHeightDip, volumeBinding.canEject);

    SemanticNode primary;
    primary.automationId = L"dotisle.notice.activate";
    primary.name = otp ? (L"复制验证码 " + card.value)
                       : (volumeBinding.canOpen ? (L"打开移动磁盘 " + volumeBinding.driveRoot)
                                                : (L"查看通知：" + summary));
    primary.helpText = card.detail;
    primary.controlType = ControlType::Button;
    primary.bounds = toScreenRectFromFrame(snap, zones.primary);
    primary.actionKind = NodeActionKind::NoticeActivate;
    primary.control = Control::surface;
    primary.actionParam = volumeBinding.canOpen ? volumeBinding.driveRoot : std::wstring{};
    primary.enabled = zones.primary.width > 0.f;
    primary.offscreen = zones.primary.width <= 0.f;
    primary.focusable = zones.primary.width > 0.f;
    primary.invokable = zones.primary.width > 0.f;
    appendNode(tree, std::move(primary));

    if (volumeBinding.canEject && zones.eject.width > 0.f) {
        SemanticNode eject;
        eject.automationId = L"dotisle.notice.eject";
        eject.name = L"安全弹出移动磁盘 " + volumeBinding.driveRoot;
        eject.helpText = card.detail;
        eject.controlType = ControlType::Button;
        eject.bounds = toScreenRectFromFrame(snap, zones.eject);
        eject.actionKind = NodeActionKind::NoticeEject;
        eject.control = Control::auxiliary;
        eject.actionParam = volumeBinding.driveRoot;
        eject.enabled = true;
        eject.focusable = true;
        eject.invokable = true;
        appendNode(tree, std::move(eject));
    }

    SemanticNode dismiss;
    dismiss.automationId = L"dotisle.notice.dismiss";
    dismiss.name = L"关闭通知";
    dismiss.controlType = ControlType::Button;
    dismiss.bounds = toScreenRectFromFrame(snap, zones.dismiss);
    dismiss.actionKind = NodeActionKind::NoticeDismiss;
    dismiss.control = Control::close;
    dismiss.enabled = zones.dismiss.width > 0.f;
    dismiss.offscreen = zones.dismiss.width <= 0.f;
    dismiss.focusable = zones.dismiss.width > 0.f;
    dismiss.invokable = zones.dismiss.width > 0.f;
    appendNode(tree, std::move(dismiss));
}

inline void buildActivityExpandedNodes(SemanticTree& tree, const IslandAccessibilitySnapshot& snap, const Activity& card) {
    auto addCardButton = [&](std::wstring id, std::wstring name, Control ctrl, const Box& box,
                             NodeActionKind kind = NodeActionKind::Control, bool enabled = true,
                             int32_t actionIdx = -1, std::wstring param = {}) {
        SemanticNode node;
        node.automationId = std::move(id);
        node.name = std::move(name);
        node.controlType = ControlType::Button;
        node.bounds = toScreenRectFromActivityCard(snap, box);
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
                          Control::surface, {18.f, 12.f, ActivityLayout::width - 68.f, 52.f},
                          NodeActionKind::AiSessionFocus, true, -1, card.id.substr(11));
        } else if (card.id.starts_with(L"api:") && !card.displayLink.empty()) {
            addCardButton(L"dotisle.extension.apiOpen", L"打开链接：" + cardSummaryText(snap),
                          Control::surface, {18.f, 12.f, ActivityLayout::width - 68.f, 52.f},
                          NodeActionKind::ApiDisplayOpen, true, -1, card.id.substr(4));
        } else if (card.id == L"shelf:main" && !card.shelfTiles.empty()) {
            addCardButton(L"dotisle.shelf.clear", L"清空文件中转站",
                          Control::surface, ActivityLayout::shelfClearBox(ActivityLayout::width),
                          NodeActionKind::ShelfClear, true);
        }

        const unsigned btnCount = static_cast<unsigned>(
            std::min<std::size_t>(card.buttons.size(), static_cast<std::size_t>(kMaxExtensionButtons)));
        for (unsigned i = 0; i < btnCount; ++i) {
            const auto& btn = card.buttons[i];
            const Control ctrl = extensionButtonControl(i);
            const Box box = extensionButtonBox(ActivityLayout::width, ActivityLayout::height, i, btnCount);
            std::wstring autoId = L"dotisle.extension.btn." + std::to_wstring(i);
            std::wstring label = !btn.label.empty() ? btn.label : (!btn.id.empty() ? btn.id : (L"操作 " + std::to_wstring(i + 1)));
            addCardButton(std::move(autoId), std::move(label), ctrl, box,
                          NodeActionKind::Control, btn.enabled, static_cast<int32_t>(i),
                          pluginActionKey(card, ctrl));
        }
    } else if (card.card == Card::timer) {
        if (!card.primary.empty()) {
            const auto btns = ActivityLayout::timerButtons(ActivityLayout::width, ActivityLayout::height);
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
                      ActivityLayout::todoNewBox(ActivityLayout::width));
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
                    snap, {18.f, 40.f + static_cast<float>(row) * 32.f, ActivityLayout::width - 36.f, 32.f});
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
                      ActivityLayout::todoFooterBox(ActivityLayout::width, ActivityLayout::height));
    } else if (card.card == Card::clock) {
        const auto btns = ActivityLayout::residentButtons(ActivityLayout::width, ActivityLayout::height);
        addCardButton(L"dotisle.resident.focus", L"开始番茄钟", btns[0].first, btns[0].second);
        addCardButton(L"dotisle.resident.todo", L"新建待办", btns[1].first, btns[1].second);
        addCardButton(L"dotisle.resident.center", L"设置中心", btns[2].first, btns[2].second);
    } else if (card.card == Card::quota || card.card == Card::calendar) {
        const auto btns = ActivityLayout::quotaButtons(ActivityLayout::width, ActivityLayout::height);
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
                  ActivityLayout::closeBox(ActivityLayout::width));
}

}  // namespace detail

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

    // 1. 隐藏微条或隐藏迷你条状态：仅暴露“展开灵动岛”按钮
    if (snap.hiddenStrip || snap.hiddenMini) {
        SemanticNode expand;
        expand.automationId = L"dotisle.action.expand";
        expand.name = L"展开灵动岛";
        expand.controlType = ControlType::Button;
        expand.bounds = tree.root.bounds;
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

    // 4. 折叠态（tier == 0）：暴露主胶囊展开按钮，以及可选双岛切换卫星按钮
    {
        SemanticNode expand;
        expand.automationId = L"dotisle.action.expand";
        expand.name = L"展开灵动岛：" + summary;
        expand.controlType = ControlType::Button;
        expand.bounds = detail::toScreenRectFromCanvas(
            snap, frameLeftDip, static_cast<double>(snap.framePosYDip),
            static_cast<double>(snap.frameWidthDip), static_cast<double>(snap.frameHeightDip));
        expand.actionKind = NodeActionKind::ExpandIsland;
        expand.control = Control::surface;
        expand.enabled = true;
        expand.focusable = true;
        expand.invokable = true;
        detail::appendNode(tree, std::move(expand));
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

}  // namespace island::accessibility
