#include "center/ui_primitives.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dotisle::center {

namespace {

float approach(float current, float target, float speed, float dt, bool instant) noexcept {
    if (instant) return target;
    const float factor = 1.f - std::exp(-speed * std::clamp(dt, 0.f, 0.1f));
    const float next = current + (target - current) * factor;
    return std::abs(target - next) < 0.002f ? target : next;
}

float estimateTextWidth(std::string_view text, float fontSize) noexcept {
    // Portable glyph-width estimate for intrinsic sizing (accounts for CJK wide chars).
    float units = 0.f;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if ((c & 0x80u) == 0u) {
            units += 0.56f;
            i += 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            units += 0.65f;
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            units += 1.02f; // CJK ideographs
            i += 3;
        } else {
            units += 1.05f;
            i += 4;
        }
    }
    return units * fontSize;
}

std::string formatSliderReadout(double value, std::string_view unit) {
    char buf[48];
    if (std::abs(value - std::round(value)) < 0.01) {
        std::snprintf(buf, sizeof(buf), "%.0f", std::round(value));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f", value);
    }
    std::string out(buf);
    if (!unit.empty()) {
        out.push_back(' ');
        out.append(unit);
    }
    return out;
}

Widget* findRecursive(Widget* node, std::string_view id) noexcept {
    if (!node) return nullptr;
    if (!id.empty() && node->id == id) return node;
    for (const auto& child : node->children) {
        if (auto* found = findRecursive(child.get(), id)) return found;
    }
    return nullptr;
}

void collectFocusable(Widget* node, std::vector<Widget*>& out) {
    if (!node) return;
    if (node->focusable && node->enabled) out.push_back(node);
    for (const auto& child : node->children) {
        collectFocusable(child.get(), out);
    }
}

void collectScrollViewport(const std::shared_ptr<Widget>& node, std::shared_ptr<Widget>& out) {
    if (!node || out) return;
    if (node->kind == WidgetKind::ScrollViewport) {
        out = node;
        return;
    }
    for (const auto& child : node->children) {
        collectScrollViewport(child, out);
    }
}

} // namespace

void UiTree::layout(float viewportWidth, float viewportHeight) {
    if (!root) return;
    root->layout->setWidth(viewportWidth);
    root->layout->setHeight(viewportHeight);
    root->layout->calculateLayout(viewportWidth, viewportHeight);

    scrollViewport.reset();
    collectScrollViewport(root, scrollViewport);

    // Measure full unconstrained content height inside the scroll viewport
    if (scrollViewport && !scrollViewport->children.empty()) {
        const float svWidth = scrollViewport->layout->layoutWidth();
        const float svHeight = scrollViewport->layout->layoutHeight();
        auto& content = scrollViewport->children.front();
        content->layout->setWidth(svWidth);
        content->layout->setHeightAuto();
        content->layout->calculateLayout(svWidth, yoga::kUndefined);
        scrollViewport->contentHeight = content->layout->layoutHeight();
        maxScrollY = std::max(0.f, scrollViewport->contentHeight - svHeight);
        scrollY = std::clamp(scrollY, 0.f, maxScrollY);
        targetScrollY = std::clamp(targetScrollY, 0.f, maxScrollY);
    } else {
        maxScrollY = 0.f;
        scrollY = 0.f;
        targetScrollY = 0.f;
    }

    focusOrder.clear();
    computeBoundsRecursive(root.get(), 0.f, 0.f, false);
    collectFocusable(root.get(), focusOrder);
}

void UiTree::computeBoundsRecursive(Widget* node, float originX, float originY, bool insideScroll) {
    if (!node) return;
    node->bounds = node->layout->layoutRect(originX, originY);
    const float childOriginX = node->bounds.x;
    const float childOriginY = node->bounds.y - (node->kind == WidgetKind::ScrollViewport ? scrollY : 0.f);
    const bool nextInsideScroll = insideScroll || (node->kind == WidgetKind::ScrollViewport);
    for (const auto& child : node->children) {
        computeBoundsRecursive(child.get(), childOriginX, childOriginY, nextInsideScroll);
    }
}

