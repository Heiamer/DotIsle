#include "cc/appearance_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dotisle::cc {

namespace {

int hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

float wrapHue(float h) noexcept {
    float wrapped = std::fmod(h, 360.0f);
    if (wrapped < 0.0f) wrapped += 360.0f;
    return wrapped;
}

float hue2rgb(float p, float q, float t) noexcept {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

} // namespace

bool isValidHexColor(std::string_view hex) noexcept {
    if (hex.size() != 7 || hex[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i) {
        if (hexNibble(hex[i]) < 0) return false;
    }
    return true;
}

uint32_t parseHexColor(std::string_view hex, uint32_t fallbackRgb) noexcept {
    if (!isValidHexColor(hex)) return fallbackRgb & 0xFFFFFFu;
    uint32_t val = 0;
    for (std::size_t i = 1; i < 7; ++i) {
        val = (val << 4) | static_cast<uint32_t>(hexNibble(hex[i]));
    }
    return val;
}

std::string formatHexColor(uint32_t rgb) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%06X", rgb & 0xFFFFFFu);
    return std::string(buf);
}

std::string normalizeHexColor(std::string_view hex, std::string_view fallback) {
    if (isValidHexColor(hex)) {
        return formatHexColor(parseHexColor(hex));
    }
    return formatHexColor(parseHexColor(fallback, 0xA9E6CDu));
}

HslColor rgbToHsl(uint32_t rgb) noexcept {
    const float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFFu) / 255.0f;

    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    const float delta = maxC - minC;
    const float l = (maxC + minC) * 0.5f;

    float h = 0.0f;
    float s = 0.0f;
    if (delta > 1e-5f) {
        s = delta / (1.0f - std::abs(2.0f * l - 1.0f));
        if (maxC == r) {
            h = 60.0f * std::fmod((g - b) / delta, 6.0f);
        } else if (maxC == g) {
            h = 60.0f * (((b - r) / delta) + 2.0f);
        } else {
            h = 60.0f * (((r - g) / delta) + 4.0f);
        }
        h = wrapHue(h);
    }

    return HslColor{h, std::clamp(s * 100.0f, 0.0f, 100.0f), std::clamp(l * 100.0f, 0.0f, 100.0f)};
}

