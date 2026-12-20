#include "cc/uia_tree.h"

#include "cc/i18n.h"
#include "cc/system_model.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace dotisle::cc {

namespace {

bool isOffscreenItem(const LayoutTree& layout, const LayoutItem& item) noexcept {
    if (!item.scrollable) return false;
    if (layout.contentViewportRect.h <= 0.0f) return false;
    return item.rect.bottom() <= layout.contentViewportRect.y || item.rect.y >= layout.contentViewportRect.bottom();
}

std::string joinNonEmpty(std::string_view a, std::string_view b, std::string_view sep = " · ") {
    if (a.empty()) return std::string(b);
    if (b.empty()) return std::string(a);
    std::string out;
    out.reserve(a.size() + sep.size() + b.size());
    out.append(a);
    out.append(sep);
    out.append(b);
    return out;
}

std::string selectedOptionText(const LayoutItem& item) {
    if (item.options.empty()) return item.valueText;
    if (item.selectedIndex >= 0 && static_cast<std::size_t>(item.selectedIndex) < item.options.size()) {
        return item.options[static_cast<std::size_t>(item.selectedIndex)];
    }
    return item.options.front();
}

std::int32_t allocateUniqueRuntimeId(std::string_view id, std::unordered_set<std::int32_t>& usedIds) {
    std::int32_t candidate = computeUiaRuntimeId(id);
    while (usedIds.contains(candidate)) {
        candidate = (candidate == 0x7FFFFFFF) ? 1 : (candidate + 1);
    }
    usedIds.insert(candidate);
    return candidate;
}

UiaControlNode buildNodeFromItem(const LayoutTree& layout, const ControlCenterState& state, const LayoutItem& item,
                                 std::string_view loc, std::unordered_set<std::int32_t>& usedIds) {
    UiaControlNode node{};
    node.runtimeId = allocateUniqueRuntimeId(item.id, usedIds);
    node.id = item.id;
    node.name = item.title;
    node.helpText = item.subtitle;
    node.bounds = item.rect;
    node.scrollable = item.scrollable;
    node.isOffscreen = isOffscreenItem(layout, item);
    node.isFocused = !state.focusedId.empty() && (state.focusedId == item.id);

    switch (item.kind) {
    case LayoutItemKind::NavItem:
        node.role = UiaRole::TabItem;
        node.isEnabled = true;
        node.isFocusable = item.interactive;
        node.patterns = kUiaPatternInvoke | kUiaPatternValue;
        node.value = item.active ? i18n::trFor(loc, "cc.uia.selected", "已选中") : item.badge;
        if (!item.badge.empty() && item.active) {
            node.value = joinNonEmpty(i18n::trFor(loc, "cc.uia.selected", "已选中"), item.badge);
        }
        break;

    case LayoutItemKind::SwitchRow:
    case LayoutItemKind::QuickToggleTile:
        node.role = UiaRole::Switch;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.toggleState = item.active ? UiaToggleState::On : UiaToggleState::Off;
        node.value = item.active ? i18n::trFor(loc, "cc.uia.on", "开启") : i18n::trFor(loc, "cc.uia.off", "关闭");
        node.patterns = kUiaPatternToggle | kUiaPatternInvoke;
        break;

    case LayoutItemKind::ThickSlider:
        node.role = UiaRole::Slider;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.rangeValue = static_cast<double>(item.value);
        node.rangeMin = static_cast<double>(item.minValue);
        node.rangeMax = static_cast<double>(item.maxValue);
        node.rangeStep = 1.0;
        node.value =
            !item.valueText.empty() ? item.valueText : std::to_string(static_cast<int>(std::lround(item.value)));
        node.patterns = kUiaPatternRangeValue | kUiaPatternValue;
        break;

    case LayoutItemKind::ThemeSegment:
        node.role = UiaRole::Tab;
        if (node.name.empty()) node.name = i18n::trFor(loc, "cc.uia.theme", "外观主题");
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.value = selectedOptionText(item);
        node.patterns = kUiaPatternInvoke | kUiaPatternValue;
        break;

    case LayoutItemKind::SegmentedControl:
        node.role = UiaRole::Tab;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.value = selectedOptionText(item);
        node.patterns = kUiaPatternInvoke | kUiaPatternValue;
        break;

    case LayoutItemKind::HeroActionButton:
    case LayoutItemKind::SplitButton:
    case LayoutItemKind::WidgetIconButton:
    case LayoutItemKind::JumpCard:
    case LayoutItemKind::HotkeyRow:
        node.role = UiaRole::Button;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.value = !item.valueText.empty() ? item.valueText : item.badge;
        node.patterns = node.value.empty() ? kUiaPatternInvoke : (kUiaPatternInvoke | kUiaPatternValue);
        break;

    case LayoutItemKind::FilterChip:
        if (item.id.starts_with("btn_")) {
            node.role = UiaRole::Button;
            node.isEnabled = item.interactive;
            node.isFocusable = item.interactive;
            node.patterns = kUiaPatternInvoke;
        } else {
            node.role = UiaRole::CheckBox;
            node.isEnabled = item.interactive;
            node.isFocusable = item.interactive;
            node.toggleState = item.active ? UiaToggleState::On : UiaToggleState::Off;
            node.value = item.active ? i18n::trFor(loc, "cc.uia.selected", "已选中")
                                     : i18n::trFor(loc, "cc.uia.unselected", "未选中");
            node.patterns = kUiaPatternToggle | kUiaPatternInvoke;
        }
        break;

    case LayoutItemKind::ColorSwatch:
    case LayoutItemKind::FontOptionCard:
    case LayoutItemKind::MaterialCard:
        node.role = UiaRole::CheckBox;
        if (node.name.empty() && !item.colorHex.empty()) node.name = item.colorHex;
        if (node.name.empty() && !item.fontFamily.empty()) node.name = item.fontFamily;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.toggleState = item.active ? UiaToggleState::On : UiaToggleState::Off;
        node.value = !item.colorHex.empty() ? item.colorHex
                                            : (item.active ? i18n::trFor(loc, "cc.uia.selected", "已选中")
                                                           : i18n::trFor(loc, "cc.uia.unselected", "未选中"));
        node.patterns = kUiaPatternToggle | kUiaPatternInvoke | kUiaPatternValue;
        break;

    case LayoutItemKind::GlobalStatusBanner:
    case LayoutItemKind::UpdateStatusCard:
        node.role = UiaRole::StatusBar;
        node.isEnabled = true;
        node.isFocusable = false;
        node.isLiveRegion = true;
        node.liveSetting = item.danger ? UiaLiveSetting::Assertive : UiaLiveSetting::Polite;
        node.value = joinNonEmpty(item.title, item.subtitle, "：");
        node.patterns = kUiaPatternValue;
        break;

    case LayoutItemKind::FooterCard:
        node.role = item.interactive ? UiaRole::Button : UiaRole::StatusBar;
        node.isEnabled = true;
        node.isFocusable = item.interactive;
        node.value = !item.valueText.empty() ? item.valueText : joinNonEmpty(item.title, item.subtitle);
        node.patterns = item.interactive ? (kUiaPatternInvoke | kUiaPatternValue) : kUiaPatternValue;
        break;

    case LayoutItemKind::StatusMiniCard:
    case LayoutItemKind::CircularProgressRing:
        node.role = UiaRole::StatusBar;
        node.isEnabled = true;
        node.isFocusable = false;
        node.value = !item.valueText.empty() ? item.valueText : item.subtitle;
        node.patterns = kUiaPatternValue;
        break;

    case LayoutItemKind::BrandHeader:
    case LayoutItemKind::NavSectionLabel:
    case LayoutItemKind::PageHeader:
        node.role = UiaRole::Text;
        node.isEnabled = true;
        node.isFocusable = false;
        node.value = joinNonEmpty(item.subtitle, item.badge);
        node.patterns = node.value.empty() ? kUiaPatternNone : kUiaPatternValue;
        break;

    case LayoutItemKind::ActiveWidgetCard:
    case LayoutItemKind::WidgetGalleryCard:
    case LayoutItemKind::QuotaSourceRow:
    case LayoutItemKind::InboxMessageRow:
    case LayoutItemKind::RoadmapCard:
        node.role = item.interactive ? UiaRole::Button : UiaRole::Group;
        node.isEnabled = true;
        node.isFocusable = item.interactive;
        node.value = !item.valueText.empty() ? item.valueText : item.badge;
        node.patterns = item.interactive ? (kUiaPatternInvoke | kUiaPatternValue) : kUiaPatternValue;
        break;

    case LayoutItemKind::TextInput: {
        const std::string& rawText = !item.title.empty() ? item.title : item.valueText;
        node.role = UiaRole::Edit;
        node.name = !item.placeholder.empty() ? item.placeholder : item.id;
        node.isEnabled = item.interactive;
        node.isFocusable = item.interactive;
        node.isPassword = item.password;
        if (node.helpText.empty()) node.helpText = item.placeholder;
        node.value = item.password ? (rawText.empty() ? std::string{} : std::string{"••••••••"}) : rawText;
        node.patterns = kUiaPatternValue;
        break;
    }

    case LayoutItemKind::BentoCard:
    case LayoutItemKind::HeroPreviewCard:
    case LayoutItemKind::CompactPreviewStrip:
    case LayoutItemKind::AppearanceHeroCard:
    case LayoutItemKind::TypographyPreviewCard:
    case LayoutItemKind::SystemHeroCard:
    case LayoutItemKind::AboutCard:
    case LayoutItemKind::SponsorCard:
        node.role = UiaRole::Group;
        node.isEnabled = true;
        node.isFocusable = false;
        node.value = !item.valueText.empty() ? item.valueText : item.badge;
        node.patterns = node.value.empty() ? kUiaPatternNone : kUiaPatternValue;
        break;
    }

    if (node.name.empty()) {
        node.name = node.id;
    }
    return node;
}

void appendSponsorCardUiaChildren(const LayoutTree& layout, const ControlCenterState& state, const LayoutItem& item,
                                  std::string_view loc, std::unordered_set<std::int32_t>& usedIds,
                                  std::vector<UiaControlNode>& outNodes) {
    const Rect& r = item.rect;
    const float ts = std::clamp(state.textScaleFactor, 1.0f, 2.0f);
    const bool offscreen = isOffscreenItem(layout, item);
    const float innerX = r.x + 18.0f;
    const float innerW = std::max(180.0f, r.w - 36.0f);

    auto optAt = [&](std::size_t idx, std::string_view fallback) -> std::string {
        if (idx < item.options.size() && !item.options[idx].empty()) {
            return item.options[idx];
        }
        return std::string(fallback);
    };

    auto clampToCard = [&](Rect sub) -> Rect {
        const float clampedY = std::clamp(sub.y, r.y, r.bottom());
        const float maxH = std::max(0.0f, r.bottom() - clampedY);
        const float clampedX = std::clamp(sub.x, r.x, r.right());
        const float maxW = std::max(0.0f, r.right() - clampedX);
        return Rect{clampedX, clampedY, std::min(std::max(0.0f, sub.w), maxW), std::min(std::max(0.0f, sub.h), maxH)};
    };

    auto pushChild = [&](std::string suffix, UiaRole role, std::string name, std::string helpText, std::string value,
                         const Rect& bounds) {
        UiaControlNode child{};
        child.id = item.id + suffix;
        child.runtimeId = allocateUniqueRuntimeId(child.id, usedIds);
        child.role = role;
        child.name = name.empty() ? child.id : std::move(name);
        child.helpText = std::move(helpText);
        child.value = std::move(value);
        child.isEnabled = true;
        child.isFocusable = false;
        child.scrollable = item.scrollable;
        child.isOffscreen = offscreen;
        child.patterns = child.value.empty() ? kUiaPatternNone : kUiaPatternValue;
        child.bounds = clampToCard(bounds);
        outNodes.push_back(std::move(child));
    };

    const float headerH = std::ceil(46.0f * ts);
    const Rect headerRect{innerX, r.y + 16.0f, innerW, headerH};
    pushChild("_header", UiaRole::Text, item.title, item.subtitle, item.badge, headerRect);

    const float noteH = std::ceil(38.0f * ts);
    const Rect noteRect{innerX, headerRect.bottom() + 8.0f, innerW, noteH};
    if (!item.valueText.empty()) {
        pushChild("_note", UiaRole::Text, i18n::trFor(loc, "cc.sponsor.note_label", "转账备注提示"), {}, item.valueText,
                  noteRect);
    }

    const bool stacked = (r.w < 500.0f) || (ts >= 1.5f && r.w < 680.0f);
    const float qrStartY = noteRect.bottom() + 12.0f;
    const float qrGap = 14.0f;
    const float qrHeaderH = std::ceil(54.0f * ts);
    const float qrCardH = qrHeaderH + (stacked ? 178.0f : 192.0f);
    const float qrCardW = stacked ? innerW : (innerW - qrGap) * 0.5f;
    const Rect wechatRect{innerX, qrStartY, qrCardW, qrCardH};
    const Rect alipayRect = stacked ? Rect{innerX, wechatRect.bottom() + 12.0f, qrCardW, qrCardH}
                                    : Rect{wechatRect.right() + qrGap, qrStartY, qrCardW, qrCardH};

    pushChild("_wechat", UiaRole::Group, optAt(0, "微信赞赏码"), optAt(1, "打开微信扫一扫"), "WeChat", wechatRect);
    pushChild("_alipay", UiaRole::Group, optAt(2, "支付宝收款码"), optAt(3, "打开支付宝扫一扫"), "Alipay", alipayRect);

    const float wallY = alipayRect.bottom() + 12.0f;
    const float wallH = std::max(64.0f, r.bottom() - wallY - 16.0f);
    const Rect wallRect{innerX, wallY, innerW, wallH};
    std::string donorList;
    for (std::size_t i = 0; i < item.sponsorNames.size(); ++i) {
        if (i > 0) donorList += " · ";
        donorList += item.sponsorNames[i];
    }
    pushChild("_wall", UiaRole::Group, optAt(4, "捐赠名单 · 致谢墙"),
              optAt(5, "感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"), std::move(donorList), wallRect);
}

} // namespace