void UiTree::syncAnimationTargets(const Theme& theme) {
    auto walk = [&](auto&& self, Widget* node) -> void {
        if (!node) return;
        if (!node->id.empty()) {
            auto& st = anims[node->id];
            if (!st.initialized || theme.motion.reducedMotion) {
                st.togglePos = node->checked ? 1.f : 0.f;
                st.segmentPos = static_cast<float>(std::max(0, node->selectedIndex));
                st.initialized = true;
            }
        }
        for (const auto& child : node->children) {
            self(self, child.get());
        }
    };
    walk(walk, root.get());
}

bool UiTree::tickAnimations(float dtSeconds, const Theme& theme) {
    bool dirty = false;
    const bool instant = theme.motion.reducedMotion;

    if (std::abs(scrollY - targetScrollY) > 0.1f) {
        scrollY = approach(scrollY, targetScrollY, theme.motion.scrollSmoothing, dtSeconds, instant);
        if (root) {
            computeBoundsRecursive(root.get(), 0.f, 0.f, false);
        }
        dirty = true;
    }

    auto walk = [&](auto&& self, Widget* node) -> void {
        if (!node) return;
        if (!node->id.empty() && (node->focusable || node->kind == WidgetKind::Card)) {
            auto& st = anims[node->id];
            if (!st.initialized) {
                st.togglePos = node->checked ? 1.f : 0.f;
                st.segmentPos = static_cast<float>(std::max(0, node->selectedIndex));
                st.initialized = true;
            }
            const float hoverTarget = (hoveredId == node->id && node->enabled) ? 1.f : 0.f;
            const float pressTarget = (pressedId == node->id && node->enabled) ? 1.f : 0.f;
            const float toggleTarget = node->checked ? 1.f : 0.f;
            const float segTarget = static_cast<float>(std::max(0, node->selectedIndex));

            const float nextHover = approach(st.hover, hoverTarget, theme.motion.hoverSpeed, dtSeconds, instant);
            const float nextPress = approach(st.press, pressTarget, theme.motion.pressSpeed, dtSeconds, instant);
            const float nextToggle = approach(st.togglePos, toggleTarget, theme.motion.switchSpeed, dtSeconds, instant);
            const float nextSeg = approach(st.segmentPos, segTarget, theme.motion.switchSpeed, dtSeconds, instant);

            if (nextHover != st.hover || nextPress != st.press || nextToggle != st.togglePos || nextSeg != st.segmentPos) {
                st.hover = nextHover;
                st.press = nextPress;
                st.togglePos = nextToggle;
                st.segmentPos = nextSeg;
                dirty = true;
            }
        }
        for (const auto& child : node->children) {
            self(self, child.get());
        }
    };
    walk(walk, root.get());
    return dirty;
}

Widget* UiTree::findById(std::string_view id) const noexcept {
    return findRecursive(root.get(), id);
}

Widget* UiTree::hitTest(float x, float y) const noexcept {
    return hitTestRecursive(root.get(), x, y, nullptr);
}

Widget* UiTree::hitTestRecursive(Widget* node, float x, float y, const yoga::Rect* clipRect) const noexcept {
    if (!node) return nullptr;
    if (clipRect && !clipRect->contains(x, y)) return nullptr;
    if (!node->bounds.contains(x, y)) return nullptr;

    const yoga::Rect* nextClip = (node->kind == WidgetKind::ScrollViewport) ? &node->bounds : clipRect;
    for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) {
        if (auto* hit = hitTestRecursive(it->get(), x, y, nextClip)) {
            return hit;
        }
    }
    if (node->focusable && node->enabled) {
        return node;
    }
    return nullptr;
}

float UiTree::sliderFraction(const Widget& slider) const noexcept {
    const double span = slider.sliderMax - slider.sliderMin;
    if (span <= 0.0) return 0.f;
    return static_cast<float>(std::clamp((slider.sliderValue - slider.sliderMin) / span, 0.0, 1.0));
}

void UiTree::applySliderFromX(Widget* slider, float x) {
    if (!slider || slider->kind != WidgetKind::SliderRow) return;
    const float trackLeft = slider->bounds.x + 2.f;
    const float trackWidth = std::max(1.f, slider->bounds.width - 4.f);
    const double ratio = std::clamp(static_cast<double>((x - trackLeft) / trackWidth), 0.0, 1.0);
    const double raw = slider->sliderMin + ratio * (slider->sliderMax - slider->sliderMin);
    const double step = slider->sliderStep > 0.0 ? slider->sliderStep : 1.0;
    const double snapped = std::clamp(std::round(raw / step) * step, slider->sliderMin, slider->sliderMax);
    if (std::abs(snapped - slider->sliderValue) > 1e-6) {
        slider->sliderValue = snapped;
        slider->valueText = formatSliderReadout(snapped, slider->sliderUnit);
        if (slider->onSlide) slider->onSlide(snapped);
    }
}

