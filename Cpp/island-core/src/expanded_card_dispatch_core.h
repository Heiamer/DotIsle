#pragma once
#include "../include/music.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::expanded_dispatch {

struct RectF {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    constexpr bool contains(float x, float y) const noexcept {
        return x >= left && x < left + width && y >= top && y < top + height;
    }
};

/// 展开态待办卡片（404x168）中单行的点击动作分类。
enum class TodoSurfaceActionKind : std::uint8_t {
    None = 0,
    Complete,
    Snooze,
};

struct TodoSurfaceAction {
    TodoSurfaceActionKind kind = TodoSurfaceActionKind::None;
    std::size_t itemIndex = 0;
};

/// 与 ActivityLayout::hit 一致的待办列表行命中计算（纯 C++23，供主岛、任务栏与侧边停靠共用）。
/// 返回可视行偏移 [0, 2]，未命中返回 -1。
inline int hitTestTodoRowIndex(
    bool isTodoCard,
    std::size_t todoCount,
    float cardWidth,
    float cardX,
    float cardY) noexcept {
    if (!isTodoCard || todoCount == 0) return -1;
    const int row = ActivityLayout::todoRowAt(cardWidth, cardX, cardY);
    return row >= 0 && static_cast<std::size_t>(row) < todoCount ? row : -1;
}

/// 根据滚动偏移与点击横坐标（右侧 96dp 为稍后提醒热区，其余为勾选完成）解析待办动作。
inline TodoSurfaceAction resolveTodoSurfaceAction(
    bool isTodoCard,
    std::size_t todoCount,
    int todoScroll,
    float cardWidth,
    float cardX,
    float cardY) noexcept {
    const int rowHit = hitTestTodoRowIndex(isTodoCard, todoCount, cardWidth, cardX, cardY);
    if (rowHit < 0) return {};
    const int maxScroll = std::max(0, static_cast<int>(todoCount) - static_cast<int>(ActivityLayout::todoVisibleRows));
    const int start = std::clamp(todoScroll, 0, maxScroll);
    const int idx = start + rowHit;
    if (idx < 0 || static_cast<std::size_t>(idx) >= todoCount) return {};
    const bool isSnooze = cardX >= cardWidth - 96.f;
    return TodoSurfaceAction{
        isSnooze ? TodoSurfaceActionKind::Snooze : TodoSurfaceActionKind::Complete,
        static_cast<std::size_t>(idx),
    };
}

/// 文件中转站（shelf:main）卡片网格几何常量（与 ActivityLayout::ShelfGrid 对齐）。
struct ShelfGridGeometry {
    static constexpr float kLeft = ActivityLayout::ShelfGrid::left;
    static constexpr float kTop = ActivityLayout::ShelfGrid::top;
    static constexpr float kCardW = ActivityLayout::ShelfGrid::cardW;
    static constexpr float kCardH = ActivityLayout::ShelfGrid::cardH;
    static constexpr float kGap = ActivityLayout::ShelfGrid::gap;
    static constexpr float kDefaultCardWidth = ActivityLayout::width;

    static RectF fromBox(const Box& box) noexcept {
        return {box.left, box.top, box.width, box.height};
    }

    static RectF clearBox(float cardWidth = kDefaultCardWidth) noexcept {
        return fromBox(ActivityLayout::shelfClearBox(cardWidth));
    }

    static float maxScroll(float cardWidth, std::size_t count) noexcept {
        return ActivityLayout::ShelfGrid::maxScroll(cardWidth, count);
    }

    static RectF cardBox(std::size_t index, float scrollX) noexcept {
        return fromBox(ActivityLayout::ShelfGrid::cardBox(index, scrollX));
    }

    static RectF deleteHitBox(RectF card) noexcept {
        return fromBox(ActivityLayout::ShelfGrid::deleteHitBox(Box{card.left, card.top, card.width, card.height}));
    }
};

enum class ShelfHitKind : std::uint8_t {
    None = 0,
    ClearButton,
    DeleteButton,
    ItemCard,
};

struct ShelfHitResult {
    ShelfHitKind kind = ShelfHitKind::None;
    int itemIndex = -1;
};