std::string_view uiaRoleName(UiaRole role) noexcept {
    switch (role) {
    case UiaRole::Window:
        return "Window";
    case UiaRole::Button:
        return "Button";
    case UiaRole::CheckBox:
        return "CheckBox";
    case UiaRole::Switch:
        return "Switch";
    case UiaRole::Slider:
        return "Slider";
    case UiaRole::Tab:
        return "Tab";
    case UiaRole::TabItem:
        return "TabItem";
    case UiaRole::Text:
        return "Text";
    case UiaRole::Edit:
        return "Edit";
    case UiaRole::Group:
        return "Group";
    case UiaRole::StatusBar:
        return "StatusBar";
    }
    return "Group";
}

std::int32_t computeUiaRuntimeId(std::string_view id) noexcept {
    std::uint32_t hash = 2166136261u;
    for (unsigned char ch : id) {
        hash ^= static_cast<std::uint32_t>(ch);
        hash *= 16777619u;
    }
    const std::int32_t positive = static_cast<std::int32_t>(hash & 0x7FFFFFFFu);
    return positive == 0 ? 1 : positive;
}

std::string formatUpdateLiveSummary(const SoftwareUpdateState& update) {
    if (update.phase.empty() || update.phase == "idle") {
        return {};
    }
    const std::string title = updateStatusTitle(update.phase, update.version);
    const std::string detail = updateStatusDetail(update);
    if (update.phase == "downloading" && update.totalBytes > 0) {
        const int pct = static_cast<int>(std::lround(updateProgressFraction(update) * 100.0f));
        return title + "（" + std::to_string(std::clamp(pct, 0, 100)) + "%）";
    }
    return joinNonEmpty(title, detail, "：");
}

