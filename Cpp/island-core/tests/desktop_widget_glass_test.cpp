#include "desktop_widget_glass_core.h"
#include "desktop_widget_lunar.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {

using namespace island::desktop_glass;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

BgraImage makeSolidImage(std::uint32_t w, std::uint32_t h, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    BgraImage img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * h * 4u);
    for (std::size_t i = 0; i < img.pixels.size(); i += 4u) {
        img.pixels[i + 0] = b;
        img.pixels[i + 1] = g;
        img.pixels[i + 2] = r;
        img.pixels[i + 3] = 255u;
    }
    return img;
}

BgraImage makeHighContrastStripeImage(std::uint32_t w, std::uint32_t h) {
    BgraImage img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * h * 4u);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const bool band = ((x + y) / 14u) % 2u == 0u;
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
            img.pixels[idx + 0] = band ? 245u : 28u;
            img.pixels[idx + 1] = band ? 230u : 55u;
            img.pixels[idx + 2] = band ? 120u : 220u;
            img.pixels[idx + 3] = 255u;
        }
    }
    return img;
}

} // namespace

int main() {
    // 1. 材质解析与历史键迁移
    expect(parseMaterialKind(L"liquidGlass") == WidgetMaterialKind::LiquidGlass, "liquidGlass parse");
    expect(parseMaterialKind(L"lumen") == WidgetMaterialKind::LiquidGlass, "legacy lumen -> liquidGlass");
    expect(parseMaterialKind(L"monetFrost") == WidgetMaterialKind::MonetFrost, "monetFrost parse");
    expect(parseMaterialKind(L"acrylic") == WidgetMaterialKind::MonetFrost, "legacy acrylic -> monetFrost");
    expect(parseMaterialKind(L"colorCard") == WidgetMaterialKind::ColorCard, "colorCard parse");
    expect(parseMaterialKind(L"solidDark") == WidgetMaterialKind::SolidDark, "solidDark parse");
    expect(parseMaterialKind(L"solidLight") == WidgetMaterialKind::SolidLight, "solidLight parse");
    expect(materialNeedsBackdrop(WidgetMaterialKind::LiquidGlass), "liquidGlass needs backdrop");
    expect(materialNeedsBackdrop(WidgetMaterialKind::MonetFrost), "monetFrost needs backdrop");
    expect(!materialNeedsBackdrop(WidgetMaterialKind::ColorCard), "colorCard does not need backdrop");
    expect(!materialNeedsBackdrop(WidgetMaterialKind::SolidDark), "solidDark does not need backdrop");
    expect(parseWidgetTheme(L"default") == WidgetTheme::Default, "default widgetTheme parse");
    expect(parseWidgetTheme(L"macos") == WidgetTheme::MacOS, "macos widgetTheme parse");
    expect(parseWidgetThemeUtf8("macos") == WidgetTheme::MacOS, "macos utf8 widgetTheme parse");
    expect(parseWidgetTheme(L"unknown") == WidgetTheme::Default, "unknown widgetTheme falls back to default");
    expect(cornerRadiusForPreset(CornerPreset::Medium, 164.0f, 164.0f, WidgetTheme::Default) == 28.0f, "default medium corner is 28");
    expect(cornerRadiusForPreset(CornerPreset::Medium, 164.0f, 164.0f, WidgetTheme::MacOS) == 27.0f, "macos medium corner is 27");

    // 2. GlassParams 边界裁剪与 NaN/Inf 防御
    {
        GlassParams p;
        p.refraction = 9.0f;
        p.dispersion = -2.0f;
        p.blur = std::numeric_limits<float>::quiet_NaN();
        p.saturation = 5.0f;
        p.specularAngle = -45.0f;
        p.tintStrength = std::numeric_limits<float>::infinity();
        p.liveCaptureFps = 120;
        p.clamp();
        expect(p.refraction == 1.0f, "refraction clamped to 1");
        expect(p.dispersion == 0.0f, "dispersion clamped to 0");
        expect(std::abs(p.blur - 0.55f) < 1e-4f, "NaN blur falls back");
        expect(p.saturation == 2.0f, "saturation clamped to 2");
        expect(std::abs(p.specularAngle - 315.0f) < 1e-3f, "negative angle wraps to 315");
        expect(std::abs(p.tintStrength - 0.32f) < 1e-4f, "Inf tintStrength falls back");
        expect(p.liveCaptureFps == 60u, "liveCaptureFps clamped to 60");
    }

    // 3. 超椭圆 SDF（指数 2.5）几何与法线验证
    {
        const float centerD = superellipseSdf(0.0f, 0.0f, 80.0f, 80.0f, 28.0f);
        const float edgeD = superellipseSdf(80.0f, 0.0f, 80.0f, 80.0f, 28.0f);
        const float cornerOutD = superellipseSdf(80.0f, 80.0f, 80.0f, 80.0f, 28.0f);
        expect(centerD < -70.0f, "center is deep inside superellipse");
        expect(std::abs(edgeD) < 1e-3f, "mid-edge lies on SDF=0");
        expect(cornerOutD > 5.0f, "bounding box corner is outside superellipse");

        float nx = 0.0f, ny = 0.0f;
        superellipseNormal(78.0f, 0.0f, 80.0f, 80.0f, 28.0f, nx, ny);
        expect(std::abs(std::hypot(nx, ny) - 1.0f) < 1e-3f, "normal is unit length");
        expect(nx > 0.95f && std::abs(ny) < 0.1f, "right edge normal points +X");
    }

    // 4. 莫奈壁纸取色：浅薄荷 vs 深蓝夜空对比度与主色相
    {
        auto mintImg = makeSolidImage(64, 64, 150, 238, 205);
        const auto mintPal = extractMonetPalette(mintImg);
        expect(mintPal.preferDarkText, "bright mint wallpaper prefers dark text");
        expect(mintPal.averageLuma > 0.75f, "bright mint wallpaper has high luma");
        const std::uint32_t gMint = (mintPal.seedRgb >> 8) & 0xFFu;
        const std::uint32_t rMint = (mintPal.seedRgb >> 16) & 0xFFu;
        expect(gMint > rMint, "mint seed preserves green dominance");

        auto nightImg = makeSolidImage(64, 64, 22, 34, 68);
        const auto nightPal = extractMonetPalette(nightImg);
        expect(!nightPal.preferDarkText, "dark night wallpaper prefers light text");
        expect(nightPal.averageLuma < 0.25f, "dark night wallpaper has low luma");
    }

    // 5. 流光折射玻璃与莫奈毛玻璃合成验证
    {
        const auto stripeBg = makeHighContrastStripeImage(180, 120);
        const auto monet = extractMonetPalette(stripeBg);

        GlassParams pRefract;
        pRefract.refraction = 0.85f;
        pRefract.dispersion = 0.65f;
        pRefract.blur = 0.45f;
        pRefract.saturation = 1.45f;
        const auto liquid = synthesizeGlassBackdrop(stripeBg, WidgetMaterialKind::LiquidGlass, pRefract, monet, 28.0f, 1.0f);
        expect(liquid.image.valid(), "liquid glass output valid");
        // 四角超椭圆外部必须完全透明（Alpha == 0）
        expect(liquid.image.pixels[3] == 0u, "top-left corner outside superellipse is transparent");
        // 中心像素必须完全不透明（opacity == 1.0）
        const std::size_t centerIdx = (60u * 180u + 90u) * 4u;
        expect(liquid.image.pixels[centerIdx + 3] == 255u, "center pixel alpha is 255");

        GlassParams pNoRefract = pRefract;
        pNoRefract.refraction = 0.0f;
        pNoRefract.dispersion = 0.0f;
        const auto flatGlass = synthesizeGlassBackdrop(stripeBg, WidgetMaterialKind::LiquidGlass, pNoRefract, monet, 28.0f, 1.0f);
        expect(liquid.image.pixels != flatGlass.image.pixels, "refraction & dispersion visibly alter rim pixels");

        const auto frosted = synthesizeGlassBackdrop(stripeBg, WidgetMaterialKind::MonetFrost, pRefract, monet, 28.0f, 1.0f);
        expect(frosted.image.valid() && frosted.image.pixels != liquid.image.pixels, "monetFrost differs from liquidGlass");

        // 暗壁纸与亮壁纸的自适应文字对比度判定
        const auto darkSynth = synthesizeGlassBackdrop(makeSolidImage(120, 120, 18, 22, 34), WidgetMaterialKind::LiquidGlass, pRefract, extractMonetPalette(makeSolidImage(32, 32, 18, 22, 34)), 24.0f, 1.0f);
        const auto lightSynth = synthesizeGlassBackdrop(makeSolidImage(120, 120, 232, 248, 240), WidgetMaterialKind::LiquidGlass, pRefract, extractMonetPalette(makeSolidImage(32, 32, 232, 248, 240)), 24.0f, 1.0f);
        expect(!darkSynth.preferDarkText, "dark backdrop glass uses light foreground text");
        expect(lightSynth.preferDarkText, "light backdrop glass uses dark foreground text");

        // 3D 液态玻璃立体字形折射掩码引擎测试（精确 2D EDT + 折射弯折 + 外部透明悬浮）
        {
            const auto alpine = makeAlpinePreviewBackdrop(160, 120);
            std::vector<std::uint8_t> mask(160u * 120u, 0u);
            for (std::uint32_t y = 26; y < 94; ++y) {
                for (std::uint32_t x = 36; x < 124; ++x) {
                    const float dx = static_cast<float>(x) - 80.0f;
                    const float dy = static_cast<float>(y) - 60.0f;
                    if (dx * dx + dy * dy <= 30.0f * 30.0f) {
                        mask[static_cast<std::size_t>(y) * 160u + x] = 255u;
                    }
                }
            }
            LiquidGlassGlyphParams gp;
            gp.refraction = 0.95f;
            gp.dispersion = 0.40f;
            const auto sculpted = synthesizeLiquidGlassFromMask(alpine, mask, gp, 1.0f);
            expect(sculpted.valid(), "sculpted liquid glass glyph output valid");
            expect(sculpted.pixels[3] == 0u, "far corner outside glyph mask remains transparent");
            expect(sculpted.pixels[(60u * 160u + 80u) * 4u + 3] == 255u, "center of glyph mask is opaque");
            LiquidGlassGlyphParams gpNoRefract = gp;
            gpNoRefract.refraction = 0.0f;
            gpNoRefract.dispersion = 0.0f;
            const auto sculptedFlat = synthesizeLiquidGlassFromMask(alpine, mask, gpNoRefract, 1.0f);
            expect(sculpted.pixels != sculptedFlat.pixels, "glyph refraction visibly warps underlying alpine backdrop");
        }
    }

    // 5b. 可读性：任何壁纸上，卡片中央与前景主文字的对比度都不低于 4.5:1
    {
        const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
        const auto luminance = [&](const std::uint8_t* bgra) {
            return 0.2126f * linear(bgra[2] / 255.0f) + 0.7152f * linear(bgra[1] / 255.0f) + 0.0722f * linear(bgra[0] / 255.0f);
        };
        for (const auto& wall : {makeHighContrastStripeImage(180, 120), makeSolidImage(180, 120, 128, 128, 128), makeSolidImage(180, 120, 78, 127, 214),
                                 makeSolidImage(180, 120, 250, 250, 250), makeSolidImage(180, 120, 8, 8, 10)}) {
            const auto monet = extractMonetPalette(wall);
            for (const auto material : {WidgetMaterialKind::LiquidGlass, WidgetMaterialKind::MonetFrost}) {
                for (const bool dark : {false, true}) {
                    const auto glass = synthesizeGlassBackdrop(wall, material, GlassParams{}, monet, 28.0f, 1.0f, 1.0f, dark);
                    expect(glass.preferDarkText == !dark, "explicit surface tone is honoured");
                    const float ink = dark ? 1.0f : 0.0116f;
                    for (std::uint32_t y = 30; y < 90; y += 3) {
                        for (std::uint32_t x = 30; x < 150; x += 3) {
                            const float bg = luminance(glass.image.pixels.data() + (y * 180u + x) * 4u);
                            const float ratio = (std::max(bg, ink) + 0.05f) / (std::min(bg, ink) + 0.05f);
                            expect(ratio >= 4.5f, "glass keeps primary text readable");
                        }
                    }
                }
            }
        }
    }

    // 6. 彩色动态卡色板测试
    {
        const auto sunny = computeDynamicCardPalette(L"weather", 0, true);
        const auto night = computeDynamicCardPalette(L"weather", 0, false);
        const auto snow = computeDynamicCardPalette(L"weather", 73, true);
        const auto mintNote = computeDynamicCardPalette(L"note", 0, true, L"mint");
        expect(sunny.topRgb != night.topRgb, "day vs night weather colorCard differs");
        expect(snow.preferDarkText, "snow weather colorCard uses dark text");
        expect(mintNote.preferDarkText && mintNote.topRgb == 0xCCEFE1u, "mint note colorCard matches");

        // 按组件自定义彩色动态卡颜色（#RRGGBB 深色/浅色自动推导对比度、预设键与非法回退）
        const auto customDark = computeDynamicCardPalette(L"clock", 0, true, L"", L"#5B4A8A");
        const auto customLight = computeDynamicCardPalette(L"clock", 0, true, L"", L"#E6F4EC");
        const auto customPreset = computeDynamicCardPalette(L"todos", 0, true, L"", L"forest");
        const auto customInvalid = computeDynamicCardPalette(L"weather", 0, true, L"", L"not-a-color");
        expect(!customDark.preferDarkText && customDark.topRgb != customDark.bottomRgb, "custom dark #RRGGBB generates light-text gradient");
        expect(customLight.preferDarkText && customLight.topRgb != customLight.bottomRgb, "custom light #RRGGBB generates dark-text gradient");
        expect(!customPreset.preferDarkText && customPreset.topRgb == 0x1F5E4Bu, "custom preset forest matches");
        expect(customInvalid.topRgb == sunny.topRgb, "invalid custom cardColor falls back to semantic palette");
    }

    // 7. 全屏/最大化窗口遮挡休眠判定测试
    {
        const std::vector<ScreenRect> widgets{{40, 40, 204, 204}, {40, 240, 380, 404}};
        OccluderWindow maximizedApp{};
        maximizedApp.bounds = {0, 0, 1920, 1040};
        maximizedApp.visible = true;
        maximizedApp.opaque = true;

        expect(areAllWidgetsOccluded(widgets, {maximizedApp}), "maximized window occludes all widgets -> sleep");

        OccluderWindow minimizedApp = maximizedApp;
        minimizedApp.minimized = true;
        expect(!areAllWidgetsOccluded(widgets, {minimizedApp}), "minimized window does not occlude");

        OccluderWindow cloakedApp = maximizedApp;
        cloakedApp.cloaked = true;
        expect(!areAllWidgetsOccluded(widgets, {cloakedApp}), "DWM cloaked window does not occlude");

        OccluderWindow desktopShell = maximizedApp;
        desktopShell.isDesktopShell = true;
        expect(!areAllWidgetsOccluded(widgets, {desktopShell}), "desktop shell never occludes widgets");

        OccluderWindow partialWin = maximizedApp;
        partialWin.bounds = {0, 0, 250, 220}; // 仅遮挡第 1 个，未遮挡第 2 个
        expect(!areAllWidgetsOccluded(widgets, {partialWin}), "partial occlusion does not sleep all widgets");
    }

    // 8. 农历与实时月相天文计算校验
    {
        // 2026年2月17日 = 农历丙午马年正月初一（春节）
        const auto cny = island::desktop_astro::solarToLunar(2026, 2, 17);
        expect(cny.year == 2026 && cny.month == 1 && cny.day == 1 && !cny.isLeap, "2026-02-17 is lunar 1/1");
        expect(cny.gzYear == L"丙午" && cny.zodiac == L"马", "2026 is Bingwu Horse year");
        expect(cny.shortLabel == L"春节", "2026-02-17 festival is Spring Festival");

        // 2026年9月25日 = 农历八月十五（中秋节）
        const auto midAutumn = island::desktop_astro::solarToLunar(2026, 9, 25);
        expect(midAutumn.month == 8 && midAutumn.day == 15 && midAutumn.shortLabel == L"中秋", "2026-09-25 is Mid-Autumn");

        // 实时月相照明率与月龄合法区间（满月日照明率接近 100%，新月日接近 0%）
        const auto fullMoon = island::desktop_astro::computeMoonPhase(2026, 9, 26, 12, 0);
        const auto newMoon = island::desktop_astro::computeMoonPhase(2026, 2, 17, 12, 0);
        expect(fullMoon.illumination > 0.94, "Mid-Autumn full moon illumination > 94%");
        expect(newMoon.illumination < 0.05, "Lunar New Year new moon illumination < 5%");
    }

    // 9. 缺陷 #9：液态玻璃合成缓存（GlassSynthesisCache）命中、失效与容量上限校验
    {
        BgraImage bgA;
        bgA.width = 48;
        bgA.height = 48;
        bgA.pixels.assign(48u * 48u * 4u, 180u);
        BgraImage bgB = bgA;
        bgB.pixels[100] = 42u;

        const std::uint64_t hashA1 = hashBackdropImage(bgA);
        const std::uint64_t hashA2 = hashBackdropImage(bgA);
        const std::uint64_t hashB = hashBackdropImage(bgB);
        expect(hashA1 != 0 && hashA1 == hashA2, "backdrop hash is deterministic");
        expect(hashA1 != hashB, "backdrop hash changes when pixels change");

        GlassParams p{};
        p.backdropMode = BackdropSampleMode::Wallpaper;
        p.refraction = 0.7f;
        p.dispersion = 0.25f;
        p.blur = 0.65f;
        p.saturation = 1.15f;
        p.specularAngle = 45.f;
        p.tintStrength = 0.14f;
        p.borderEnabled = true;

        MonetPalette monet = extractMonetPalette(bgA);
        GlassSynthesisCache cache(8u);

        const auto& res1 = cache.getOrSynthesize(bgA, WidgetMaterialKind::LiquidGlass, p, monet, 16.f, 1.0f, 1.0f, std::nullopt, {});
        const auto& res2 = cache.getOrSynthesize(bgA, WidgetMaterialKind::LiquidGlass, p, monet, 16.f, 1.0f, 1.0f, std::nullopt, {});
        expect(cache.misses() == 1 && cache.hits() == 1 && res1.image.valid() && res1.image.pixels == res2.image.pixels,
               "GlassSynthesisCache hits on identical key without re-synthesizing");

        // 悬停高光移动、背景像素变更均触发失效重算
        CursorHighlight hover{true, 0.8f, 0.2f, 0.85f};
        (void)cache.getOrSynthesize(bgA, WidgetMaterialKind::LiquidGlass, p, monet, 16.f, 1.0f, 1.0f, std::nullopt, hover);
        expect(cache.misses() == 2, "GlassSynthesisCache misses when cursor specular moves");

        (void)cache.getOrSynthesize(bgB, WidgetMaterialKind::LiquidGlass, p, monet, 16.f, 1.0f, 1.0f, std::nullopt, {});
        expect(cache.misses() == 3, "GlassSynthesisCache misses when backdrop pixels change");

        // 超出容量上限自动 LRU 淘汰，防止内存无界增长
        for (int i = 0; i < 16; ++i) {
            BgraImage bgLoop = bgA;
            bgLoop.pixels[0] = static_cast<std::uint8_t>(i * 13);
            (void)cache.getOrSynthesize(bgLoop, WidgetMaterialKind::LiquidGlass, p, monet, 16.f, 1.0f, 1.0f, std::nullopt, {});
        }
        expect(cache.size() <= 8u, "GlassSynthesisCache enforces bounded LRU capacity");
    }

    // 大图局部像素和莫奈底色变化都必须使缓存失效，结果须与直接合成逐像素相同。
    {
        BgraImage bg;
        bg.width = bg.height = 164;
        bg.pixels.assign(164u * 164u * 4u, 180u);
        GlassParams p{};
        p.blur = 0.f;
        p.tintStrength = 0.1f;
        MonetPalette monet{};
        GlassSynthesisCache cache;
        const auto initial = cache.getOrSynthesize(bg, WidgetMaterialKind::LiquidGlass, p, monet, 4.f).image.pixels;
        const std::size_t pixel = (82u * 164u + 82u) * 4u;
        bg.pixels[pixel] = bg.pixels[pixel + 1u] = bg.pixels[pixel + 2u] = 1u;
        const auto fresh = synthesizeGlassBackdrop(bg, WidgetMaterialKind::LiquidGlass, p, monet, 4.f).image.pixels;
        const auto cached = cache.getOrSynthesize(bg, WidgetMaterialKind::LiquidGlass, p, monet, 4.f).image.pixels;
        expect(initial != fresh && cached == fresh && cache.misses() == 2,
               "glass cache detects an interior pixel update in a production-size backdrop");

        BgraImage small;
        small.width = small.height = 32;
        small.pixels.assign(32u * 32u * 4u, 180u);
        GlassSynthesisCache tintCache;
        (void)tintCache.getOrSynthesize(small, WidgetMaterialKind::MonetFrost, p, monet, 4.f);
        monet.lightTintRgb = 0xF02020u;
        monet.darkTintRgb = 0x20F020u;
        const auto tintFresh = synthesizeGlassBackdrop(small, WidgetMaterialKind::MonetFrost, p, monet, 4.f).image.pixels;
        const auto tintCached = tintCache.getOrSynthesize(small, WidgetMaterialKind::MonetFrost, p, monet, 4.f).image.pixels;
        expect(tintCached == tintFresh && tintCache.misses() == 2,
               "glass cache invalidates when the Monet tint palette changes");
    }

    std::printf("PASS: desktop_widget_glass_test\n");
    return 0;
}
