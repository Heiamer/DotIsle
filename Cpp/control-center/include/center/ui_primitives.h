#pragma once
#include "center/theme.h"
#include "center/yoga_layout.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dotisle::center {

enum class WidgetKind : uint8_t {
    Container,
    Sidebar,
    ScrollViewport,
    NavItem,
    SectionHeader,
    Card,
    HeroCard,
    MetricCard,
    Button,
    SwitchRow,
    SegmentedControl,
    SliderRow,
    StatusChip,
    TextBlock,
    Divider,
};

enum class ButtonVariant : uint8_t {
    Primary,
    Secondary,
    Ghost,
};

enum class ChipTone : uint8_t {
    Neutral,
    Accent,
    Success,
    Warning,
    Danger,
};

enum class KeyCode : uint8_t {
    Unknown = 0,
    Tab,
    Enter,
    Space,
    Left,
    Right,
    Up,
    Down,
    Escape,
};

struct Widget {
    std::string id;
    WidgetKind kind = WidgetKind::Container;
    std::shared_ptr<yoga::Node> layout = std::make_shared<yoga::Node>();
    std::vector<std::shared_ptr<Widget>> children;

    // Text & metadata
    std::string title;
    std::string subtitle;
    std::string valueText;
    std::string badgeText;
    std::string iconGlyph;

    // Visual & control state
    bool active = false;
    bool checked = false;
    bool enabled = true;
    bool focusable = false;
    ButtonVariant buttonVariant = ButtonVariant::Secondary;
    ChipTone chipTone = ChipTone::Neutral;
    float fontSize = 14.f;
    bool fontSemibold = false;

    // Segmented control
    std::vector<std::string> options;
    int selectedIndex = 0;

    // Slider
    double sliderValue = 0.0;
    double sliderMin = 0.0;
    double sliderMax = 100.0;
    double sliderStep = 1.0;
    std::string sliderUnit;

    // Computed absolute bounds (populated after layout)
    yoga::Rect bounds{};
    // For ScrollViewport: total content height
    float contentHeight = 0.f;

    // Callbacks
    std::function<void()> onClick;
    std::function<void(bool)> onToggle;
    std::function<void(int)> onSelect;
    std::function<void(double)> onSlide;

    void addChild(std::shared_ptr<Widget> child) {
        layout->addChild(child->layout);
        children.push_back(std::move(child));
    }
};

struct ControlAnimState {
    float hover = 0.f;
    float press = 0.f;
    float togglePos = 0.f;
    float segmentPos = 0.f;
    bool initialized = false;
};

struct UiTree {
    std::shared_ptr<Widget> root;
    std::shared_ptr<Widget> scrollViewport;
    std::vector<Widget*> focusOrder;

    // Interaction state
    std::string hoveredId;
    std::string pressedId;
    std::string focusedId;
    std::string draggingSliderId;

    // Scroll state (for primary ScrollViewport)
    float scrollY = 0.f;
    float targetScrollY = 0.f;
    float maxScrollY = 0.f;

    // Per-widget smooth animation state keyed by widget.id
    std::unordered_map<std::string, ControlAnimState> anims;

    void layout(float viewportWidth, float viewportHeight);
    void syncAnimationTargets(const Theme& theme);
    bool tickAnimations(float dtSeconds, const Theme& theme);

    [[nodiscard]] Widget* findById(std::string_view id) const noexcept;
    [[nodiscard]] Widget* hitTest(float x, float y) const noexcept;

    // Input handlers (return true if UI state changed and needs repaint)
    bool onPointerMove(float x, float y);
    bool onPointerDown(float x, float y);
    bool onPointerUp(float x, float y);
    bool onPointerLeave();
    bool onWheel(float x, float y, float deltaY);
    bool onKeyDown(KeyCode key, bool shiftHeld = false);

private:
    void computeBoundsRecursive(Widget* node, float originX, float originY, bool insideScroll);
    Widget* hitTestRecursive(Widget* node, float x, float y, const yoga::Rect* clipRect) const noexcept;
    void applySliderFromX(Widget* slider, float x);
    [[nodiscard]] float sliderFraction(const Widget& slider) const noexcept;
};

// Builder helpers for ColorOS 17 primitives
namespace ui {

std::shared_ptr<Widget> makeContainer(std::string id, yoga::FlexDirection dir = yoga::FlexDirection::Column, float gap = 0.f);
std::shared_ptr<Widget> makeSidebar(std::string id, float width);
std::shared_ptr<Widget> makeScrollViewport(std::string id);
std::shared_ptr<Widget> makeNavItem(
    std::string id, std::string iconGlyph, std::string label, std::string badge,
    bool active, std::function<void()> onClick);
std::shared_ptr<Widget> makeSectionHeader(std::string id, std::string title, std::string subtitle = {});
std::shared_ptr<Widget> makeCard(std::string id, float padding = 20.f, float gap = 0.f);
std::shared_ptr<Widget> makeHeroCard(std::string id, float padding = 22.f, float gap = 14.f);
std::shared_ptr<Widget> makeMetricCard(std::string id, std::string label, std::string value, std::string caption);
std::shared_ptr<Widget> makeButton(
    std::string id, std::string label, ButtonVariant variant,
    std::function<void()> onClick, bool enabled = true);
std::shared_ptr<Widget> makeSwitchRow(
    std::string id, std::string title, std::string subtitle,
    bool checked, std::function<void(bool)> onToggle);
std::shared_ptr<Widget> makeSegmentedControl(
    std::string id, std::string title, std::vector<std::string> options,
    int selectedIndex, std::function<void(int)> onSelect);
std::shared_ptr<Widget> makeSliderRow(
    std::string id, std::string title, double value, double minVal, double maxVal, double step,
    std::string unit, std::function<void(double)> onSlide);
std::shared_ptr<Widget> makeStatusChip(std::string id, std::string label, ChipTone tone);
std::shared_ptr<Widget> makeTextBlock(std::string id, std::string text, float fontSize = 14.f, bool semibold = false);
std::shared_ptr<Widget> makeDivider(std::string id);

} // namespace ui
} // namespace dotisle::center
