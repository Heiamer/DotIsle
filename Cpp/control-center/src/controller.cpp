#include "cc/controller.h"

#include <algorithm>
#include <cmath>

namespace dotisle::cc {

Controller::Controller(ControlCenterState& state, ControllerCallbacks callbacks)
    : state_(state), callbacks_(std::move(callbacks)) {}

LayoutTree Controller::layout() const {
    const auto theme = makeTheme(state_.themeMode);
    return computeLayout(state_, theme);
}

void Controller::setViewport(float width, float height) {
    state_.viewportWidth = std::max(640.0f, width);
    state_.viewportHeight = std::max(480.0f, height);
    const auto tree = layout();
    clampScroll(tree);
}

void Controller::clampScroll(const LayoutTree& tree) {
    state_.maxScrollY = std::max(0.0f, tree.contentTotalHeight - tree.viewportHeight);
    state_.scrollOffsetY = std::clamp(state_.scrollOffsetY, 0.0f, state_.maxScrollY);
}

const LayoutItem* Controller::hitTest(const LayoutTree& tree, float x, float y) const {
    // Reverse order so top-most children (e.g. buttons inside cards) win over container cards
    for (auto it = tree.items.rbegin(); it != tree.items.rend(); ++it) {
        if (!it->interactive) continue;
        if (it->scrollable && !tree.contentViewportRect.contains(x, y)) continue;
        if (it->rect.contains(x, y)) return &(*it);
    }
    return nullptr;
}

void Controller::emitSetting(std::string_view key, const JsonValue& value) {
    state_.store.syncToRaw();
    if (callbacks_.onSettingChanged) {
        callbacks_.onSettingChanged(key, value);
    }
}

void Controller::emitAction(std::string_view command) {
    if (callbacks_.onActionCommand) {
        callbacks_.onActionCommand(command);
    }
}

bool Controller::updateSliderFromX(const LayoutItem& slider, float x) {
    if (slider.rect.w <= 1.0f) return false;
    const float t = std::clamp((x - slider.rect.x) / slider.rect.w, 0.0f, 1.0f);
    const int nextVal = static_cast<int>(std::lround(slider.minValue + t * (slider.maxValue - slider.minValue)));
    auto& s = state_.store.settings();

    if (slider.id == "slider_opacity" && s.islandOpacity != nextVal) {
        s.islandOpacity = nextVal;
        emitSetting("IslandOpacity", nextVal);
        return true;
    }
    if (slider.id == "slider_width" && s.compactWidth != nextVal) {
        s.compactWidth = nextVal;
        emitSetting("CompactWidth", nextVal);
        return true;
    }
    if (slider.id == "slider_radius" && s.capsuleCornerRadius != nextVal) {
        s.capsuleCornerRadius = nextVal;
        emitSetting("CapsuleCornerRadius", nextVal);
        return true;
    }
    if (slider.id == "slider_fontsize" && s.fontSize != nextVal) {
        s.fontSize = nextVal;
        emitSetting("FontSize", nextVal);
        return true;
    }
    return false;
}

bool Controller::activateItem(const LayoutItem& item, float clickX) {
    auto& s = state_.store.settings();

    // Navigation items
    if (item.id == "nav_overview") { state_.activePage = PageId::Overview; state_.scrollOffsetY = 0.0f; return true; }
    if (item.id == "nav_island_core" || item.id == "jump_island_core") {
        state_.activePage = PageId::IslandCore;
        state_.scrollOffsetY = 0.0f;
        return true;
    }
    if (item.id == "nav_widgets") { state_.activePage = PageId::Widgets; state_.scrollOffsetY = 0.0f; return true; }
    if (item.id == "nav_appearance") { state_.activePage = PageId::Appearance; state_.scrollOffsetY = 0.0f; return true; }
    if (item.id == "nav_integrations") { state_.activePage = PageId::Integrations; state_.scrollOffsetY = 0.0f; return true; }
    if (item.id == "nav_system") { state_.activePage = PageId::System; state_.scrollOffsetY = 0.0f; return true; }

    // Theme switcher
    if (item.id == "theme_switcher") {
        const bool rightHalf = (clickX >= item.rect.x + item.rect.w * 0.5f);
        const ThemeMode next = rightHalf ? ThemeMode::Dark : ThemeMode::Light;
        if (state_.themeMode != next) {
            state_.themeMode = next;
            s.settingsTheme = (next == ThemeMode::Dark) ? "Dark" : "Light";
            emitSetting("SettingsTheme", s.settingsTheme);
            return true;
        }
        return false;
    }

    // Hero / preview actions
    if (item.id == "hero_toggle_expand" || item.id == "strip_toggle_expand") {
        state_.live.expanded = !state_.live.expanded;
        emitAction(state_.live.expanded ? "expand" : "collapse");
        return true;
    }
    if (item.id == "hero_toggle_visible" || item.id == "tile_island_visible") {
        state_.live.islandVisible = !state_.live.islandVisible;
        emitAction("toggleVisibility");
        return true;
    }

    // Quick toggle tiles & switches
    if (item.id == "tile_always_on_top") {
        s.alwaysOnTop = !s.alwaysOnTop;
        emitSetting("AlwaysOnTop", s.alwaysOnTop);
        return true;
    }
    if (item.id == "tile_hide_fullscreen" || item.id == "sw_hide_fullscreen") {
        s.hideWhenFullscreen = !s.hideWhenFullscreen;
        emitSetting("HideIslandWhenFullscreen", s.hideWhenFullscreen);
        return true;
    }
    if (item.id == "tile_animation") {
        s.animation = !s.animation;
        emitSetting("Animation", s.animation);
        return true;
    }
    if (item.id == "sw_hover_expand") {
        s.hoverExpand = !s.hoverExpand;
        emitSetting("HoverExpand", s.hoverExpand);
        return true;
    }
    if (item.id == "sw_click_expand") {
        s.clickAnywhereExpand = !s.clickAnywhereExpand;
        emitSetting("ClickAnywhereExpand", s.clickAnywhereExpand);
        return true;
    }
    if (item.id == "sw_hide_paused") {
        s.hideWhenPaused = !s.hideWhenPaused;
        emitSetting("HideWhenPaused", s.hideWhenPaused);
        return true;
    }
    if (item.id == "sw_translation") {
        s.translation = !s.translation;
        emitSetting("Translation", s.translation);
        return true;
    }
    if (item.id == "sw_word_hl") {
        s.wordHighlight = !s.wordHighlight;
        emitSetting("WordHighlight", s.wordHighlight);
        return true;
    }
    if (item.id == "sw_zh_twoline") {
        s.chineseTwoLine = !s.chineseTwoLine;
        emitSetting("ChineseTwoLine", s.chineseTwoLine);
        return true;
    }
    if (item.id == "sw_reduce_motion") {
        s.reduceMotion = !s.reduceMotion;
        emitSetting("ReduceMotionEnabled", s.reduceMotion);
        return true;
    }

    // Segmented dock selector
    if (item.id == "seg_dock_mode" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = static_cast<int>(rel * static_cast<float>(item.options.size()));
        const char* modes[] = {"Top", "Side", "Taskbar"};
        const std::string nextMode = modes[std::clamp(idx, 0, 2)];
        if (s.dockMode != nextMode) {
            s.dockMode = nextMode;
            emitSetting("dockMode", s.dockMode);
            return true;
        }
        return false;
    }

    // Material cards
    if (item.kind == LayoutItemKind::MaterialCard && !item.materialId.empty()) {
        if (s.islandMaterial != item.materialId) {
            s.islandMaterial = item.materialId;
            emitSetting("IslandMaterial", s.islandMaterial);
            return true;
        }
        return false;
    }

    return false;
}

bool Controller::onPointerMove(float x, float y) {
    const auto tree = layout();
    if (!state_.draggingSliderId.empty()) {
        if (const auto* sl = tree.findById(state_.draggingSliderId)) {
            return updateSliderFromX(*sl, x);
        }
    }
    const auto* hit = hitTest(tree, x, y);
    const std::string nextHover = hit ? hit->id : std::string{};
    if (nextHover != state_.hoveredId) {
        state_.hoveredId = nextHover;
        return true;
    }
    return false;
}

bool Controller::onPointerDown(float x, float y) {
    const auto tree = layout();
    const auto* hit = hitTest(tree, x, y);
    if (!hit) {
        state_.pressedId.clear();
        return false;
    }
    state_.pressedId = hit->id;
    state_.focusedId = hit->id;
    if (hit->kind == LayoutItemKind::ThickSlider) {
        state_.draggingSliderId = hit->id;
        return updateSliderFromX(*hit, x);
    }
    return true;
}

bool Controller::onPointerUp(float x, float y) {
    const auto tree = layout();
    if (!state_.draggingSliderId.empty()) {
        const auto* sl = tree.findById(state_.draggingSliderId);
        bool changed = sl ? updateSliderFromX(*sl, x) : false;
        state_.draggingSliderId.clear();
        state_.pressedId.clear();
        return changed || true;
    }
    const std::string pressed = state_.pressedId;
    state_.pressedId.clear();
    if (pressed.empty()) return false;
    const auto* hit = hitTest(tree, x, y);
    if (hit && hit->id == pressed) {
        return activateItem(*hit, x);
    }
    return true;
}

bool Controller::onWheel(float deltaY) {
    const auto tree = layout();
    const float prev = state_.scrollOffsetY;
    state_.scrollOffsetY += deltaY;
    clampScroll(tree);
    return std::abs(state_.scrollOffsetY - prev) > 0.01f;
}

bool Controller::onKeyDown(KeyCode key) {
    const auto tree = layout();
    if (key == KeyCode::PageDown) return onWheel(160.0f);
    if (key == KeyCode::PageUp) return onWheel(-160.0f);

    std::vector<const LayoutItem*> focusable;
    for (const auto& item : tree.items) {
        if (item.interactive) focusable.push_back(&item);
    }
    if (focusable.empty()) return false;

    std::size_t currentIdx = 0;
    bool found = false;
    for (std::size_t i = 0; i < focusable.size(); ++i) {
        if (focusable[i]->id == state_.focusedId) {
            currentIdx = i;
            found = true;
            break;
        }
    }

    if (key == KeyCode::Tab || key == KeyCode::Down) {
        currentIdx = found ? ((currentIdx + 1) % focusable.size()) : 0;
        state_.focusedId = focusable[currentIdx]->id;
        return true;
    }
    if (key == KeyCode::Up) {
        currentIdx = found ? ((currentIdx + focusable.size() - 1) % focusable.size()) : 0;
        state_.focusedId = focusable[currentIdx]->id;
        return true;
    }

    const LayoutItem* current = focusable[currentIdx];
    if (key == KeyCode::Left || key == KeyCode::Right) {
        const float dir = (key == KeyCode::Right) ? 1.0f : -1.0f;
        if (current->kind == LayoutItemKind::ThickSlider) {
            const float step = std::max(1.0f, (current->maxValue - current->minValue) * 0.05f);
            const float norm = (std::clamp(current->value + dir * step, current->minValue, current->maxValue) -
                                current->minValue) /
                               std::max(1.0f, current->maxValue - current->minValue);
            return updateSliderFromX(*current, current->rect.x + norm * current->rect.w);
        }
        if (current->id == "theme_switcher") {
            return activateItem(*current, key == KeyCode::Right ? current->rect.right() - 2.0f : current->rect.x + 2.0f);
        }
        if (current->id == "seg_dock_mode" && !current->options.empty()) {
            const int next = std::clamp(current->selectedIndex + static_cast<int>(dir), 0,
                                        static_cast<int>(current->options.size()) - 1);
            const float segW = current->rect.w / static_cast<float>(current->options.size());
            return activateItem(*current, current->rect.x + segW * (static_cast<float>(next) + 0.5f));
        }
        return false;
    }

    if (key == KeyCode::Enter || key == KeyCode::Space) {
        if (current->id == "theme_switcher") {
            const bool toDark = (state_.themeMode == ThemeMode::Light);
            return activateItem(*current, toDark ? current->rect.right() - 2.0f : current->rect.x + 2.0f);
        }
        return activateItem(*current, current->rect.x + current->rect.w * 0.5f);
    }

    return false;
}

} // namespace dotisle::cc