UiaTreeSnapshot buildUiaTreeSnapshot(const LayoutTree& layout, const ControlCenterState& state) {
    const std::string loc = i18n::resolveLocale(state.store.settings().language);
    UiaTreeSnapshot snapshot{};
    snapshot.rootName = i18n::trFor(loc, "cc.window.title", "点屿 DotIsle · 控制中心");
    snapshot.rootBounds = Rect{0.0f, 0.0f, layout.viewportWidth, layout.viewportHeight};
    snapshot.contentViewportRect = layout.contentViewportRect;
    snapshot.focusedId = state.focusedId;
    snapshot.systemStatusBanner = state.systemStatusBanner;
    snapshot.systemStatusAssertive = (state.systemStatusBannerSeverity == StatusBannerSeverity::Error);
    snapshot.hotkeyConflictMessage = state.hotkeyConflictMessage;
    snapshot.updateStatusSummary = formatUpdateLiveSummary(state.live.softwareUpdate);
    snapshot.updateStatusAssertive = (state.live.softwareUpdate.phase == "failed");

    std::unordered_set<std::int32_t> usedIds;
    usedIds.reserve(layout.items.size() + 4);
    snapshot.nodes.reserve(layout.items.size() + 2);

    const Rect defaultBannerRect =
        layout.contentViewportRect.w > 0.0f
            ? Rect{layout.contentViewportRect.x, layout.contentViewportRect.y, layout.contentViewportRect.w, 32.0f}
            : Rect{0.0f, 0.0f, layout.viewportWidth, 32.0f};

    for (const auto& item : layout.items) {
        if (item.id.empty()) continue;
        snapshot.nodes.push_back(buildNodeFromItem(layout, state, item, loc, usedIds));
        if (item.kind == LayoutItemKind::SponsorCard) {
            appendSponsorCardUiaChildren(layout, state, item, loc, usedIds, snapshot.nodes);
        }
    }

    if (!state.systemStatusBanner.empty()) {
        UiaControlNode banner{};
        banner.runtimeId = allocateUniqueRuntimeId("live_system_status_banner", usedIds);
        banner.id = "live_system_status_banner";
        banner.name = i18n::trFor(loc, "cc.uia.system_status", "系统状态提示");
        banner.role = UiaRole::StatusBar;
        banner.value = state.systemStatusBanner;
        banner.isEnabled = true;
        banner.isFocusable = false;
        banner.isLiveRegion = true;
        banner.liveSetting = snapshot.systemStatusAssertive ? UiaLiveSetting::Assertive : UiaLiveSetting::Polite;
        banner.patterns = kUiaPatternValue;
        banner.scrollable = false;
        if (const auto* card = layout.findById("card_system_behavior")) {
            banner.bounds = Rect{card->rect.x, card->rect.y, card->rect.w, std::min(card->rect.h, 48.0f)};
        } else {
            banner.bounds = defaultBannerRect;
        }
        snapshot.nodes.push_back(std::move(banner));
    }

    if (!state.hotkeyConflictMessage.empty()) {
        UiaControlNode conflict{};
        conflict.runtimeId = allocateUniqueRuntimeId("live_hotkey_conflict", usedIds);
        conflict.id = "live_hotkey_conflict";
        conflict.name = "快捷键冲突提示";
        conflict.role = UiaRole::StatusBar;
        conflict.value = state.hotkeyConflictMessage;
        conflict.isEnabled = true;
        conflict.isFocusable = false;
        conflict.isLiveRegion = true;
        conflict.liveSetting = UiaLiveSetting::Assertive;
        conflict.patterns = kUiaPatternValue;
        conflict.scrollable = false;
        if (const auto* card = layout.findById("card_system_hotkeys")) {
            conflict.bounds = Rect{card->rect.x, card->rect.y, card->rect.w, std::min(card->rect.h, 48.0f)};
        } else {
            conflict.bounds = defaultBannerRect;
        }
        snapshot.nodes.push_back(std::move(conflict));
    }

    return snapshot;
}

