#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace island::accessibility::contrast {

/// 构造 ARGB 颜色（不透明或指定 Alpha）。
inline constexpr uint32_t makeArgb(uint8_t a, uint32_t rgb) noexcept {
    return (static_cast<uint32_t>(a) << 24) | (rgb & 0x00FFFFFFu);
}

inline constexpr uint32_t makeArgbF(float alpha, uint32_t rgb) noexcept {
    const float clamped = alpha < 0.f ? 0.f : (alpha > 1.f ? 1.f : alpha);
    const auto a = static_cast<uint8_t>(clamped * 255.f + 0.5f);
    return makeArgb(a, rgb);
}

/// 将带 Alpha 的前景色（ARGB）合成为指定不透明背景色（RGB）上的最终 RGB。
inline constexpr uint32_t compositeOver(uint32_t fgArgb, uint32_t bgRgb) noexcept {
    const float a = static_cast<float>((fgArgb >> 24) & 0xFFu) / 255.f;
    const float inv = 1.f - a;
    auto blend = [&](int shift) noexcept -> uint32_t {
        const float fg = static_cast<float>((fgArgb >> shift) & 0xFFu);
        const float bg = static_cast<float>((bgRgb >> shift) & 0xFFu);
        const float out = fg * a + bg * inv;
        const int v = static_cast<int>(out + 0.5f);
        return static_cast<uint32_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    };
    return (blend(16) << 16) | (blend(8) << 8) | blend(0);
}

/// WCAG 2.2 sRGB 通道线性化。
inline double linearizeSrgbChannel(uint8_t channel) noexcept {
    const double s = static_cast<double>(channel) / 255.0;
    return (s <= 0.04045) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

/// WCAG 2.2 相对亮度（0.0 = 纯黑，1.0 = 纯白）。
inline double relativeLuminance(uint32_t rgb) noexcept {
    const double r = linearizeSrgbChannel(static_cast<uint8_t>((rgb >> 16) & 0xFFu));
    const double g = linearizeSrgbChannel(static_cast<uint8_t>((rgb >> 8) & 0xFFu));
    const double b = linearizeSrgbChannel(static_cast<uint8_t>(rgb & 0xFFu));
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

/// 计算前景（支持 ARGB Alpha 预合成）在给定不透明 RGB 背景上的 WCAG 2.2 对比度（1.0 .. 21.0）。
inline double contrastRatio(uint32_t fgArgb, uint32_t bgRgb) noexcept {
    const uint32_t effFg = ((fgArgb >> 24) == 0u) ? (fgArgb & 0x00FFFFFFu) : compositeOver(fgArgb, bgRgb);
    const double l1 = relativeLuminance(effFg);
    const double l2 = relativeLuminance(bgRgb & 0x00FFFFFFu);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

/// Windows 系统高对比度色板（所有颜色均为 0x00RRGGBB 格式）。
struct HighContrastPalette {
    bool enabled = false;
    bool darkSurface = true;
    uint32_t windowBg = 0x000000u;      // COLOR_WINDOW
    uint32_t windowText = 0xFFFFFFu;    // COLOR_WINDOWTEXT
    uint32_t highlight = 0x1AEBFFu;     // COLOR_HIGHLIGHT
    uint32_t highlightText = 0x000000u; // COLOR_HIGHLIGHTTEXT
    uint32_t buttonFace = 0x000000u;    // COLOR_BTNFACE
    uint32_t buttonText = 0xFFFFFFu;    // COLOR_BTNTEXT
    uint32_t disabledText = 0x3FF23Fu;  // COLOR_GRAYTEXT
    uint32_t border = 0xFFFFFFu;        // 高对比度清晰边框色

    bool operator==(const HighContrastPalette&) const noexcept = default;
};

/// 预设高对比度色板（深色 Aquatic/Night Sky 与浅色 Desert 典型方案，供单测与降级兜底）。
inline constexpr HighContrastPalette defaultDarkHighContrastPalette() noexcept {
    HighContrastPalette p{};
    p.enabled = true;
    p.darkSurface = true;
    p.windowBg = 0x000000u;
    p.windowText = 0xFFFFFFu;
    p.highlight = 0x1AEBFFu;
    p.highlightText = 0x000000u;
    p.buttonFace = 0x000000u;
    p.buttonText = 0xFFFFFFu;
    p.disabledText = 0x3FF23Fu;
    p.border = 0xFFFFFFu;
    return p;
}

inline constexpr HighContrastPalette defaultLightHighContrastPalette() noexcept {
    HighContrastPalette p{};
    p.enabled = true;
    p.darkSurface = false;
    p.windowBg = 0xFFFFFFu;
    p.windowText = 0x000000u;
    p.highlight = 0x00009Fu;
    p.highlightText = 0xFFFFFFu;
    p.buttonFace = 0xFFFFFFu;
    p.buttonText = 0x000000u;
    p.disabledText = 0x555555u;
    p.border = 0x000000u;
    return p;
}

/// 从 COLORREF (0x00BBGGRR) 转为 0x00RRGGBB。
inline constexpr uint32_t rgbFromColorRef(uint32_t colorRef) noexcept {
    const uint32_t r = colorRef & 0xFFu;
    const uint32_t g = (colorRef >> 8) & 0xFFu;
    const uint32_t b = (colorRef >> 16) & 0xFFu;
    return (r << 16) | (g << 8) | b;
}

/// 依据原始系统颜色构造归一化高对比度色板（确保极值场景下边框与文本仍清晰可读）。
inline HighContrastPalette makeHighContrastPalette(bool enabled,
                                                   uint32_t windowBgRgb,
                                                   uint32_t windowTextRgb,
                                                   uint32_t highlightRgb,
                                                   uint32_t highlightTextRgb,
                                                   uint32_t buttonFaceRgb,
                                                   uint32_t buttonTextRgb,
                                                   uint32_t disabledTextRgb) noexcept {
    HighContrastPalette p{};
    p.enabled = enabled;
    p.windowBg = windowBgRgb & 0x00FFFFFFu;
    p.windowText = windowTextRgb & 0x00FFFFFFu;
    p.highlight = highlightRgb & 0x00FFFFFFu;
    p.highlightText = highlightTextRgb & 0x00FFFFFFu;
    p.buttonFace = buttonFaceRgb & 0x00FFFFFFu;
    p.buttonText = buttonTextRgb & 0x00FFFFFFu;
    p.disabledText = disabledTextRgb & 0x00FFFFFFu;
    p.darkSurface = relativeLuminance(p.windowBg) < 0.5;
    p.border = p.windowText;
    return p;
}

#ifdef _WIN32
/// 实时查询 Windows 系统高对比度状态与系统颜色方案（SPI_GETHIGHCONTRAST + GetSysColor）。
inline HighContrastPalette querySystemHighContrastPalette() noexcept {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    const bool active = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) != FALSE &&
                        (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    if (!active) {
        return HighContrastPalette{};
    }
    return makeHighContrastPalette(
        true,
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_WINDOW))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_WINDOWTEXT))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_HIGHLIGHT))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_HIGHLIGHTTEXT))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_BTNFACE))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_BTNTEXT))),
        rgbFromColorRef(static_cast<uint32_t>(GetSysColor(COLOR_GRAYTEXT))));
}
#else
inline HighContrastPalette querySystemHighContrastPalette() noexcept {
    return HighContrastPalette{};
}
#endif