/// 判定展开态文件中转站卡片上的点击/悬停热区。
inline ShelfHitResult hitTestShelfCard(
    bool isShelfCard,
    std::size_t tileCount,
    float cardWidth,
    float shelfScrollX,
    float cardX,
    float cardY) noexcept {
    if (!isShelfCard) return {};
    if (tileCount > 0 && ShelfGridGeometry::clearBox(cardWidth).contains(cardX, cardY)) {
        return {ShelfHitKind::ClearButton, -1};
    }
    if (tileCount == 0) return {};
    if (cardX < ShelfGridGeometry::kLeft || cardX > cardWidth - ShelfGridGeometry::kLeft ||
        cardY < ShelfGridGeometry::kTop || cardY > ShelfGridGeometry::kTop + ShelfGridGeometry::kCardH + 6.f) {
        return {};
    }
    const float maxX = ShelfGridGeometry::maxScroll(cardWidth, tileCount);
    const float sx = std::clamp(shelfScrollX, 0.f, maxX);
    for (std::size_t i = 0; i < tileCount; ++i) {
        const auto cb = ShelfGridGeometry::cardBox(i, sx);
        if (ShelfGridGeometry::deleteHitBox(cb).contains(cardX, cardY)) {
            return {ShelfHitKind::DeleteButton, static_cast<int>(i)};
        }
        if (cb.contains(cardX, cardY)) {
            return {ShelfHitKind::ItemCard, static_cast<int>(i)};
        }
    }
    return {};
}

struct ShelfPressState {
    bool pressedClear = false;
    int pressedDeleteIndex = -1;
    int pressedItemIndex = -1;

    constexpr bool active() const noexcept {
        return pressedClear || pressedDeleteIndex >= 0 || pressedItemIndex >= 0;
    }

    constexpr void reset() noexcept {
        pressedClear = false;
        pressedDeleteIndex = -1;
        pressedItemIndex = -1;
    }
};

enum class ShelfReleaseActionKind : std::uint8_t {
    None = 0,
    ClearAll,
    RemoveItem,
    OpenItem,
};

struct ShelfReleaseAction {
    ShelfReleaseActionKind kind = ShelfReleaseActionKind::None;
    int itemIndex = -1;
    bool consumed = false; ///< 为 true 时表明属于中转站内部交互，不应回落 Control::surface 误触收起
};

/// 在 WM_LBUTTONUP 时结合按下态与释放热区解析中转站动作（清空 / 单条删除 / 单击打开文件 / 消费防收起）。
constexpr ShelfReleaseAction resolveShelfReleaseAction(
    const ShelfPressState& press,
    const ShelfHitResult& releaseHit,
    std::size_t tileCount) noexcept {
    if (!press.active()) {
        return {};
    }
    if (press.pressedClear) {
        if (releaseHit.kind == ShelfHitKind::ClearButton) {
            return {ShelfReleaseActionKind::ClearAll, -1, true};
        }
        return {ShelfReleaseActionKind::None, -1, true};
    }
    if (press.pressedDeleteIndex >= 0) {
        if (static_cast<std::size_t>(press.pressedDeleteIndex) < tileCount &&
            releaseHit.kind == ShelfHitKind::DeleteButton &&
            releaseHit.itemIndex == press.pressedDeleteIndex) {
            return {ShelfReleaseActionKind::RemoveItem, press.pressedDeleteIndex, true};
        }
        return {ShelfReleaseActionKind::None, -1, true};
    }
    if (press.pressedItemIndex >= 0) {
        if (static_cast<std::size_t>(press.pressedItemIndex) < tileCount &&
            releaseHit.kind == ShelfHitKind::ItemCard &&
            releaseHit.itemIndex == press.pressedItemIndex) {
            return {ShelfReleaseActionKind::OpenItem, press.pressedItemIndex, true};
        }
        return {ShelfReleaseActionKind::None, -1, true};
    }
    return {ShelfReleaseActionKind::None, -1, true};
}

/// 顶岛、任务栏与侧边停靠统一的 Control::surface 点击路由判定：
/// 仅在展开态且点击落于卡片区域内时，才对 ai_session:* 触发聚焦、对带外链的 api:* 触发打开外链；
/// 收起态或点击胶囊表面一律返回 ToggleExpand，确保任务栏收起态点击 AI 胶囊能正常展开详情/审批卡。
enum class SurfaceClickActionKind : std::uint8_t {
    ToggleExpand = 0,
    AiSessionFocus,
    ApiDisplayOpen,
};

constexpr SurfaceClickActionKind resolveSurfaceClickAction(
    bool expanded,
    bool inCard,
    bool isExtensionCard,
    std::wstring_view cardId,
    std::wstring_view displayLink) noexcept {
    if (expanded && inCard && isExtensionCard) {
        if (cardId.starts_with(L"ai_session:")) {
            return SurfaceClickActionKind::AiSessionFocus;
        }
        if (cardId.starts_with(L"api:") && !displayLink.empty()) {
            return SurfaceClickActionKind::ApiDisplayOpen;
        }
    }
    return SurfaceClickActionKind::ToggleExpand;
}

} // namespace island::expanded_dispatch