const UiaControlNode* findUiaNodeById(const UiaTreeSnapshot& snapshot, std::string_view id) noexcept {
    if (id.empty()) return nullptr;
    for (const auto& node : snapshot.nodes) {
        if (node.id == id) return &node;
    }
    return nullptr;
}

const UiaControlNode* findFocusedUiaNode(const UiaTreeSnapshot& snapshot) noexcept {
    return findUiaNodeById(snapshot, snapshot.focusedId);
}

const UiaControlNode* hitTestUiaNode(const UiaTreeSnapshot& snapshot, float x, float y) noexcept {
    const UiaControlNode* groupFallback = nullptr;
    for (auto it = snapshot.nodes.rbegin(); it != snapshot.nodes.rend(); ++it) {
        const auto& node = *it;
        if (node.isOffscreen) continue;
        if (node.scrollable && snapshot.contentViewportRect.w > 0.0f && snapshot.contentViewportRect.h > 0.0f &&
            !snapshot.contentViewportRect.contains(x, y)) {
            continue;
        }
        if (!node.bounds.contains(x, y)) continue;
        if (node.role != UiaRole::Group) {
            return &node;
        }
        if (!groupFallback) {
            groupFallback = &node;
        }
    }
    return groupFallback;
}

std::vector<UiaLiveAnnouncement> diffLiveRegionAnnouncements(const UiaTreeSnapshot& previous,
                                                             const UiaTreeSnapshot& current) {
    std::vector<UiaLiveAnnouncement> out;
    if (!current.systemStatusBanner.empty() && current.systemStatusBanner != previous.systemStatusBanner) {
        out.push_back(UiaLiveAnnouncement{
            "system_status",
            current.systemStatusBanner,
            "live_system_status_banner",
            current.systemStatusAssertive,
        });
    }
    if (!current.hotkeyConflictMessage.empty() && current.hotkeyConflictMessage != previous.hotkeyConflictMessage) {
        out.push_back(UiaLiveAnnouncement{
            "hotkey_conflict",
            "快捷键冲突：" + current.hotkeyConflictMessage,
            "live_hotkey_conflict",
            true,
        });
    }
    if (!current.updateStatusSummary.empty() && current.updateStatusSummary != previous.updateStatusSummary) {
        out.push_back(UiaLiveAnnouncement{
            "software_update",
            current.updateStatusSummary,
            "card_sys_update_status",
            current.updateStatusAssertive,
        });
    }
    return out;
}

