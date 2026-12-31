#pragma once

// 纯 C++23 macOS 桌面小组件紧凑尺寸分级与安全预算核心（零 Win32/Skia 依赖）。

#include <algorithm>
#include <cstdint>

namespace island::macos_layout {

/// macOS 桌面小组件物理尺寸分级：
/// - CompactSquare: 1x1 极简方格（w < 120 && h < 100）
/// - CompactBar: 2x1 / 4x1 矮条形（w >= 120 && h < 100）
/// - Standard: 2x2 / 4x2 / 4x4 标准尺寸（h >= 100）
enum class MacosWidgetTier : std::uint8_t {
    CompactSquare = 0,
    CompactBar,
    Standard,
};

[[nodiscard]] constexpr MacosWidgetTier classifyMacosWidgetTier(float dipW, float dipH) noexcept {
    if (dipH < 100.f) {
        return dipW < 120.f ? MacosWidgetTier::CompactSquare : MacosWidgetTier::CompactBar;
    }
    return MacosWidgetTier::Standard;
}

/// weatherForecast 4x2 双栏横向预算（严格保证 padL + leftW + gap + divider + gap + rightW + padR <= dipW）。
struct WeatherForecastMediumBudget {
    float padX = 12.f;
    float padTop = 12.f;
    float padBottom = 11.f;
    float colGap = 10.f;
    float leftWidth = 118.f;
    float rightWidth = 177.f;
    float dayLabelWidth = 28.f;
    float iconSize = 15.f;
    float tempWidth = 24.f;
    float barWidth = 34.f;
    float rowGap = 5.f;
    bool fitsWithinCard = true;
};

[[nodiscard]] constexpr WeatherForecastMediumBudget computeWeatherForecastMediumBudget(float dipW) noexcept {
    WeatherForecastMediumBudget b{};
    b.padX = 12.f;
    b.padTop = 12.f;
    b.padBottom = 11.f;
    b.colGap = 10.f;
    b.leftWidth = (dipW <= 345.f) ? 116.f : 126.f;
    constexpr float kDividerW = 1.f;
    const float innerW = std::max(0.f, dipW - b.padX * 2.f);
    b.rightWidth = std::max(0.f, innerW - b.leftWidth - b.colGap * 2.f - kDividerW);
    b.dayLabelWidth = 28.f;
    b.iconSize = 15.f;
    b.tempWidth = 24.f;
    b.rowGap = 4.f;
    const float fixedRowW = b.dayLabelWidth + b.iconSize + b.tempWidth * 2.f + b.rowGap * 4.f;
    b.barWidth = std::max(24.f, b.rightWidth - fixedRowW);
    const float totalUsed = b.padX * 2.f + b.leftWidth + b.colGap * 2.f + kDividerW + fixedRowW + b.barWidth;
    b.fitsWithinCard = (totalUsed <= dipW + 0.5f);
    return b;
}

/// 紧凑模式音量滑块几何（1x1 竖向单柱带 slider:volume:v；2x1/4x1 横向条带 slider:volume:h）。
struct CompactVolumeLayout {
    bool isVertical = false;
    const char* hitTag = "slider:volume:h";
    float padX = 12.f;
    float padY = 8.f;
    float trackWidth = 60.f;
    float trackHeight = 14.f;
    bool showPercentText = true;
    bool fitsWithinCard = true;
};

[[nodiscard]] constexpr CompactVolumeLayout computeCompactVolumeLayout(float dipW, float dipH) noexcept {
    CompactVolumeLayout out{};
    const auto tier = classifyMacosWidgetTier(dipW, dipH);
    if (tier == MacosWidgetTier::CompactSquare) {
        out.isVertical = true;
        out.hitTag = "slider:volume:v";
        out.padX = 8.f;
        out.padY = 8.f;
        out.trackWidth = std::max(24.f, dipW - out.padX * 2.f);
        out.trackHeight = std::max(24.f, dipH - out.padY * 2.f);
        out.showPercentText = true;
        out.fitsWithinCard = (out.trackWidth + out.padX * 2.f <= dipW + 0.5f) &&
                             (out.trackHeight + out.padY * 2.f <= dipH + 0.5f);
        return out;
    }
    out.isVertical = false;
    out.hitTag = "slider:volume:h";
    out.padX = 12.f;
    out.padY = 8.f;
    constexpr float kIconW = 16.f;
    constexpr float kPctW = 36.f;
    constexpr float kGap = 8.f;
    out.showPercentText = (dipW >= 150.f);
    const float reserved = out.padX * 2.f + kIconW + kGap + (out.showPercentText ? (kGap + kPctW) : 0.f);
    out.trackWidth = std::max(28.f, dipW - reserved);
    out.trackHeight = 16.f;
    out.fitsWithinCard = (reserved + out.trackWidth <= dipW + 0.5f) && (out.trackHeight + out.padY * 2.f <= dipH + 0.5f);
    return out;
}

/// 矮条形/1x1 组件纵向安全预算（确保 padY*2 + contentH <= dipH）。
struct CompactHeightBudget {
    float padX = 10.f;
    float padY = 8.f;
    float maxContentHeight = 60.f;
    bool showSecondaryLine = false;
};

[[nodiscard]] constexpr CompactHeightBudget computeCompactHeightBudget(float dipW, float dipH) noexcept {
    CompactHeightBudget b{};
    const auto tier = classifyMacosWidgetTier(dipW, dipH);
    b.padX = (tier == MacosWidgetTier::CompactSquare) ? 8.f : 12.f;
    b.padY = (tier == MacosWidgetTier::CompactSquare) ? 8.f : 10.f;
    b.maxContentHeight = std::max(16.f, dipH - b.padY * 2.f);
    b.showSecondaryLine = (tier == MacosWidgetTier::CompactBar && dipW >= 160.f && b.maxContentHeight >= 40.f);
    return b;
}

} // namespace island::macos_layout