uint32_t hslToRgb(float hueDeg, float satPct, float lightPct) noexcept {
    const float h = wrapHue(hueDeg) / 360.0f;
    const float s = std::clamp(satPct, 0.0f, 100.0f) / 100.0f;
    const float l = std::clamp(lightPct, 0.0f, 100.0f) / 100.0f;

    float r = l;
    float g = l;
    float b = l;
    if (s > 1e-5f) {
        const float q = (l < 0.5f) ? (l * (1.0f + s)) : (l + s - l * s);
        const float p = 2.0f * l - q;
        r = hue2rgb(p, q, h + 1.0f / 3.0f);
        g = hue2rgb(p, q, h);
        b = hue2rgb(p, q, h - 1.0f / 3.0f);
    }

    const auto toByte = [](float v) -> uint32_t {
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return (toByte(r) << 16) | (toByte(g) << 8) | toByte(b);
}

MonetPalette deriveMonetPalette(uint32_t seedRgb, ThemeMode mode, bool highContrast) noexcept {
    const HslColor hsl = rgbToHsl(seedRgb);
    const float sat = std::clamp(hsl.s, 18.0f, 90.0f);

    // Ensure WCAG 2.2 AA (>= 4.5:1) contrast of white text over both primary and primaryEnd gradient stops
    const Color white = Color::fromHex(0xFFFFFFu);
    float primaryL = (mode == ThemeMode::Light) ? 42.0f : 44.0f;
    if (highContrast) {
        primaryL = std::min(primaryL, 34.0f);
    }
    Color primary = Color::fromHex(hslToRgb(hsl.h, sat, primaryL));
    while (contrastRatio(white, primary) < 4.65f && primaryL > 16.0f) {
        primaryL -= 2.0f;
        primary = Color::fromHex(hslToRgb(hsl.h, sat, primaryL));
    }

    float endL = std::clamp(primaryL + 5.0f, 18.0f, 54.0f);
    Color primaryEnd = Color::fromHex(hslToRgb(wrapHue(hsl.h + 10.0f), std::min(95.0f, sat + 6.0f), endL));
    while (contrastRatio(white, primaryEnd) < 4.55f && endL > 16.0f) {
        endL -= 2.0f;
        primaryEnd = Color::fromHex(hslToRgb(wrapHue(hsl.h + 10.0f), std::min(95.0f, sat + 6.0f), endL));
    }
    const Color primarySoft = Color::fromHex(hslToRgb(hsl.h, sat, mode == ThemeMode::Light ? 52.0f : 60.0f),
                                             mode == ThemeMode::Light ? 0.12f : 0.20f);
    const Color secondary = Color::fromHex(hslToRgb(wrapHue(hsl.h + 28.0f), std::clamp(sat * 0.85f, 20.0f, 82.0f),
                                                    mode == ThemeMode::Light ? 52.0f : 64.0f));
    const Color tertiary = Color::fromHex(hslToRgb(wrapHue(hsl.h - 32.0f), std::clamp(sat * 0.90f, 22.0f, 86.0f),
                                                   mode == ThemeMode::Light ? 56.0f : 68.0f));
    const Color surfaceTint =
        Color::fromHex(hslToRgb(hsl.h, std::clamp(sat * 0.72f, 16.0f, 76.0f), mode == ThemeMode::Light ? 84.0f : 32.0f),
                       mode == ThemeMode::Light ? 0.45f : 0.36f);

    return MonetPalette{
        .seed = Color::fromHex(seedRgb),
        .primary = primary,
        .primaryEnd = primaryEnd,
        .primarySoft = primarySoft,
        .secondary = secondary,
        .tertiary = tertiary,
        .surfaceTint = surfaceTint,
    };
}

const std::array<ColorSwatchPreset, kColorSwatchCount>& colorSwatchPresets() noexcept {
    static constexpr std::array<ColorSwatchPreset, kColorSwatchCount> kPresets = {{
        {"swatch_blue", "海屿晴蓝", "#2563EB", 0x2563EBu},
        {"swatch_mint", "薄荷青屿", "#A9E6CD", 0xA9E6CDu},
        {"swatch_cyan", "冰川湖青", "#0EA5E9", 0x0EA5E9u},
        {"swatch_emerald", "森屿翠绿", "#10B981", 0x10B981u},
        {"swatch_indigo", "星云靛紫", "#6366F1", 0x6366F1u},
        {"swatch_rose", "霞光樱粉", "#EC4899", 0xEC4899u},
        {"swatch_amber", "落日琥珀", "#F59E0B", 0xF59E0Bu},
        {"swatch_slate", "钛银雾灰", "#64748B", 0x64748Bu},
    }};
    return kPresets;
}

const std::array<FontPreset, kFontPresetCount>& fontPresets() noexcept {
    static constexpr std::array<FontPreset, kFontPresetCount> kPresets = {{
        {"font_noto", "", "思源黑体（默认）", "内置中英无衬线 · 均衡清晰", "Aa 永",
         "'Noto Sans CJK SC', 'Noto Sans SC', 'Microsoft YaHei UI', sans-serif"},
        {"font_segoe", "Segoe UI Variable", "Segoe UI Variable", "Windows 11 原生 · 现代利落", "Aa 晴",
         "'Segoe UI Variable', 'Segoe UI', 'Noto Sans CJK SC', sans-serif"},
        {"font_yahei", "Microsoft YaHei UI", "微软雅黑 UI", "经典中文排版 · 稳重耐读", "Aa 屿",
         "'Microsoft YaHei UI', 'Noto Sans CJK SC', sans-serif"},
        {"font_mono", "Space Mono", "Space Mono", "内置等宽字体 · 节拍律动", "01:24",
         "'Space Mono', 'Cascadia Mono', 'Noto Sans CJK SC', monospace"},
        {"font_doto", "Doto", "Doto 点阵", "内置点阵像素 · 轻潮个性", "88:42",
         "'Doto', 'Space Mono', 'Noto Sans CJK SC', monospace"},
        {"font_wenkai", "LXGW WenKai", "霞鹜文楷", "人文手写楷韵 · 抒情歌词", "Aa 诗",
         "'LXGW WenKai', 'Noto Serif CJK SC', 'Microsoft YaHei UI', serif"},
    }};
    return kPresets;
}

const FontPreset& resolveFontPreset(std::string_view familyValue) noexcept {
    const auto& presets = fontPresets();
    if (familyValue.empty() || familyValue == "Noto Sans SC") {
        return presets[0];
    }
    for (const auto& p : presets) {
        if (p.familyValue == familyValue) return p;
    }
    return presets[0];
}

} // namespace dotisle::cc