std::vector<UiaLiveAnnouncement> UiaLiveRegionTracker::update(const UiaTreeSnapshot& current) {
    if (!initialized_) {
        initialized_ = true;
        lastSystemStatus_ = current.systemStatusBanner;
        lastHotkeyConflict_ = current.hotkeyConflictMessage;
        lastUpdateSummary_ = current.updateStatusSummary;
        return {};
    }

    std::vector<UiaLiveAnnouncement> out;
    if (!current.systemStatusBanner.empty() && current.systemStatusBanner != lastSystemStatus_) {
        lastSystemStatus_ = current.systemStatusBanner;
        out.push_back(UiaLiveAnnouncement{
            "system_status",
            current.systemStatusBanner,
            "live_system_status_banner",
            current.systemStatusAssertive,
        });
    }
    if (!current.hotkeyConflictMessage.empty() && current.hotkeyConflictMessage != lastHotkeyConflict_) {
        lastHotkeyConflict_ = current.hotkeyConflictMessage;
        out.push_back(UiaLiveAnnouncement{
            "hotkey_conflict",
            "快捷键冲突：" + current.hotkeyConflictMessage,
            "live_hotkey_conflict",
            true,
        });
    }
    if (!current.updateStatusSummary.empty() && current.updateStatusSummary != lastUpdateSummary_) {
        lastUpdateSummary_ = current.updateStatusSummary;
        out.push_back(UiaLiveAnnouncement{
            "software_update",
            current.updateStatusSummary,
            "card_sys_update_status",
            current.updateStatusAssertive,
        });
    }
    return out;
}

void UiaLiveRegionTracker::reset() noexcept {
    initialized_ = false;
    lastSystemStatus_.clear();
    lastHotkeyConflict_.clear();
    lastUpdateSummary_.clear();
}

} // namespace dotisle::cc