bool UiTree::onPointerMove(float x, float y) {
    if (!draggingSliderId.empty()) {
        if (auto* slider = findById(draggingSliderId)) {
            applySliderFromX(slider, x);
            return true;
        }
    }
    Widget* hit = hitTest(x, y);
    const std::string nextHover = hit ? hit->id : std::string{};
    if (nextHover != hoveredId) {
        hoveredId = nextHover;
        return true;
    }
    return false;
}

bool UiTree::onPointerDown(float x, float y) {
    Widget* hit = hitTest(x, y);
    if (!hit) {
        if (!pressedId.empty() || !focusedId.empty()) {
            pressedId.clear();
            focusedId.clear();
            return true;
        }
        return false;
    }
    pressedId = hit->id;
    focusedId = hit->id;
    if (hit->kind == WidgetKind::SliderRow) {
        draggingSliderId = hit->id;
        applySliderFromX(hit, x);
    }
    return true;
}

bool UiTree::onPointerUp(float x, float y) {
    const std::string wasPressed = pressedId;
    const bool wasDragging = !draggingSliderId.empty();
    pressedId.clear();
    draggingSliderId.clear();

    if (wasDragging) return true;
    if (wasPressed.empty()) return false;

    Widget* hit = hitTest(x, y);
    if (!hit || hit->id != wasPressed || !hit->enabled) {
        return true;
    }

    switch (hit->kind) {
    case WidgetKind::NavItem:
    case WidgetKind::Button:
        if (hit->onClick) hit->onClick();
        break;
    case WidgetKind::SwitchRow:
        hit->checked = !hit->checked;
        if (hit->onToggle) hit->onToggle(hit->checked);
        break;
    case WidgetKind::SegmentedControl:
        if (!hit->options.empty()) {
            // Segmented track sits in the bottom 38dp of the SegmentedControl widget
            const float trackLeft = hit->bounds.x;
            const float trackW = std::max(1.f, hit->bounds.width);
            const float rel = std::clamp((x - trackLeft) / trackW, 0.f, 0.9999f);
            const int idx = static_cast<int>(rel * static_cast<float>(hit->options.size()));
            if (idx != hit->selectedIndex) {
                hit->selectedIndex = idx;
                if (hit->onSelect) hit->onSelect(idx);
            }
        }
        break;
    default:
        break;
    }
    return true;
}

bool UiTree::onPointerLeave() {
    if (hoveredId.empty() && pressedId.empty()) return false;
    hoveredId.clear();
    if (draggingSliderId.empty()) pressedId.clear();
    return true;
}

bool UiTree::onWheel(float x, float y, float deltaY) {
    if (!scrollViewport || maxScrollY <= 0.f) return false;
    if (!scrollViewport->bounds.contains(x, y)) return false;
    const float next = std::clamp(targetScrollY - deltaY, 0.f, maxScrollY);
    if (std::abs(next - targetScrollY) < 0.01f) return false;
    targetScrollY = next;
    return true;
}