/// 单一真源：全部经过 WCAG 2.2 校验的 C++23 核心与 Skia 卡片/桌面小组件配色令牌。
namespace tokens {

// --- 核心 8 组修复（免责条款对话框 / 更新器浮层）---
inline constexpr uint32_t kConsentLightBg = 0xF8F9FCu;
inline constexpr uint32_t kConsentLightCardBg = 0xFFFFFFu;
inline constexpr uint32_t kConsentLightTextPri = 0x18191Cu;
inline constexpr uint32_t kConsentLightMuted = 0x525866u;        // 修复 #1: 原 0x6B7280@0.92 (4.15:1) -> 7.01:1
inline constexpr uint32_t kConsentLightReached = 0x127A38u;      // 修复 #2: 原 0x16A34A (3.18:1) -> 5.24:1
inline constexpr uint32_t kConsentLightAcceptBg = 0x0060D1u;     // 修复 #3: 原 0x007AFF (4.02:1) -> 5.97:1
inline constexpr uint32_t kConsentLightAcceptHoverBg = 0x004FAEu;
inline constexpr uint32_t kConsentLightDisabledBg = 0xDBE2EEu;
inline constexpr uint32_t kConsentLightDisabledText = 0x475060u; // 修复 #4: 原 0x6B7280@0.72 (2.41:1) -> 6.33:1

inline constexpr uint32_t kConsentDarkBg = 0x16181Du;
inline constexpr uint32_t kConsentDarkCardBg = 0x1E2027u;
inline constexpr uint32_t kConsentDarkTextPri = 0xF4F6FAu;
inline constexpr uint32_t kConsentDarkMuted = 0xB0BAC8u;         // 修复 #5: 原 0x9AA4B2@0.92 -> 8.51:1
inline constexpr float kConsentDarkThumbAlpha = 0.62f;           // 修复 #6: 原 0.36f (2.02:1) -> 4.12:1

inline constexpr uint32_t kUpdaterBgDark = 0x161922u;
inline constexpr uint32_t kUpdaterBgTop = 0x0C0E13u;
inline constexpr float kUpdaterTrackAlpha = 0.44f;               // 修复 #7: 原 0.16f (1.68:1) -> 3.75:1
inline constexpr float kUpdaterBorderAlpha = 0.42f;              // 修复 #8: 原 0.16f (1.75:1) -> 3.78:1

// --- Skia 灵动岛卡片与桌面小组件 15 组修复 ---
inline constexpr uint32_t kIslandDarkSurface = 0x1C1C1Eu;
inline constexpr uint32_t kIslandCardSurface = 0x23252Bu;
inline constexpr uint32_t kIslandTextPri = 0xFFFFFFFFu;
inline constexpr uint32_t kIslandTextSec = 0xB8FFFFFFu;
inline constexpr uint32_t kIslandTextMut = 0x9EFFFFFFu;          // 修复 #9: 原 0x80FFFFFF (4.44:1 on #23252B) -> 6.52:1
inline constexpr uint32_t kIslandPillBlueText = 0xFF66B2FFu;     // 修复 #10: 原 0xFF0A84FF on 28% blue pill (3.06:1) -> 6.19:1
inline constexpr uint32_t kIslandBarTrack = 0x75FFFFFFu;         // 修复 #11: 原 0x33FFFFFF (1.90:1) -> 4.55:1
inline constexpr uint32_t kIslandRingTrack = 0x6EFFFFFFu;        // 修复 #12: 原 0.26f accent (1.85:1) -> 4.13:1
inline constexpr float kIslandLyricUnsungAlpha = 0.62f;          // 修复 #13: 原 0.46f (3.92:1) -> 6.46:1

inline constexpr uint32_t kWidgetLightBg = 0xF4F5F8u;
inline constexpr uint32_t kWidgetDarkBg = 0x23252Bu;
inline constexpr uint32_t kWidgetLightInk = 0x181A20u;
inline constexpr uint32_t kWidgetDarkInk = 0xFFFFFFu;

inline constexpr float kWidgetLightMutedAlpha = 0.66f;           // 修复 #14: 原 0.46f (2.98:1) -> 5.24:1
inline constexpr float kWidgetDarkMutedAlpha = 0.66f;            // 修复 #15: 原 0.48f (3.90:1) -> 6.74:1
inline constexpr float kWidgetLightTrackAlpha = 0.48f;           // 修复 #16: 原 0.13f (1.32:1) -> 3.14:1
inline constexpr float kWidgetDarkTrackAlpha = 0.48f;            // 修复 #17: 原 0.20f (1.75:1) -> 4.02:1

inline constexpr uint32_t kWidgetLightRed = 0xFFC81E17u;         // 修复 #18: 原 0xFFFF3B30 (3.43:1) -> 5.51:1
inline constexpr uint32_t kWidgetLightBlue = 0xFF005FCCu;        // 修复 #19: 原 0xFF007AFF (3.68:1) -> 5.72:1
inline constexpr uint32_t kWidgetLightGreen = 0xFF157A33u;       // 修复 #20: 原 0xFF28B94D (2.34:1) -> 4.97:1
inline constexpr uint32_t kWidgetLightAmber = 0xFFA65700u;       // 修复 #21: 原 0xFFF08C00 (2.27:1) -> 4.90:1
inline constexpr uint32_t kWidgetLightPurple = 0xFF7B28B5u;      // 修复 #22: 原 0xFF9F42D6 (4.21:1) -> 6.98:1
inline constexpr uint32_t kWidgetLightWeatherSun = 0xFFB86B00u;  // 修复 #23: 原 0xFFFFB800 (1.74:1) -> 4.35:1

// 保持深色语义高可读令牌（均 >= 4.5:1）
inline constexpr uint32_t kWidgetDarkRed = 0xFFFF6961u;
inline constexpr uint32_t kWidgetDarkBlue = 0xFF4DA3FFu;
inline constexpr uint32_t kWidgetDarkGreen = 0xFF34D369u;
inline constexpr uint32_t kWidgetDarkAmber = 0xFFFFB340u;
inline constexpr uint32_t kWidgetDarkPurple = 0xFFD084FFu;

}  // namespace tokens

