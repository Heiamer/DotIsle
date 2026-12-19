#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace dotisle::center::yoga {

constexpr float kUndefined = std::numeric_limits<float>::quiet_NaN();

[[nodiscard]] inline bool isUndefined(float v) noexcept {
    return std::isnan(v);
}

enum class Unit : uint8_t {
    Undefined = 0,
    Point = 1,
    Percent = 2,
    Auto = 3,
};

struct Value {
    float value = kUndefined;
    Unit unit = Unit::Undefined;

    static constexpr Value undefined() noexcept { return Value{kUndefined, Unit::Undefined}; }
    static constexpr Value autoValue() noexcept { return Value{kUndefined, Unit::Auto}; }
    static constexpr Value pt(float v) noexcept { return Value{v, Unit::Point}; }
    static constexpr Value pct(float v) noexcept { return Value{v, Unit::Percent}; }

    [[nodiscard]] constexpr bool isDefined() const noexcept {
        return unit == Unit::Point || unit == Unit::Percent;
    }
};

enum class FlexDirection : uint8_t {
    Column = 0,
    Row = 1,
};

enum class Justify : uint8_t {
    FlexStart = 0,
    Center = 1,
    FlexEnd = 2,
    SpaceBetween = 3,
    SpaceAround = 4,
};

enum class Align : uint8_t {
    Auto = 0,
    FlexStart = 1,
    Center = 2,
    FlexEnd = 3,
    Stretch = 4,
};

enum class FlexWrap : uint8_t {
    NoWrap = 0,
    Wrap = 1,
};

enum class PositionType : uint8_t {
    Relative = 0,
    Absolute = 1,
};

enum class Edge : uint8_t {
    Left = 0,
    Top = 1,
    Right = 2,
    Bottom = 3,
    Horizontal = 4,
    Vertical = 5,
    All = 6,
};

enum class MeasureMode : uint8_t {
    Undefined = 0,
    Exactly = 1,
    AtMost = 2,
};

struct Size {
    float width = 0.f;
    float height = 0.f;
};

struct Rect {
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;

    [[nodiscard]] constexpr float right() const noexcept { return x + width; }
    [[nodiscard]] constexpr float bottom() const noexcept { return y + height; }
    [[nodiscard]] constexpr bool contains(float px, float py) const noexcept {
        return px >= x && px <= (x + width) && py >= y && py <= (y + height);
    }
};

using MeasureFunc = std::function<Size(float width, MeasureMode widthMode, float height, MeasureMode heightMode)>;

struct Style {
    FlexDirection flexDirection = FlexDirection::Column;
    Justify justifyContent = Justify::FlexStart;
    Align alignItems = Align::Stretch;
    Align alignSelf = Align::Auto;
    FlexWrap flexWrap = FlexWrap::NoWrap;
    PositionType positionType = PositionType::Relative;

    float flexGrow = 0.f;
    float flexShrink = 0.f;
    Value flexBasis = Value::autoValue();

    Value width = Value::autoValue();
    Value height = Value::autoValue();
    Value minWidth = Value::undefined();
    Value minHeight = Value::undefined();
    Value maxWidth = Value::undefined();
    Value maxHeight = Value::undefined();

    std::array<float, 4> padding{0.f, 0.f, 0.f, 0.f};   // Left, Top, Right, Bottom
    std::array<float, 4> margin{0.f, 0.f, 0.f, 0.f};    // Left, Top, Right, Bottom
    std::array<float, 4> position{kUndefined, kUndefined, kUndefined, kUndefined}; // Left, Top, Right, Bottom
    float columnGap = 0.f;
    float rowGap = 0.f;
};

struct LayoutResult {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;
};

// Yoga-compatible C++23 Flexbox layout node.
class Node {
public:
    Node() = default;

    Style& style() noexcept { return style_; }
    const Style& style() const noexcept { return style_; }

    void setFlexDirection(FlexDirection dir) noexcept { style_.flexDirection = dir; }
    void setJustifyContent(Justify justify) noexcept { style_.justifyContent = justify; }
    void setAlignItems(Align align) noexcept { style_.alignItems = align; }
    void setAlignSelf(Align align) noexcept { style_.alignSelf = align; }
    void setFlexWrap(FlexWrap wrap) noexcept { style_.flexWrap = wrap; }
    void setPositionType(PositionType type) noexcept { style_.positionType = type; }

    void setFlexGrow(float grow) noexcept { style_.flexGrow = grow; }
    void setFlexShrink(float shrink) noexcept { style_.flexShrink = shrink; }
    void setFlexBasis(Value basis) noexcept { style_.flexBasis = basis; }

    void setWidth(float pt) noexcept { style_.width = Value::pt(pt); }
    void setWidthPercent(float pct) noexcept { style_.width = Value::pct(pct); }
    void setWidthAuto() noexcept { style_.width = Value::autoValue(); }

    void setHeight(float pt) noexcept { style_.height = Value::pt(pt); }
    void setHeightPercent(float pct) noexcept { style_.height = Value::pct(pct); }
    void setHeightAuto() noexcept { style_.height = Value::autoValue(); }

    void setMinWidth(float pt) noexcept { style_.minWidth = Value::pt(pt); }
    void setMinHeight(float pt) noexcept { style_.minHeight = Value::pt(pt); }
    void setMaxWidth(float pt) noexcept { style_.maxWidth = Value::pt(pt); }
    void setMaxHeight(float pt) noexcept { style_.maxHeight = Value::pt(pt); }

    void setPadding(Edge edge, float pt) noexcept;
    void setMargin(Edge edge, float pt) noexcept;
    void setPosition(Edge edge, float pt) noexcept;
    void setGap(float gap) noexcept { style_.columnGap = gap; style_.rowGap = gap; }
    void setColumnGap(float gap) noexcept { style_.columnGap = gap; }
    void setRowGap(float gap) noexcept { style_.rowGap = gap; }

    void setMeasureFunc(MeasureFunc fn) { measureFunc_ = std::move(fn); }

    void addChild(std::shared_ptr<Node> child) { children_.push_back(std::move(child)); }
    void clearChildren() { children_.clear(); }
    [[nodiscard]] const std::vector<std::shared_ptr<Node>>& children() const noexcept { return children_; }

    void calculateLayout(float availableWidth = kUndefined, float availableHeight = kUndefined);

    [[nodiscard]] float layoutLeft() const noexcept { return layout_.left; }
    [[nodiscard]] float layoutTop() const noexcept { return layout_.top; }
    [[nodiscard]] float layoutWidth() const noexcept { return layout_.width; }
    [[nodiscard]] float layoutHeight() const noexcept { return layout_.height; }
    [[nodiscard]] Rect layoutRect(float offsetX = 0.f, float offsetY = 0.f) const noexcept {
        return Rect{offsetX + layout_.left, offsetY + layout_.top, layout_.width, layout_.height};
    }

private:
    Size computeSize(float availableWidth, float availableHeight, bool performLayout);

    Style style_;
    MeasureFunc measureFunc_;
    std::vector<std::shared_ptr<Node>> children_;
    LayoutResult layout_;
};

} // namespace dotisle::center::yoga