bool UiTree::onKeyDown(KeyCode key, bool shiftHeld) {
    if (key == KeyCode::Escape) {
        if (!focusedId.empty()) {
            focusedId.clear();
            return true;
        }
        return false;
    }
    if (key == KeyCode::Tab && !focusOrder.empty()) {
        int currentIdx = -1;
        for (size_t i = 0; i < focusOrder.size(); ++i) {
            if (focusOrder[i]->id == focusedId) {
                currentIdx = static_cast<int>(i);
                break;
            }
        }
        const int count = static_cast<int>(focusOrder.size());
        const int nextIdx = shiftHeld
            ? (currentIdx <= 0 ? count - 1 : currentIdx - 1)
            : ((currentIdx + 1) % count);
        focusedId = focusOrder[static_cast<size_t>(nextIdx)]->id;
        return true;
    }

    Widget* focused = findById(focusedId);
    if (!focused || !focused->enabled) return false;

    if (key == KeyCode::Enter || key == KeyCode::Space) {
        if (focused->kind == WidgetKind::NavItem || focused->kind == WidgetKind::Button) {
            if (focused->onClick) focused->onClick();
            return true;
        }
        if (focused->kind == WidgetKind::SwitchRow) {
            focused->checked = !focused->checked;
            if (focused->onToggle) focused->onToggle(focused->checked);
            return true;
        }
    }

    if (key == KeyCode::Left || key == KeyCode::Right) {
        const int dir = (key == KeyCode::Right) ? 1 : -1;
        if (focused->kind == WidgetKind::SegmentedControl && !focused->options.empty()) {
            const int count = static_cast<int>(focused->options.size());
            const int next = std::clamp(focused->selectedIndex + dir, 0, count - 1);
            if (next != focused->selectedIndex) {
                focused->selectedIndex = next;
                if (focused->onSelect) focused->onSelect(next);
                return true;
            }
        } else if (focused->kind == WidgetKind::SliderRow) {
            const double step = focused->sliderStep > 0.0 ? focused->sliderStep : 1.0;
            const double next = std::clamp(focused->sliderValue + static_cast<double>(dir) * step,
                                           focused->sliderMin, focused->sliderMax);
            if (std::abs(next - focused->sliderValue) > 1e-6) {
                focused->sliderValue = next;
                focused->valueText = formatSliderReadout(next, focused->sliderUnit);
                if (focused->onSlide) focused->onSlide(next);
                return true;
            }
        }
    }

    if ((key == KeyCode::Up || key == KeyCode::Down) && focused->kind == WidgetKind::NavItem) {
        std::vector<Widget*> navs;
        for (Widget* w : focusOrder) {
            if (w->kind == WidgetKind::NavItem) navs.push_back(w);
        }
        for (size_t i = 0; i < navs.size(); ++i) {
            if (navs[i] == focused) {
                const int dir = (key == KeyCode::Down) ? 1 : -1;
                const int next = std::clamp(static_cast<int>(i) + dir, 0, static_cast<int>(navs.size()) - 1);
                if (next != static_cast<int>(i)) {
                    focusedId = navs[static_cast<size_t>(next)]->id;
                    if (navs[static_cast<size_t>(next)]->onClick) navs[static_cast<size_t>(next)]->onClick();
                    return true;
                }
                break;
            }
        }
    }

    return false;
}

namespace ui {

std::shared_ptr<Widget> makeContainer(std::string id, yoga::FlexDirection dir, float gap) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::Container;
    w->layout->setFlexDirection(dir);
    w->layout->setGap(gap);
    return w;
}

std::shared_ptr<Widget> makeSidebar(std::string id, float width) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::Sidebar;
    w->layout->setWidth(width);
    w->layout->setFlexDirection(yoga::FlexDirection::Column);
    w->layout->setPadding(yoga::Edge::Horizontal, 14.f);
    w->layout->setPadding(yoga::Edge::Vertical, 18.f);
    w->layout->setGap(6.f);
    return w;
}

std::shared_ptr<Widget> makeScrollViewport(std::string id) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::ScrollViewport;
    w->layout->setFlexGrow(1.f);
    w->layout->setFlexShrink(1.f);
    w->layout->setFlexDirection(yoga::FlexDirection::Column);
    return w;
}

std::shared_ptr<Widget> makeNavItem(
    std::string id, std::string iconGlyph, std::string label, std::string badge,
    bool active, std::function<void()> onClick) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::NavItem;
    w->iconGlyph = std::move(iconGlyph);
    w->title = std::move(label);
    w->badgeText = std::move(badge);
    w->active = active;
    w->focusable = true;
    w->onClick = std::move(onClick);
    w->layout->setHeight(42.f);
    return w;
}

std::shared_ptr<Widget> makeSectionHeader(std::string id, std::string title, std::string subtitle) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::SectionHeader;
    w->title = std::move(title);
    w->subtitle = std::move(subtitle);
    w->layout->setHeight(w->subtitle.empty() ? 24.f : 42.f);
    w->layout->setMargin(yoga::Edge::Top, 6.f);
    return w;
}

