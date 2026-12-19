#include "center/yoga_layout.h"
#include <algorithm>

namespace dotisle::center::yoga {

namespace {

constexpr size_t kLeft = 0;
constexpr size_t kTop = 1;
constexpr size_t kRight = 2;
constexpr size_t kBottom = 3;

void applyEdge(std::array<float, 4>& target, Edge edge, float pt) noexcept {
    switch (edge) {
    case Edge::Left: target[kLeft] = pt; break;
    case Edge::Top: target[kTop] = pt; break;
    case Edge::Right: target[kRight] = pt; break;
    case Edge::Bottom: target[kBottom] = pt; break;
    case Edge::Horizontal:
        target[kLeft] = pt;
        target[kRight] = pt;
        break;
    case Edge::Vertical:
        target[kTop] = pt;
        target[kBottom] = pt;
        break;
    case Edge::All:
        target = {pt, pt, pt, pt};
        break;
    }
}

float resolveValue(const Value& val, float parentAxis) noexcept {
    if (val.unit == Unit::Point) return val.value;
    if (val.unit == Unit::Percent && !isUndefined(parentAxis)) {
        return parentAxis * (val.value * 0.01f);
    }
    return kUndefined;
}

float clampAxis(float value, const Value& minVal, const Value& maxVal, float parentAxis) noexcept {
    float out = value;
    const float minResolved = resolveValue(minVal, parentAxis);
    const float maxResolved = resolveValue(maxVal, parentAxis);
    if (!isUndefined(minResolved)) out = std::max(out, minResolved);
    if (!isUndefined(maxResolved)) out = std::min(out, maxResolved);
    return std::max(0.f, out);
}

} // namespace

void Node::setPadding(Edge edge, float pt) noexcept {
    applyEdge(style_.padding, edge, std::max(0.f, pt));
}

void Node::setMargin(Edge edge, float pt) noexcept {
    applyEdge(style_.margin, edge, pt);
}

void Node::setPosition(Edge edge, float pt) noexcept {
    applyEdge(style_.position, edge, pt);
}

void Node::calculateLayout(float availableWidth, float availableHeight) {
    layout_.left = 0.f;
    layout_.top = 0.f;
    const Size size = computeSize(availableWidth, availableHeight, true);
    layout_.width = size.width;
    layout_.height = size.height;
}

Size Node::computeSize(float availableWidth, float availableHeight, bool performLayout) {
    const float padH = style_.padding[kLeft] + style_.padding[kRight];
    const float padV = style_.padding[kTop] + style_.padding[kBottom];

    float resolvedW = resolveValue(style_.width, availableWidth);
    float resolvedH = resolveValue(style_.height, availableHeight);

    const bool hasExplicitW = !isUndefined(resolvedW);
    const bool hasExplicitH = !isUndefined(resolvedH);

    if (hasExplicitW) resolvedW = clampAxis(resolvedW, style_.minWidth, style_.maxWidth, availableWidth);
    if (hasExplicitH) resolvedH = clampAxis(resolvedH, style_.minHeight, style_.maxHeight, availableHeight);

    // Leaf node with custom MeasureFunc
    if (children_.empty()) {
        float w = hasExplicitW ? resolvedW : 0.f;
        float h = hasExplicitH ? resolvedH : 0.f;
        if (measureFunc_) {
            const float availContentW = hasExplicitW
                ? std::max(0.f, resolvedW - padH)
                : (!isUndefined(availableWidth) ? std::max(0.f, availableWidth - padH) : kUndefined);
            const float availContentH = hasExplicitH
                ? std::max(0.f, resolvedH - padV)
                : (!isUndefined(availableHeight) ? std::max(0.f, availableHeight - padV) : kUndefined);
            const MeasureMode wMode = hasExplicitW
                ? MeasureMode::Exactly
                : (!isUndefined(availContentW) ? MeasureMode::AtMost : MeasureMode::Undefined);
            const MeasureMode hMode = hasExplicitH
                ? MeasureMode::Exactly
                : (!isUndefined(availContentH) ? MeasureMode::AtMost : MeasureMode::Undefined);
            const Size measured = measureFunc_(
                isUndefined(availContentW) ? 0.f : availContentW, wMode,
                isUndefined(availContentH) ? 0.f : availContentH, hMode);
            if (!hasExplicitW) w = measured.width + padH;
            if (!hasExplicitH) h = measured.height + padV;
        }
        w = clampAxis(w, style_.minWidth, style_.maxWidth, availableWidth);
        h = clampAxis(h, style_.minHeight, style_.maxHeight, availableHeight);
        return Size{w, h};
    }

    const bool isRow = (style_.flexDirection == FlexDirection::Row);
    const float containerAvailW = hasExplicitW
        ? resolvedW
        : (!isUndefined(availableWidth) ? clampAxis(availableWidth, style_.minWidth, style_.maxWidth, availableWidth) : kUndefined);
    const float containerAvailH = hasExplicitH
        ? resolvedH
        : (!isUndefined(availableHeight) ? clampAxis(availableHeight, style_.minHeight, style_.maxHeight, availableHeight) : kUndefined);

    const float innerAvailW = isUndefined(containerAvailW) ? kUndefined : std::max(0.f, containerAvailW - padH);
    const float innerAvailH = isUndefined(containerAvailH) ? kUndefined : std::max(0.f, containerAvailH - padV);

    const float mainAvail = isRow ? innerAvailW : innerAvailH;
    const float crossAvail = isRow ? innerAvailH : innerAvailW;
    const float mainGap = isRow ? style_.columnGap : style_.rowGap;
    const float crossGap = isRow ? style_.rowGap : style_.columnGap;

    struct FlexItem {
        Node* node = nullptr;
        float baseMain = 0.f;
        float mainSize = 0.f;
        float crossSize = 0.f;
        float marginMainStart = 0.f;
        float marginMainEnd = 0.f;
        float marginCrossStart = 0.f;
        float marginCrossEnd = 0.f;
        float grow = 0.f;
        float shrink = 0.f;
        bool hasExplicitCross = false;
    };

    std::vector<FlexItem> items;
    std::vector<Node*> absoluteChildren;
    items.reserve(children_.size());

    for (const auto& child : children_) {
        if (child->style_.positionType == PositionType::Absolute) {
            absoluteChildren.push_back(child.get());
            continue;
        }
        FlexItem item;
        item.node = child.get();
        item.grow = std::max(0.f, child->style_.flexGrow);
        item.shrink = std::max(0.f, child->style_.flexShrink);
        item.marginMainStart = isRow ? child->style_.margin[kLeft] : child->style_.margin[kTop];
        item.marginMainEnd = isRow ? child->style_.margin[kRight] : child->style_.margin[kBottom];
        item.marginCrossStart = isRow ? child->style_.margin[kTop] : child->style_.margin[kLeft];
        item.marginCrossEnd = isRow ? child->style_.margin[kBottom] : child->style_.margin[kRight];

        const Value& childMainVal = isRow ? child->style_.width : child->style_.height;
        const Value& childCrossVal = isRow ? child->style_.height : child->style_.width;
        const float resolvedBasis = resolveValue(child->style_.flexBasis, mainAvail);
        const float resolvedMain = !isUndefined(resolvedBasis)
            ? resolvedBasis
            : resolveValue(childMainVal, mainAvail);
        const float resolvedCross = resolveValue(childCrossVal, crossAvail);
        item.hasExplicitCross = !isUndefined(resolvedCross);

        const Align childAlign = (child->style_.alignSelf != Align::Auto) ? child->style_.alignSelf : style_.alignItems;
        float probeW = kUndefined;
        float probeH = kUndefined;
        if (isRow) {
            probeW = !isUndefined(resolvedMain) ? resolvedMain : innerAvailW;
            probeH = !isUndefined(resolvedCross)
                ? resolvedCross
                : (childAlign == Align::Stretch && !isUndefined(innerAvailH)
                    ? std::max(0.f, innerAvailH - item.marginCrossStart - item.marginCrossEnd)
                    : innerAvailH);
        } else {
            probeW = !isUndefined(resolvedCross)
                ? resolvedCross
                : (childAlign == Align::Stretch && !isUndefined(innerAvailW)
                    ? std::max(0.f, innerAvailW - item.marginCrossStart - item.marginCrossEnd)
                    : innerAvailW);
            probeH = !isUndefined(resolvedMain) ? resolvedMain : innerAvailH;
        }

        const Size intrinsic = child->computeSize(probeW, probeH, false);
        const bool autoGrowMain = (item.grow > 0.f && isUndefined(resolvedMain));
        item.baseMain = autoGrowMain
            ? 0.f
            : (!isUndefined(resolvedMain) ? resolvedMain : (isRow ? intrinsic.width : intrinsic.height));
        item.mainSize = item.baseMain;
        item.crossSize = !isUndefined(resolvedCross)
            ? resolvedCross
            : (isRow ? intrinsic.height : intrinsic.width);
        items.push_back(item);
    }

    // Partition items into flex lines (single line for NoWrap, multi-line for Wrap)
    struct FlexLine {
        size_t start = 0;
        size_t count = 0;
        float mainUsed = 0.f;
        float crossSize = 0.f;
    };
    std::vector<FlexLine> lines;
    if (!items.empty()) {
        FlexLine current{0, 0, 0.f, 0.f};
        for (size_t i = 0; i < items.size(); ++i) {
            const float itemOuterMain = items[i].baseMain + items[i].marginMainStart + items[i].marginMainEnd;
            const float gapBefore = current.count > 0 ? mainGap : 0.f;
            if (style_.flexWrap == FlexWrap::Wrap && current.count > 0 && !isUndefined(mainAvail) &&
                current.mainUsed + gapBefore + itemOuterMain > mainAvail + 0.01f) {
                lines.push_back(current);
                current = FlexLine{i, 1, itemOuterMain, items[i].crossSize + items[i].marginCrossStart + items[i].marginCrossEnd};
            } else {
                current.mainUsed += gapBefore + itemOuterMain;
                current.crossSize = std::max(current.crossSize, items[i].crossSize + items[i].marginCrossStart + items[i].marginCrossEnd);
                current.count += 1;
            }
        }
        lines.push_back(current);
    }

    // Resolve flex-grow / flex-shrink per line
    float maxLineMain = 0.f;
    float totalCross = 0.f;
    for (size_t li = 0; li < lines.size(); ++li) {
        auto& line = lines[li];
        const float lineGaps = line.count > 1 ? mainGap * static_cast<float>(line.count - 1) : 0.f;
        float fixedMain = lineGaps;
        float totalGrow = 0.f;
        float totalShrinkWeight = 0.f;
        for (size_t i = line.start; i < line.start + line.count; ++i) {
            fixedMain += items[i].baseMain + items[i].marginMainStart + items[i].marginMainEnd;
            totalGrow += items[i].grow;
            totalShrinkWeight += items[i].shrink * std::max(1.f, items[i].baseMain);
        }

        if (!isUndefined(mainAvail)) {
            const float remaining = mainAvail - fixedMain;
            if (remaining > 0.f && totalGrow > 0.f) {
                for (size_t i = line.start; i < line.start + line.count; ++i) {
                    if (items[i].grow > 0.f) {
                        items[i].mainSize = items[i].baseMain + remaining * (items[i].grow / totalGrow);
                    }
                }
            } else if (remaining < 0.f && totalShrinkWeight > 0.f) {
                const float deficit = -remaining;
                for (size_t i = line.start; i < line.start + line.count; ++i) {
                    if (items[i].shrink > 0.f) {
                        const float weight = items[i].shrink * std::max(1.f, items[i].baseMain);
                        items[i].mainSize = std::max(0.f, items[i].baseMain - deficit * (weight / totalShrinkWeight));
                    }
                }
            }
        }

        // Recompute line used main & cross after flex sizing (important for wrapped text / column children)
        float recomputedMain = lineGaps;
        float recomputedCross = 0.f;
        for (size_t i = line.start; i < line.start + line.count; ++i) {
            auto& it = items[i];
            if (isRow) {
                it.mainSize = clampAxis(it.mainSize, it.node->style_.minWidth, it.node->style_.maxWidth, innerAvailW);
                if (!it.hasExplicitCross) {
                    const Size remeasured = it.node->computeSize(it.mainSize, innerAvailH, false);
                    it.crossSize = remeasured.height;
                }
            } else {
                it.mainSize = clampAxis(it.mainSize, it.node->style_.minHeight, it.node->style_.maxHeight, innerAvailH);
                if (!it.hasExplicitCross) {
                    const Align align = (it.node->style_.alignSelf != Align::Auto) ? it.node->style_.alignSelf : style_.alignItems;
                    if (align == Align::Stretch && !isUndefined(innerAvailW)) {
                        it.crossSize = std::max(0.f, innerAvailW - it.marginCrossStart - it.marginCrossEnd);
                    }
                }
            }
            recomputedMain += it.mainSize + it.marginMainStart + it.marginMainEnd;
            recomputedCross = std::max(recomputedCross, it.crossSize + it.marginCrossStart + it.marginCrossEnd);
        }
        line.mainUsed = recomputedMain;
        line.crossSize = recomputedCross;
        maxLineMain = std::max(maxLineMain, line.mainUsed);
        totalCross += line.crossSize + (li > 0 ? crossGap : 0.f);
    }

    float finalW = hasExplicitW
        ? resolvedW
        : ((isRow ? maxLineMain : totalCross) + padH);
    float finalH = hasExplicitH
        ? resolvedH
        : ((isRow ? totalCross : maxLineMain) + padV);

    finalW = clampAxis(finalW, style_.minWidth, style_.maxWidth, availableWidth);
    finalH = clampAxis(finalH, style_.minHeight, style_.maxHeight, availableHeight);

    if (!performLayout) {
        return Size{finalW, finalH};
    }

    const float finalInnerW = std::max(0.f, finalW - padH);
    const float finalInnerH = std::max(0.f, finalH - padV);
    const float finalMainInner = isRow ? finalInnerW : finalInnerH;
    const float finalCrossInner = isRow ? finalInnerH : finalInnerW;

    const bool hasExplicitCrossAxis = isRow ? hasExplicitH : hasExplicitW;
    float crossCursor = isRow ? style_.padding[kTop] : style_.padding[kLeft];
    for (size_t li = 0; li < lines.size(); ++li) {
        const auto& line = lines[li];
        const float lineCrossTarget = (lines.size() == 1 && !isUndefined(finalCrossInner))
            ? (hasExplicitCrossAxis ? finalCrossInner : std::max(line.crossSize, finalCrossInner))
            : line.crossSize;
        const float freeMain = std::max(0.f, finalMainInner - line.mainUsed);
        float mainCursor = isRow ? style_.padding[kLeft] : style_.padding[kTop];
        float extraGap = 0.f;

        switch (style_.justifyContent) {
        case Justify::FlexStart:
            break;
        case Justify::Center:
            mainCursor += freeMain * 0.5f;
            break;
        case Justify::FlexEnd:
            mainCursor += freeMain;
            break;
        case Justify::SpaceBetween:
            if (line.count > 1) extraGap = freeMain / static_cast<float>(line.count - 1);
            break;
        case Justify::SpaceAround:
            if (line.count > 0) {
                extraGap = freeMain / static_cast<float>(line.count);
                mainCursor += extraGap * 0.5f;
            }
            break;
        }

        for (size_t i = line.start; i < line.start + line.count; ++i) {
            auto& it = items[i];
            const Align align = (it.node->style_.alignSelf != Align::Auto) ? it.node->style_.alignSelf : style_.alignItems;

            float childCross = it.crossSize;
            float childCrossPos = crossCursor + it.marginCrossStart;
            const float availLineCross = std::max(0.f, lineCrossTarget - it.marginCrossStart - it.marginCrossEnd);

            switch (align) {
            case Align::Stretch:
                if (!it.hasExplicitCross) {
                    childCross = availLineCross;
                }
                break;
            case Align::Center:
                childCrossPos = crossCursor + it.marginCrossStart + std::max(0.f, (availLineCross - childCross) * 0.5f);
                break;
            case Align::FlexEnd:
                childCrossPos = crossCursor + it.marginCrossStart + std::max(0.f, availLineCross - childCross);
                break;
            case Align::FlexStart:
            case Align::Auto:
            default:
                break;
            }

            mainCursor += it.marginMainStart;
            const float childW = isRow ? it.mainSize : childCross;
            const float childH = isRow ? childCross : it.mainSize;
            const float childX = isRow ? mainCursor : childCrossPos;
            const float childY = isRow ? childCrossPos : mainCursor;

            it.node->layout_.left = childX;
            it.node->layout_.top = childY;
            const Size laidOut = it.node->computeSize(childW, childH, true);
            it.node->layout_.width = childW > 0.f ? childW : laidOut.width;
            it.node->layout_.height = childH > 0.f ? childH : laidOut.height;

            mainCursor += it.mainSize + it.marginMainEnd + mainGap + extraGap;
        }
        crossCursor += lineCrossTarget + crossGap;
    }

    // Layout absolute children relative to container bounds
    for (Node* child : absoluteChildren) {
        const auto& pos = child->style_.position;
        float childW = resolveValue(child->style_.width, finalW);
        float childH = resolveValue(child->style_.height, finalH);
        if (isUndefined(childW) && !isUndefined(pos[kLeft]) && !isUndefined(pos[kRight])) {
            childW = std::max(0.f, finalW - pos[kLeft] - pos[kRight]);
        }
        if (isUndefined(childH) && !isUndefined(pos[kTop]) && !isUndefined(pos[kBottom])) {
            childH = std::max(0.f, finalH - pos[kTop] - pos[kBottom]);
        }
        const Size measured = child->computeSize(childW, childH, true);
        const float w = isUndefined(childW) ? measured.width : childW;
        const float h = isUndefined(childH) ? measured.height : childH;
        float x = style_.padding[kLeft];
        float y = style_.padding[kTop];
        if (!isUndefined(pos[kLeft])) x = pos[kLeft];
        else if (!isUndefined(pos[kRight])) x = finalW - pos[kRight] - w;
        if (!isUndefined(pos[kTop])) y = pos[kTop];
        else if (!isUndefined(pos[kBottom])) y = finalH - pos[kBottom] - h;

        child->layout_.left = x;
        child->layout_.top = y;
        child->layout_.width = w;
        child->layout_.height = h;
    }

    return Size{finalW, finalH};
}

} // namespace dotisle::center::yoga