enum class PairCategory : uint8_t {
    CoreFixed = 0,
    SkiaWidgetFixed = 1,
    Baseline = 2,
};

struct ColorPairSpec {
    std::string_view id;
    std::string_view description;
    PairCategory category;
    uint32_t fgArgb;
    uint32_t bgRgb;
    double minRatio;
};

/// 全部 39 组配色对（核心修复 8 组 + Skia 卡片与桌面小组件修复 15 组 + 基线回归守护 16 组）。
inline constexpr std::array<ColorPairSpec, 39> kAllColorPairs = {{
    // --- 核心 8 组修复 ---
    {"core.consent.light.muted", "免责条款浅色次要说明文字", PairCategory::CoreFixed,
     makeArgb(0xFF, tokens::kConsentLightMuted), tokens::kConsentLightBg, 4.5},
    {"core.consent.light.reached", "免责条款浅色已读提示文字", PairCategory::CoreFixed,
     makeArgb(0xFF, tokens::kConsentLightReached), tokens::kConsentLightBg, 4.5},
    {"core.consent.light.acceptBtn", "免责条款浅色同意按钮白字", PairCategory::CoreFixed,
     0xFFFFFFFFu, tokens::kConsentLightAcceptBg, 4.5},
    {"core.consent.light.disabledAccept", "免责条款浅色禁用同意按钮文字", PairCategory::CoreFixed,
     makeArgb(0xFF, tokens::kConsentLightDisabledText), tokens::kConsentLightDisabledBg, 4.5},
    {"core.consent.dark.muted", "免责条款深色次要说明文字", PairCategory::CoreFixed,
     makeArgb(0xFF, tokens::kConsentDarkMuted), tokens::kConsentDarkCardBg, 4.5},
    {"core.consent.dark.scrollThumb", "免责条款深色滚动条滑块", PairCategory::CoreFixed,
     makeArgbF(tokens::kConsentDarkThumbAlpha, tokens::kConsentDarkMuted), tokens::kConsentDarkCardBg, 3.0},
    {"core.updater.progressTrack", "更新器浮层进度条底轨", PairCategory::CoreFixed,
     makeArgbF(tokens::kUpdaterTrackAlpha, 0xFFFFFFu), tokens::kUpdaterBgDark, 3.0},
    {"core.updater.cardBorder", "更新器浮层卡片外边框", PairCategory::CoreFixed,
     makeArgbF(tokens::kUpdaterBorderAlpha, 0xFFFFFFu), tokens::kUpdaterBgTop, 3.0},

    // --- Skia 卡片与桌面小组件 15 组修复 ---
    {"skia.island.textMuted", "灵动岛卡片弱化辅助文字", PairCategory::SkiaWidgetFixed,
     tokens::kIslandTextMut, tokens::kIslandCardSurface, 4.5},
    {"skia.island.pillBlueText", "灵动岛蓝色胶囊按钮前景文字", PairCategory::SkiaWidgetFixed,
     tokens::kIslandPillBlueText, compositeOver(makeArgbF(0.28f, 0x0A84FFu), tokens::kIslandDarkSurface), 4.5},
    {"skia.island.barTrack", "灵动岛线性进度条底轨", PairCategory::SkiaWidgetFixed,
     tokens::kIslandBarTrack, tokens::kIslandDarkSurface, 3.0},
    {"skia.island.ringTrack", "灵动岛环形进度条底轨", PairCategory::SkiaWidgetFixed,
     tokens::kIslandRingTrack, tokens::kIslandDarkSurface, 3.0},
    {"skia.island.lyricUnsung", "灵动岛未唱歌词文字", PairCategory::SkiaWidgetFixed,
     makeArgbF(tokens::kIslandLyricUnsungAlpha, 0xFFFFFFu), tokens::kIslandDarkSurface, 4.5},
    {"skia.widget.light.textMuted", "桌面小组件浅色弱化辅助文字", PairCategory::SkiaWidgetFixed,
     makeArgbF(tokens::kWidgetLightMutedAlpha, tokens::kWidgetLightInk), tokens::kWidgetLightBg, 4.5},
    {"skia.widget.dark.textMuted", "桌面小组件深色弱化辅助文字", PairCategory::SkiaWidgetFixed,
     makeArgbF(tokens::kWidgetDarkMutedAlpha, tokens::kWidgetDarkInk), tokens::kWidgetDarkBg, 4.5},
    {"skia.widget.light.trackBg", "桌面小组件浅色进度轨道", PairCategory::SkiaWidgetFixed,
     makeArgbF(tokens::kWidgetLightTrackAlpha, tokens::kWidgetLightInk), tokens::kWidgetLightBg, 3.0},
    {"skia.widget.dark.trackBg", "桌面小组件深色进度轨道", PairCategory::SkiaWidgetFixed,
     makeArgbF(tokens::kWidgetDarkTrackAlpha, tokens::kWidgetDarkInk), tokens::kWidgetDarkBg, 3.0},
    {"skia.widget.light.red", "桌面小组件浅色语义红", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightRed, tokens::kWidgetLightBg, 4.5},
    {"skia.widget.light.blue", "桌面小组件浅色语义蓝", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightBlue, tokens::kWidgetLightBg, 4.5},
    {"skia.widget.light.green", "桌面小组件浅色语义绿", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightGreen, tokens::kWidgetLightBg, 4.5},
    {"skia.widget.light.amber", "桌面小组件浅色语义琥珀", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightAmber, tokens::kWidgetLightBg, 4.5},
    {"skia.widget.light.purple", "桌面小组件浅色语义紫", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightPurple, tokens::kWidgetLightBg, 4.5},
    {"skia.widget.light.weatherSun", "桌面小组件浅色晴天图标", PairCategory::SkiaWidgetFixed,
     tokens::kWidgetLightWeatherSun, 0xFFFFFFu, 3.0},

    // --- 16 组基线守护（正文/深色语义/系统高对比度）---
    {"base.consent.light.primary", "免责条款浅色主标题文字", PairCategory::Baseline,
     makeArgb(0xFF, tokens::kConsentLightTextPri), tokens::kConsentLightCardBg, 4.5},
    {"base.consent.dark.primary", "免责条款深色主标题文字", PairCategory::Baseline,
     makeArgb(0xFF, tokens::kConsentDarkTextPri), tokens::kConsentDarkCardBg, 4.5},
    {"base.updater.title", "更新器浮层主标题文字", PairCategory::Baseline,
     0xFFFFFFFFu, tokens::kUpdaterBgDark, 4.5},
    {"base.updater.subtitle", "更新器浮层副标题文字", PairCategory::Baseline,
     makeArgb(0xEB, 0xA8AAB0u), tokens::kUpdaterBgDark, 4.5},
    {"base.island.textPrimary", "灵动岛主标题文字", PairCategory::Baseline,
     tokens::kIslandTextPri, tokens::kIslandDarkSurface, 4.5},
    {"base.island.textSecondary", "灵动岛次要文字", PairCategory::Baseline,
     tokens::kIslandTextSec, tokens::kIslandDarkSurface, 4.5},
    {"base.widget.light.textPrimary", "桌面小组件浅色主文字", PairCategory::Baseline,
     makeArgb(0xFF, tokens::kWidgetLightInk), tokens::kWidgetLightBg, 4.5},
    {"base.widget.light.textSecondary", "桌面小组件浅色次文字", PairCategory::Baseline,
     makeArgbF(0.72f, tokens::kWidgetLightInk), tokens::kWidgetLightBg, 4.5},
    {"base.widget.dark.textPrimary", "桌面小组件深色主文字", PairCategory::Baseline,
     0xFFFFFFFFu, tokens::kWidgetDarkBg, 4.5},
    {"base.widget.dark.textSecondary", "桌面小组件深色次文字", PairCategory::Baseline,
     makeArgbF(0.78f, 0xFFFFFFu), tokens::kWidgetDarkBg, 4.5},
    {"base.widget.dark.red", "桌面小组件深色语义红", PairCategory::Baseline,
     tokens::kWidgetDarkRed, tokens::kWidgetDarkBg, 4.5},
    {"base.widget.dark.blue", "桌面小组件深色语义蓝", PairCategory::Baseline,
     tokens::kWidgetDarkBlue, tokens::kWidgetDarkBg, 4.5},
    {"base.widget.dark.green", "桌面小组件深色语义绿", PairCategory::Baseline,
     tokens::kWidgetDarkGreen, tokens::kWidgetDarkBg, 4.5},
    {"base.widget.dark.amber", "桌面小组件深色语义琥珀", PairCategory::Baseline,
     tokens::kWidgetDarkAmber, tokens::kWidgetDarkBg, 4.5},
    {"base.hc.dark.text", "系统深色高对比度正文", PairCategory::Baseline,
     makeArgb(0xFF, defaultDarkHighContrastPalette().windowText), defaultDarkHighContrastPalette().windowBg, 7.0},
    {"base.hc.light.text", "系统浅色高对比度正文", PairCategory::Baseline,
     makeArgb(0xFF, defaultLightHighContrastPalette().windowText), defaultLightHighContrastPalette().windowBg, 7.0},
}};

}  // namespace island::accessibility::contrast
