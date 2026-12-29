#pragma once
// 跨平台纯 C++23 动态文本宽度排版与安全省略计算模块（替代按汉字宽度写死的像素横坐标）。

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::i18n_layout {

struct InlineTitleDetailSlots {
    float titleX = 0.f;
    float titleW = 0.f;
    float detailX = 0.f;
    float detailW = 0.f;
    bool detailVisible = false;
};

/// 计算同行「标题 + 副标题/计数」的动态槽位（如待办卡头部“待办 / To-Do”与“剩 N 项 / N left”）。
/// 保证在任意语言长度下不重叠、不越过 rightLimit，且为超长标题保留合理裁剪空间。
inline InlineTitleDetailSlots computeInlineTitleDetailSlots(
    float startX,
    float rightLimit,
    float measuredTitleW,
    float gap = 10.f,
    float minTitleW = 24.f,
    float minDetailW = 44.f) noexcept {
    InlineTitleDetailSlots out{};
    out.titleX = startX;
    const float avail = std::max(0.f, rightLimit - startX);
    if (avail <= 0.f) {
        return out;
    }
    const float safeGap = std::max(0.f, gap);
    const float safeTitle = std::isfinite(measuredTitleW) && measuredTitleW > 0.f ? measuredTitleW : minTitleW;
    // 若总宽度不足以同时容纳最小标题与最小副标题，则全部让渡给标题，避免负宽或重叠。
    if (avail < minTitleW + safeGap + minDetailW) {
        out.titleW = avail;
        out.detailX = rightLimit;
        out.detailW = 0.f;
        out.detailVisible = false;
        return out;
    }
    const float maxTitleW = std::max(minTitleW, avail - safeGap - minDetailW);
    out.titleW = std::clamp(std::ceil(safeTitle), minTitleW, maxTitleW);
    out.detailX = startX + out.titleW + safeGap;
    out.detailW = std::max(0.f, rightLimit - out.detailX);
    out.detailVisible = out.detailW >= minDetailW;
    return out;
}

struct TrailingActionSlots {
    float mainX = 0.f;
    float mainW = 0.f;
    float actionX = 0.f;
    float actionW = 0.f;
};

/// 计算「左侧主文本 + 右侧悬停动作/时间文本」的动态槽位（如待办行“稍后提醒 / Snooze”或链接“打开 / Open”）。
inline TrailingActionSlots computeTrailingActionSlots(
    float boxLeft,
    float boxWidth,
    float mainLeftPad,
    float rightPad,
    float gap,
    float measuredActionW,
    float minActionW = 44.f,
    float maxActionW = 128.f,
    float minMainW = 60.f) noexcept {
    TrailingActionSlots out{};
    out.mainX = boxLeft + std::max(0.f, mainLeftPad);
    const float safeRight = std::max(0.f, rightPad);
    const float safeGap = std::max(0.f, gap);
    const float contentRight = boxLeft + std::max(0.f, boxWidth) - safeRight;
    const float avail = std::max(0.f, contentRight - out.mainX);
    if (avail <= 0.f) {
        out.actionX = contentRight;
        return out;
    }
    const float desiredAction =
        (std::isfinite(measuredActionW) && measuredActionW > 0.f) ? std::ceil(measuredActionW + 4.f) : minActionW;
    const float maxAllowedAction = std::max(0.f, std::min(maxActionW, avail - minMainW - safeGap));
    if (maxAllowedAction < 12.f) {
        out.mainW = avail;
        out.actionX = contentRight;
        out.actionW = 0.f;
        return out;
    }
    out.actionW = std::clamp(desiredAction, std::min(minActionW, maxAllowedAction), maxAllowedAction);
    out.actionX = contentRight - out.actionW;
    out.mainW = std::max(0.f, out.actionX - safeGap - out.mainX);
    return out;
}

/// 按 UTF-8 码点边界安全裁剪文本并追加省略号“…”（U+2026），确保实测宽度不超过 maxWidth。
template <typename MeasureFn>
inline std::string ellipsizeUtf8(std::string_view text, float maxWidth, MeasureFn&& measure) {
    if (text.empty() || maxWidth <= 0.f) {
        return {};
    }
    if (measure(text) <= maxWidth) {
        return std::string(text);
    }
    static constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
    if (measure(kEllipsis) > maxWidth) {
        return {};
    }
    std::vector<size_t> boundaries;
    boundaries.reserve(text.size() + 1u);
    boundaries.push_back(0u);
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        size_t step = 1u;
        if ((lead & 0x80u) == 0u) {
            step = 1u;
        } else if ((lead & 0xE0u) == 0xC0u) {
            step = 2u;
        } else if ((lead & 0xF0u) == 0xE0u) {
            step = 3u;
        } else if ((lead & 0xF8u) == 0xF0u) {
            step = 4u;
        }
        i = std::min(text.size(), i + step);
        boundaries.push_back(i);
    }

    size_t lo = 0u;
    size_t hi = boundaries.size() - 1u;
    size_t best = 0u;
    std::string candidate;
    while (lo <= hi) {
        const size_t mid = lo + (hi - lo) / 2u;
        candidate.assign(text.substr(0u, boundaries[mid]));
        candidate.append(kEllipsis);
        if (measure(candidate) <= maxWidth) {
            best = mid;
            lo = mid + 1u;
        } else {
            if (mid == 0u) {
                break;
            }
            hi = mid - 1u;
        }
    }
    std::string result(text.substr(0u, boundaries[best]));
    result.append(kEllipsis);
    return result;
}

} // namespace island::i18n_layout