std::shared_ptr<Widget> makeCard(std::string id, float padding, float gap) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::Card;
    w->layout->setFlexDirection(yoga::FlexDirection::Column);
    w->layout->setPadding(yoga::Edge::All, padding);
    w->layout->setGap(gap);
    return w;
}

std::shared_ptr<Widget> makeHeroCard(std::string id, float padding, float gap) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::HeroCard;
    w->layout->setFlexDirection(yoga::FlexDirection::Column);
    w->layout->setPadding(yoga::Edge::All, padding);
    w->layout->setGap(gap);
    return w;
}

std::shared_ptr<Widget> makeMetricCard(std::string id, std::string label, std::string value, std::string caption) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::MetricCard;
    w->title = std::move(label);
    w->valueText = std::move(value);
    w->subtitle = std::move(caption);
    w->layout->setFlexGrow(1.f);
    w->layout->setFlexBasis(yoga::Value::pt(0.f));
    w->layout->setHeight(96.f);
    w->layout->setPadding(yoga::Edge::All, 16.f);
    return w;
}

std::shared_ptr<Widget> makeButton(
    std::string id, std::string label, ButtonVariant variant,
    std::function<void()> onClick, bool enabled) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::Button;
    w->title = std::move(label);
    w->buttonVariant = variant;
    w->enabled = enabled;
    w->focusable = enabled;
    w->onClick = std::move(onClick);
    const float estW = std::clamp(estimateTextWidth(w->title, 13.5f) + 34.f, 92.f, 260.f);
    w->layout->setWidth(estW);
    w->layout->setHeight(36.f);
    return w;
}

std::shared_ptr<Widget> makeSwitchRow(
    std::string id, std::string title, std::string subtitle,
    bool checked, std::function<void(bool)> onToggle) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::SwitchRow;
    w->title = std::move(title);
    w->subtitle = std::move(subtitle);
    w->checked = checked;
    w->focusable = true;
    w->onToggle = std::move(onToggle);
    w->layout->setHeight(w->subtitle.empty() ? 48.f : 62.f);
    return w;
}

std::shared_ptr<Widget> makeSegmentedControl(
    std::string id, std::string title, std::vector<std::string> options,
    int selectedIndex, std::function<void(int)> onSelect) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::SegmentedControl;
    w->title = std::move(title);
    w->options = std::move(options);
    w->selectedIndex = selectedIndex;
    w->focusable = true;
    w->onSelect = std::move(onSelect);
    w->layout->setHeight(w->title.empty() ? 40.f : 72.f);
    return w;
}

std::shared_ptr<Widget> makeSliderRow(
    std::string id, std::string title, double value, double minVal, double maxVal, double step,
    std::string unit, std::function<void(double)> onSlide) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::SliderRow;
    w->title = std::move(title);
    w->sliderValue = std::clamp(value, minVal, maxVal);
    w->sliderMin = minVal;
    w->sliderMax = maxVal;
    w->sliderStep = step;
    w->sliderUnit = std::move(unit);
    w->valueText = formatSliderReadout(w->sliderValue, w->sliderUnit);
    w->focusable = true;
    w->onSlide = std::move(onSlide);
    w->layout->setHeight(62.f);
    return w;
}

std::shared_ptr<Widget> makeStatusChip(std::string id, std::string label, ChipTone tone) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::StatusChip;
    w->title = std::move(label);
    w->chipTone = tone;
    const float estW = std::clamp(estimateTextWidth(w->title, 11.5f) + 32.f, 76.f, 240.f);
    w->layout->setWidth(estW);
    w->layout->setHeight(26.f);
    return w;
}

std::shared_ptr<Widget> makeTextBlock(std::string id, std::string text, float fontSize, bool semibold) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::TextBlock;
    w->title = std::move(text);
    w->fontSize = fontSize;
    w->fontSemibold = semibold;
    w->layout->setHeight(std::ceil(fontSize * 1.45f));
    return w;
}

std::shared_ptr<Widget> makeDivider(std::string id) {
    auto w = std::make_shared<Widget>();
    w->id = std::move(id);
    w->kind = WidgetKind::Divider;
    w->layout->setHeight(1.f);
    w->layout->setMargin(yoga::Edge::Vertical, 4.f);
    return w;
}

} // namespace ui
} // namespace dotisle::center
