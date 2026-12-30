#pragma once

#include "music.h"

#include <algorithm>
#include <cstddef>

namespace island::peripheral_notice {

struct CapsuleDimensions {
    float width = 276.f;
    float height = 48.f;
};

/// 判断通知胶囊是否为带可交互操作按钮的设备通知（例如 U 盘插入「打开 / 安全弹出」胶囊）。
inline bool hasInteractiveDeviceNoticeButtons(const Activity& card) noexcept {
    if (card.card != Card::notice || card.device == DeviceKind::none || card.buttons.empty()) {
        return false;
    }
    for (const auto& btn : card.buttons) {
        if (!btn.id.empty() && btn.enabled) {
            return true;
        }
    }
    return false;
}

/// 统计交互式设备通知胶囊的有效按钮数（最多展示 2 枚：例如「打开」「弹出」）。
inline std::size_t interactiveDeviceNoticeButtonCount(const Activity& card) noexcept {
    if (card.card != Card::notice || card.device == DeviceKind::none) return 0u;
    return std::min<std::size_t>(card.buttons.size(), 2u);
}

/// 计算设备通知胶囊目标尺寸：带按钮时扩展为 388×56，普通设备通知保持 276×48。
constexpr CapsuleDimensions computeDeviceNoticeCapsuleSize(bool interactive) noexcept {
    return interactive ? CapsuleDimensions{388.f, 56.f} : CapsuleDimensions{276.f, 48.f};
}

/// 计算交互式设备通知胶囊右侧操作按钮矩形（渲染与指针命中 100% 共享坐标）。
inline Box computeDeviceNoticeButtonBox(float capsuleW, float capsuleH, std::size_t index, std::size_t count) noexcept {
    if (count == 0u || index >= count || count > 2u || capsuleW < 220.f || capsuleH < 36.f) {
        return {};
    }
    constexpr float kBtnW = 62.f;
    constexpr float kBtnH = 28.f;
    constexpr float kGap = 6.f;
    constexpr float kRightPad = 10.f;
    const float y = (capsuleH - kBtnH) * 0.5f;
    const float totalW = static_cast<float>(count) * kBtnW + static_cast<float>(count - 1u) * kGap;
    const float startX = capsuleW - kRightPad - totalW;
    return Box{startX + static_cast<float>(index) * (kBtnW + kGap), y, kBtnW, kBtnH};
}

/// 计算交互式设备通知右侧需为操作按钮预留的文本避让宽度，防止标题/详情与按钮重叠。
constexpr float trailingReservedWidthForDeviceNotice(bool interactive, std::size_t count) noexcept {
    if (!interactive || count == 0u) return 0.f;
    const std::size_t clamped = count > 2u ? 2u : count;
    return static_cast<float>(clamped) * 62.f + static_cast<float>(clamped - 1u) * 6.f + 22.f;
}

/// 命中测试交互式设备通知胶囊上的按钮；未命中返回 Control::none。
inline Control hitTestDeviceNoticeButton(const Activity& card, float capsuleW, float capsuleH, float x, float y) noexcept {
    if (!hasInteractiveDeviceNoticeButtons(card)) {
        return Control::none;
    }
    const std::size_t count = interactiveDeviceNoticeButtonCount(card);
    for (std::size_t i = 0; i < count; ++i) {
        if (!card.buttons[i].enabled) continue;
        const Box box = computeDeviceNoticeButtonBox(capsuleW, capsuleH, i, count);
        if (box.contains(x, y)) {
            return extensionButtonControl(static_cast<unsigned>(i));
        }
    }
    return Control::none;
}

} // namespace island::peripheral_notice
