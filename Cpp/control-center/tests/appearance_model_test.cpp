#include "cc/appearance_model.h"

#include "test_check.h"
#include <cmath>
#include <iostream>

int main() {
    using namespace dotisle::cc;

    // 1. Hex validation, parsing & normalization
    CC_CHECK(isValidHexColor("#A9E6CD"));
    CC_CHECK(isValidHexColor("#0f172a"));
    CC_CHECK(!isValidHexColor("A9E6CD"));
    CC_CHECK(!isValidHexColor("#12345"));
    CC_CHECK(!isValidHexColor("#GGGGGG"));
    CC_CHECK(parseHexColor("#2563EB") == 0x2563EBu);
    CC_CHECK(parseHexColor("invalid", 0x112233u) == 0x112233u);
    CC_CHECK(formatHexColor(0x0A1B2Cu) == "#0A1B2C");
    CC_CHECK(normalizeHexColor("#a9e6cd") == "#A9E6CD");
    CC_CHECK(normalizeHexColor("bad", "#2563EB") == "#2563EB");

    // 2. RGB <-> HSL round-trip accuracy
    for (uint32_t sample : {0x2563EBu, 0xA9E6CDu, 0x10B981u, 0xEC4899u, 0xF59E0Bu, 0x6366F1u}) {
        const HslColor hsl = rgbToHsl(sample);
        const uint32_t back = hslToRgb(hsl.h, hsl.s, hsl.l);
        const int dr = std::abs(static_cast<int>((sample >> 16) & 0xFFu) - static_cast<int>((back >> 16) & 0xFFu));
        const int dg = std::abs(static_cast<int>((sample >> 8) & 0xFFu) - static_cast<int>((back >> 8) & 0xFFu));
        const int db = std::abs(static_cast<int>(sample & 0xFFu) - static_cast<int>(back & 0xFFu));
        CC_CHECK(dr <= 2 && dg <= 2 && db <= 2);
    }

    // 3. Curated ColorOS 17 swatch presets + Monet palette derivation WCAG AA contrast guarantee
    const auto& swatches = colorSwatchPresets();
    CC_CHECK(swatches.size() == kColorSwatchCount);
    const Color white = Color::fromHex(0xFFFFFFu);
    for (const auto& sw : swatches) {
        CC_CHECK(isValidHexColor(sw.hex));
        CC_CHECK(parseHexColor(sw.hex) == sw.rgb);
        for (ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            const MonetPalette pal = deriveMonetPalette(sw.rgb, mode, false);
            CC_CHECK(contrastRatio(white, pal.primary) >= 4.5f);

            const MonetPalette palHC = deriveMonetPalette(sw.rgb, mode, true);
            CC_CHECK(contrastRatio(white, palHC.primary) >= 4.5f);
        }
    }

    // 4. Font presets & fallback resolution
    const auto& fonts = fontPresets();
    CC_CHECK(fonts.size() == kFontPresetCount);
    CC_CHECK(resolveFontPreset("").id == "font_noto");
    CC_CHECK(resolveFontPreset("Noto Sans SC").id == "font_noto");
    CC_CHECK(resolveFontPreset("Space Mono").id == "font_mono");
    CC_CHECK(resolveFontPreset("Doto").id == "font_doto");
    CC_CHECK(resolveFontPreset("LXGW WenKai").id == "font_wenkai");
    CC_CHECK(resolveFontPreset("UnknownFont").id == "font_noto");

    std::cout << "appearance_model_test PASSED\n";
    return 0;
}
