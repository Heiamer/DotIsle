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
                                 std::unordered_set<std::int32_t>& usedIds) {
    UiaControlNode node{};
    node.runtimeId = allocateUniqueRuntimeId(item.id, usedIds);
    node.id = item.id;
    node.name = item.title;
    node.helpText = item.subtitle;
    node.bounds = item.rect;
    node.scrollable = item.scrollable;
    node.isOffscreen = isOffscreenItem(layout, item);
    node.isFocused = !state.focusedId.empty() && (state.focusedId == item.id);

    const std::string loc = i18n::resolveLocale(state.store.settings().language);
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
        snapshot.nodes.push_back(buildNodeFromItem(layout, state, item, usedIds));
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
