#pragma once

#include "cc/theme.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace dotisle::cc {

struct HslColor {
    float h = 0.0f; // 0..360
    float s = 0.0f; // 0..100
    float l = 0.0f; // 0..100
};

struct MonetPalette {
    Color seed;
    Color primary;       // WCAG AA (>= 4.5:1) against white/onAccent
    Color primaryEnd;    // Gradient companion stop
    Color primarySoft;   // Soft translucent container fill
    Color secondary;     // Harmonic analogous tone
    Color tertiary;      // Complementary luminous highlight
    Color surfaceTint;   // Ambient frosted glow tint
};

struct ColorSwatchPreset {
    std::string_view id;
    std::string_view name;
    std::string_view hex;
    uint32_t rgb = 0;
};

struct FontPreset {
    std::string_view id;
    std::string_view familyValue;  // Stored in IslandFontFamily ("" = default Noto Sans SC)
    std::string_view displayName;
    std::string_view subtitle;
    std::string_view specimen;     // Short typographic specimen e.g. "Aa 永"
    std::string_view cssFallback;  // CSS font-family stack for SVG preview
};

inline constexpr std::size_t kColorSwatchCount = 8;
inline constexpr std::size_t kFontPresetCount = 6;

[[nodiscard]] bool isValidHexColor(std::string_view hex) noexcept;
[[nodiscard]] uint32_t parseHexColor(std::string_view hex, uint32_t fallbackRgb = 0x1668E8u) noexcept;
[[nodiscard]] std::string formatHexColor(uint32_t rgb);
[[nodiscard]] std::string normalizeHexColor(std::string_view hex, std::string_view fallback = "#A9E6CD");

[[nodiscard]] HslColor rgbToHsl(uint32_t rgb) noexcept;
[[nodiscard]] uint32_t hslToRgb(float hueDeg, float satPct, float lightPct) noexcept;

[[nodiscard]] MonetPalette deriveMonetPalette(uint32_t seedRgb, ThemeMode mode, bool highContrast = false) noexcept;

[[nodiscard]] const std::array<ColorSwatchPreset, kColorSwatchCount>& colorSwatchPresets() noexcept;
[[nodiscard]] const std::array<FontPreset, kFontPresetCount>& fontPresets() noexcept;
[[nodiscard]] const FontPreset& resolveFontPreset(std::string_view familyValue) noexcept;

} // namespace dotisle::cc
