#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::desktop_glass {

/// 桌面小组件支持的 5 种视觉材质类型。
enum class WidgetMaterialKind : std::uint8_t {
    LiquidGlass = 0, ///< 流光玻璃：中心清透，边缘折射并带定向高光
    MonetFrost,      ///< 莫奈毛玻璃：大半径磨砂，按壁纸主色染色
    ColorCard,       ///< 彩色动态卡：无需捕屏，按组件语义/天气昼夜呈现通透渐变底色
    SolidDark,       ///< 纯黑曜石（经典深色哑光 #1C1C1E）
    SolidLight,      ///< 纯白极简（经典浅色哑光 #FFFFFF）
};

/// 背景采样模式（双模切换）。
enum class BackdropSampleMode : std::uint8_t {
    Wallpaper = 0, ///< 默认：直读当前桌面壁纸切片 + 莫奈取色（极低开销、零捕屏兼容风险）
    Live,          ///< 可选：实时捕获桌面与背后窗口（带全屏/最大化遮挡自动休眠）
};

/// 圆角档位（小 / 中 / 大三档）。
enum class CornerPreset : std::uint8_t {
    Small = 0,  ///< 约 20px 紧致圆角
    Medium = 1, ///< 约 28px 现代圆角（默认）
    Large = 2,  ///< 约 38px 柔和大圆角
};

/// 全局光学玻璃与桌面布局外观配置参数（对应 settings.DesktopWidgetGlass）。
struct GlassParams {
    BackdropSampleMode backdropMode = BackdropSampleMode::Wallpaper;
    float refraction = 0.65f;      ///< 折射强度 [0.0, 1.0]
    float dispersion = 0.35f;      ///< 色散强度 [0.0, 1.0]
    float blur = 0.55f;            ///< 模糊程度 [0.0, 1.0]
    float saturation = 1.35f;      ///< 背景饱和度 [0.0, 2.0]
    float specularAngle = 135.0f;  ///< 高光角度（度）[0.0, 360.0]
    bool borderEnabled = true;     ///< 玻璃高光描边开关
    float tintStrength = 0.32f;    ///< 玻璃染色强度 [0.0, 1.0]
    bool pauseOnOccluded = true;   ///< 全屏或最大化窗口遮挡时自动休眠
    std::uint32_t liveCaptureFps = 30; ///< 实时背景采样上限 [15, 60]
    CornerPreset cornerPreset = CornerPreset::Medium; ///< 全局三档圆角
    int marginLeft = 16;           ///< 桌面左安全边距 [0, 160]
    int marginTop = 16;            ///< 桌面上安全边距 [0, 160]
    int marginRight = 16;          ///< 桌面右安全边距 [0, 160]
    int marginBottom = 16;         ///< 桌面下安全边距 [0, 160]
    std::wstring customFontFamily; ///< 可选本地自定义字体名（留空使用系统内置精选字体）

    inline void clamp() noexcept {
        refraction = std::isfinite(refraction) ? std::clamp(refraction, 0.0f, 1.0f) : 0.65f;
        dispersion = std::isfinite(dispersion) ? std::clamp(dispersion, 0.0f, 1.0f) : 0.35f;
        blur = std::isfinite(blur) ? std::clamp(blur, 0.0f, 1.0f) : 0.55f;
        saturation = std::isfinite(saturation) ? std::clamp(saturation, 0.0f, 2.0f) : 1.35f;
        if (!std::isfinite(specularAngle)) {
            specularAngle = 135.0f;
        } else {
            specularAngle = std::fmod(specularAngle, 360.0f);
            if (specularAngle < 0.0f) specularAngle += 360.0f;
        }
        tintStrength = std::isfinite(tintStrength) ? std::clamp(tintStrength, 0.0f, 1.0f) : 0.32f;
        liveCaptureFps = std::clamp<std::uint32_t>(liveCaptureFps, 15u, 60u);
        marginLeft = std::clamp(marginLeft, 0, 160);
        marginTop = std::clamp(marginTop, 0, 160);
        marginRight = std::clamp(marginRight, 0, 160);
        marginBottom = std::clamp(marginBottom, 0, 160);
    }

    bool operator==(const GlassParams&) const noexcept = default;
};

constexpr CornerPreset parseCornerPreset(std::wstring_view raw) noexcept {
    if (raw == L"small" || raw == L"Small") return CornerPreset::Small;
    if (raw == L"large" || raw == L"Large") return CornerPreset::Large;
    return CornerPreset::Medium;
}

constexpr float cornerRadiusForPreset(CornerPreset preset, float w, float h) noexcept {
    const float minDim = std::min(w, h);
    if (minDim < 100.0f) {
        // 1×1 / 2×1 / 4×1 紧凑微件保持精致圆润胶囊/方圆比例
        return preset == CornerPreset::Small ? minDim * 0.28f
             : (preset == CornerPreset::Large ? minDim * 0.48f : minDim * 0.38f);
    }
    switch (preset) {
    case CornerPreset::Small:  return 20.0f;
    case CornerPreset::Large:  return 38.0f;
    case CornerPreset::Medium:
    default:                   return 28.0f;
    }
}

/// 壁纸提取的莫奈配色板。
struct MonetPalette {
    std::uint32_t seedRgb = 0x52C9A8u;      ///< 壁纸提取主色（默认清雅青绿）
    std::uint32_t lightTintRgb = 0xD8F2E9u; ///< 浅色壁纸下的莫奈通透染色
    std::uint32_t darkTintRgb = 0x182624u;  ///< 深色壁纸下的莫奈深邃染色
    std::uint32_t accentRgb = 0x0D9488u;    ///< 协调强调色
    float averageLuma = 0.65f;              ///< 背景区域平均感知亮度 [0.0, 1.0]
    bool preferDarkText = true;             ///< 是否推荐使用深色文字以保证高对比度
};

/// 彩色动态卡双色渐变配色。
struct DynamicCardPalette {
    std::uint32_t topRgb = 0x2B7DE9u;
    std::uint32_t bottomRgb = 0x56A5F8u;
    std::uint32_t accentRgb = 0xFFFFFFu;
    bool preferDarkText = false;
};

/// 预乘 32 位 BGRA 像素缓冲（跨平台纯内存结构，支持零 Win32 单元测试）。
struct BgraImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;

    bool valid() const noexcept {
        return width > 0 && height > 0 &&
               pixels.size() >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    }
};

/// 鼠标悬停追光参数（归一化坐标，供流光玻璃实时聚光与边缘高光响应）。
struct CursorHighlight {
    bool active = false;
    float normX = 0.5f;
    float normY = 0.5f;
    float intensity = 0.85f;
};

/// 光学玻璃底板合成结果（含合成后 BGRA 像素、纹理复杂度及文本对比度引导）。
struct GlassBackdropResult {
    BgraImage image;
    float averageLuma = 0.5f;
    float textureComplexity = 0.0f;
    bool preferDarkText = false;
};

/// 材质键规范化（向下兼容历史 lumen / acrylic 键名）。
constexpr WidgetMaterialKind parseMaterialKind(std::wstring_view raw, bool systemDark = false) noexcept {
    if (raw == L"liquidGlass" || raw == L"lumen" || raw == L"Lumen") return WidgetMaterialKind::LiquidGlass;
    if (raw == L"monetFrost" || raw == L"acrylic" || raw == L"Acrylic") return WidgetMaterialKind::MonetFrost;
    if (raw == L"colorCard" || raw == L"colorful") return WidgetMaterialKind::ColorCard;
    if (raw == L"solidDark") return WidgetMaterialKind::SolidDark;
    if (raw == L"solidLight") return WidgetMaterialKind::SolidLight;
    return systemDark ? WidgetMaterialKind::SolidDark : WidgetMaterialKind::SolidLight;
}

constexpr WidgetMaterialKind parseMaterialKindUtf8(std::string_view raw, bool systemDark = false) noexcept {
    if (raw == "liquidGlass" || raw == "lumen" || raw == "Lumen") return WidgetMaterialKind::LiquidGlass;
    if (raw == "monetFrost" || raw == "acrylic" || raw == "Acrylic") return WidgetMaterialKind::MonetFrost;
    if (raw == "colorCard" || raw == "colorful") return WidgetMaterialKind::ColorCard;
    if (raw == "solidDark") return WidgetMaterialKind::SolidDark;
    if (raw == "solidLight") return WidgetMaterialKind::SolidLight;
    return systemDark ? WidgetMaterialKind::SolidDark : WidgetMaterialKind::SolidLight;
}

constexpr std::wstring_view materialKeyWide(WidgetMaterialKind kind) noexcept {
    switch (kind) {
    case WidgetMaterialKind::LiquidGlass: return L"liquidGlass";
    case WidgetMaterialKind::MonetFrost: return L"monetFrost";
    case WidgetMaterialKind::ColorCard: return L"colorCard";
    case WidgetMaterialKind::SolidDark: return L"solidDark";
    case WidgetMaterialKind::SolidLight: return L"solidLight";
    default: return L"liquidGlass";
    }
}

constexpr bool materialNeedsBackdrop(WidgetMaterialKind kind) noexcept {
    return kind == WidgetMaterialKind::LiquidGlass || kind == WidgetMaterialKind::MonetFrost;
}

constexpr BackdropSampleMode parseBackdropMode(std::wstring_view raw) noexcept {
    if (raw == L"live" || raw == L"Live") return BackdropSampleMode::Live;
    return BackdropSampleMode::Wallpaper;
}

constexpr BackdropSampleMode parseBackdropModeUtf8(std::string_view raw) noexcept {
    if (raw == "live" || raw == "Live") return BackdropSampleMode::Live;
    return BackdropSampleMode::Wallpaper;
}

namespace detail {

inline constexpr float kPi = 3.14159265358979323846f;

constexpr float clamp01(float v) noexcept {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

constexpr std::uint8_t toByte(float v) noexcept {
    const float c = clamp01(v) * 255.0f + 0.5f;
    return static_cast<std::uint8_t>(c > 255.0f ? 255.0f : (c < 0.0f ? 0.0f : c));
}

constexpr float rgbLuma(float r, float g, float b) noexcept {
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

constexpr std::uint32_t packRgb(float r, float g, float b) noexcept {
    return (static_cast<std::uint32_t>(toByte(r)) << 16) |
           (static_cast<std::uint32_t>(toByte(g)) << 8) |
           static_cast<std::uint32_t>(toByte(b));
}

constexpr void unpackRgb(std::uint32_t rgb, float& r, float& g, float& b) noexcept {
    r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    b = static_cast<float>(rgb & 0xFFu) / 255.0f;
}

inline void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) noexcept {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    l = 0.5f * (mx + mn);
    const float d = mx - mn;
    if (d < 1e-5f) {
        h = 0.0f;
        s = 0.0f;
        return;
    }
    s = (l > 0.5f) ? (d / (2.0f - mx - mn)) : (d / (mx + mn));
    if (mx == r) {
        h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    } else if (mx == g) {
        h = (b - r) / d + 2.0f;
    } else {
        h = (r - g) / d + 4.0f;
    }
    h *= 60.0f;
}

inline void hslToRgb(float h, float s, float l, float& r, float& g, float& b) noexcept {
    const float hue = std::fmod(h < 0.0f ? (h + 360.0f) : h, 360.0f) / 360.0f;
    if (s <= 1e-5f) {
        r = g = b = l;
        return;
    }
    const float q = l < 0.5f ? l * (1.0f + s) : (l + s - l * s);
    const float p = 2.0f * l - q;
    auto hue2rgb = [](float pv, float qv, float t) noexcept {
        if (t < 0.0f) t += 1.0f;
        if (t > 1.0f) t -= 1.0f;
        if (t < 1.0f / 6.0f) return pv + (qv - pv) * 6.0f * t;
        if (t < 0.5f) return qv;
        if (t < 2.0f / 3.0f) return pv + (qv - pv) * (2.0f / 3.0f - t) * 6.0f;
        return pv;
    };
    r = hue2rgb(p, q, hue + 1.0f / 3.0f);
    g = hue2rgb(p, q, hue);
    b = hue2rgb(p, q, hue - 1.0f / 3.0f);
}

inline void sampleBilinear(
    const BgraImage& img,
    float fx,
    float fy,
    float& outR,
    float& outG,
    float& outB) noexcept {
    const float maxX = static_cast<float>(img.width - 1u);
    const float maxY = static_cast<float>(img.height - 1u);
    const float cx = std::clamp(fx, 0.0f, maxX);
    const float cy = std::clamp(fy, 0.0f, maxY);
    const std::uint32_t x0 = static_cast<std::uint32_t>(cx);
    const std::uint32_t y0 = static_cast<std::uint32_t>(cy);
    const std::uint32_t x1 = std::min(x0 + 1u, img.width - 1u);
    const std::uint32_t y1 = std::min(y0 + 1u, img.height - 1u);
    const float tx = cx - static_cast<float>(x0);
    const float ty = cy - static_cast<float>(y0);

    const std::size_t row0 = static_cast<std::size_t>(y0) * img.width * 4u;
    const std::size_t row1 = static_cast<std::size_t>(y1) * img.width * 4u;
    const std::uint8_t* p00 = img.pixels.data() + row0 + static_cast<std::size_t>(x0) * 4u;
    const std::uint8_t* p10 = img.pixels.data() + row0 + static_cast<std::size_t>(x1) * 4u;
    const std::uint8_t* p01 = img.pixels.data() + row1 + static_cast<std::size_t>(x0) * 4u;
    const std::uint8_t* p11 = img.pixels.data() + row1 + static_cast<std::size_t>(x1) * 4u;

    const float w00 = (1.0f - tx) * (1.0f - ty);
    const float w10 = tx * (1.0f - ty);
    const float w01 = (1.0f - tx) * ty;
    const float w11 = tx * ty;

    constexpr float inv = 1.0f / 255.0f;
    outB = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) * inv;
    outG = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) * inv;
    outR = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) * inv;
}

/// 快速可分离盒式模糊单遍（O(W*H) 滑动窗口，3 遍近似高精度高斯模糊）。
inline void boxBlurPass(
    const std::vector<std::uint8_t>& src,
    std::vector<std::uint8_t>& tmp,
    std::vector<std::uint8_t>& dst,
    std::uint32_t w,
    std::uint32_t h,
    int radius) {
    if (radius <= 0 || w == 0 || h == 0) {
        dst = src;
        return;
    }
    const int wi = static_cast<int>(w);
    const int hi = static_cast<int>(h);
    const int r = std::clamp(radius, 1, std::max(1, std::min(wi, hi) / 2));
    const float invSpan = 1.0f / static_cast<float>(2 * r + 1);
    tmp.resize(src.size());
    dst.resize(src.size());

    for (int y = 0; y < hi; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) * 4u;
        int sumB = 0, sumG = 0, sumR = 0;
        for (int k = -r; k <= r; ++k) {
            const int sx = std::clamp(k, 0, wi - 1);
            const std::size_t idx = row + static_cast<std::size_t>(sx) * 4u;
            sumB += src[idx + 0];
            sumG += src[idx + 1];
            sumR += src[idx + 2];
        }
        for (int x = 0; x < wi; ++x) {
            const std::size_t outIdx = row + static_cast<std::size_t>(x) * 4u;
            tmp[outIdx + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumB * invSpan + 0.5f), 0, 255));
            tmp[outIdx + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumG * invSpan + 0.5f), 0, 255));
            tmp[outIdx + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumR * invSpan + 0.5f), 0, 255));
            tmp[outIdx + 3] = 255u;

            const int subX = std::clamp(x - r, 0, wi - 1);
            const int addX = std::clamp(x + r + 1, 0, wi - 1);
            const std::size_t subIdx = row + static_cast<std::size_t>(subX) * 4u;
            const std::size_t addIdx = row + static_cast<std::size_t>(addX) * 4u;
            sumB += static_cast<int>(src[addIdx + 0]) - static_cast<int>(src[subIdx + 0]);
            sumG += static_cast<int>(src[addIdx + 1]) - static_cast<int>(src[subIdx + 1]);
            sumR += static_cast<int>(src[addIdx + 2]) - static_cast<int>(src[subIdx + 2]);
        }
    }

    for (int x = 0; x < wi; ++x) {
        int sumB = 0, sumG = 0, sumR = 0;
        for (int k = -r; k <= r; ++k) {
            const int sy = std::clamp(k, 0, hi - 1);
            const std::size_t idx = (static_cast<std::size_t>(sy) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)) * 4u;
            sumB += tmp[idx + 0];
            sumG += tmp[idx + 1];
            sumR += tmp[idx + 2];
        }
        for (int y = 0; y < hi; ++y) {
            const std::size_t outIdx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)) * 4u;
            dst[outIdx + 0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumB * invSpan + 0.5f), 0, 255));
            dst[outIdx + 1] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumG * invSpan + 0.5f), 0, 255));
            dst[outIdx + 2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sumR * invSpan + 0.5f), 0, 255));
            dst[outIdx + 3] = 255u;

            const int subY = std::clamp(y - r, 0, hi - 1);
            const int addY = std::clamp(y + r + 1, 0, hi - 1);
            const std::size_t subIdx = (static_cast<std::size_t>(subY) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)) * 4u;
            const std::size_t addIdx = (static_cast<std::size_t>(addY) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)) * 4u;
            sumB += static_cast<int>(tmp[addIdx + 0]) - static_cast<int>(tmp[subIdx + 0]);
            sumG += static_cast<int>(tmp[addIdx + 1]) - static_cast<int>(tmp[subIdx + 1]);
            sumR += static_cast<int>(tmp[addIdx + 2]) - static_cast<int>(tmp[subIdx + 2]);
        }
    }
}

} // namespace detail

/// 超椭圆（指数 n = 2.5）圆角矩形有向距离场（Signed Distance Field）。
inline float superellipseSdf(float px, float py, float halfW, float halfH, float radius) noexcept {
    constexpr float kExp = 2.5f;
    const float r = std::clamp(radius, 2.0f, std::min(halfW, halfH));
    const float qx = std::max(0.0f, std::abs(px) - (halfW - r));
    const float qy = std::max(0.0f, std::abs(py) - (halfH - r));
    if (qx <= 0.0f && qy <= 0.0f) {
        const float dx = std::abs(px) - halfW;
        const float dy = std::abs(py) - halfH;
        return std::max(dx, dy);
    }
    const float lp = std::pow(std::pow(qx, kExp) + std::pow(qy, kExp), 1.0f / kExp);
    return lp - r;
}

/// 通过有限差分计算超椭圆 SDF 边界的外向单位法线。
inline void superellipseNormal(
    float px, float py, float halfW, float halfH, float radius,
    float& nx, float& ny) noexcept {
    constexpr float eps = 0.75f;
    const float gx = superellipseSdf(px + eps, py, halfW, halfH, radius) -
                     superellipseSdf(px - eps, py, halfW, halfH, radius);
    const float gy = superellipseSdf(px, py + eps, halfW, halfH, radius) -
                     superellipseSdf(px, py - eps, halfW, halfH, radius);
    const float len = std::hypot(gx, gy);
    if (len > 1e-5f) {
        nx = gx / len;
        ny = gy / len;
    } else {
        nx = 0.0f;
        ny = -1.0f;
    }
}

/// 从背景像素图提取莫奈主色板（24 色相桶 + 饱和度加权）。
inline MonetPalette extractMonetPalette(const BgraImage& img) noexcept {
    MonetPalette pal;
    if (!img.valid()) return pal;

    struct HueBucket {
        double weight = 0.0;
        double sumR = 0.0;
        double sumG = 0.0;
        double sumB = 0.0;
    };
    std::array<HueBucket, 24> buckets{};
    double totalLuma = 0.0;
    double totalR = 0.0, totalG = 0.0, totalB = 0.0;
    std::uint64_t samples = 0;

    const std::uint32_t stepX = std::max<std::uint32_t>(1u, img.width / 48u);
    const std::uint32_t stepY = std::max<std::uint32_t>(1u, img.height / 48u);
    for (std::uint32_t y = 0; y < img.height; y += stepY) {
        const std::size_t row = static_cast<std::size_t>(y) * img.width * 4u;
        for (std::uint32_t x = 0; x < img.width; x += stepX) {
            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            const float b = static_cast<float>(img.pixels[idx + 0]) / 255.0f;
            const float g = static_cast<float>(img.pixels[idx + 1]) / 255.0f;
            const float r = static_cast<float>(img.pixels[idx + 2]) / 255.0f;
            totalLuma += detail::rgbLuma(r, g, b);
            totalR += r;
            totalG += g;
            totalB += b;
            ++samples;

            float h = 0.0f, s = 0.0f, l = 0.0f;
            detail::rgbToHsl(r, g, b, h, s, l);
            if (s < 0.12f || l < 0.08f || l > 0.94f) continue;
            const std::size_t bin = static_cast<std::size_t>(std::floor(h / 15.0f)) % buckets.size();
            const double w = static_cast<double>(s) * (1.0 - std::abs(static_cast<double>(l) - 0.55) * 0.9);
            buckets[bin].weight += w;
            buckets[bin].sumR += static_cast<double>(r) * w;
            buckets[bin].sumG += static_cast<double>(g) * w;
            buckets[bin].sumB += static_cast<double>(b) * w;
        }
    }

    if (samples == 0) return pal;
    pal.averageLuma = detail::clamp01(static_cast<float>(totalLuma / static_cast<double>(samples)));
    pal.preferDarkText = pal.averageLuma >= 0.56f;

    std::size_t bestBin = 0;
    double bestWeight = 0.0;
    for (std::size_t i = 0; i < buckets.size(); ++i) {
        if (buckets[i].weight > bestWeight) {
            bestWeight = buckets[i].weight;
            bestBin = i;
        }
    }

    float seedR = 0.0f, seedG = 0.0f, seedB = 0.0;
    if (bestWeight > 1e-4) {
        seedR = static_cast<float>(buckets[bestBin].sumR / bestWeight);
        seedG = static_cast<float>(buckets[bestBin].sumG / bestWeight);
        seedB = static_cast<float>(buckets[bestBin].sumB / bestWeight);
    } else {
        seedR = static_cast<float>(totalR / static_cast<double>(samples));
        seedG = static_cast<float>(totalG / static_cast<double>(samples));
        seedB = static_cast<float>(totalB / static_cast<double>(samples));
    }

    float h = 0.0f, s = 0.0f, l = 0.0f;
    detail::rgbToHsl(seedR, seedG, seedB, h, s, l);
    const float satSafe = std::clamp(s, 0.28f, 0.78f);

    float lr = 0.0f, lg = 0.0f, lb = 0.0f;
    // 莫奈浅色毛玻璃：高明度清雅马卡龙色域（L=0.90，清晰可辨的薄荷/丁香/樱粉/冰蓝主题染色，绝不灰白发泥）
    detail::hslToRgb(h, std::clamp(satSafe * 0.85f, 0.24f, 0.56f), 0.90f, lr, lg, lb);
    float dr = 0.0f, dg = 0.0f, db = 0.0f;
    detail::hslToRgb(h, std::clamp(satSafe * 0.72f, 0.22f, 0.48f), 0.16f, dr, dg, db);
    float ar = 0.0f, ag = 0.0f, ab = 0.0f;
    detail::hslToRgb(h, std::clamp(satSafe * 1.12f, 0.48f, 0.86f), pal.preferDarkText ? 0.42f : 0.64f, ar, ag, ab);

    pal.seedRgb = detail::packRgb(seedR, seedG, seedB);
    pal.lightTintRgb = detail::packRgb(lr, lg, lb);
    pal.darkTintRgb = detail::packRgb(dr, dg, db);
    pal.accentRgb = detail::packRgb(ar, ag, ab);
    return pal;
}

/// 生成纯净无渐变的中性预览画布（浅色为纯净银白，深色为深空炭黑，绝不搞花哨斜向渐变）。
inline BgraImage makeSyntheticPreviewBackdrop(
    std::uint32_t width,
    std::uint32_t height,
    bool darkTheme) {
    BgraImage img;
    img.width = std::max<std::uint32_t>(1u, width);
    img.height = std::max<std::uint32_t>(1u, height);
    img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u, 255u);

    const std::uint8_t r = darkTheme ? 28u : 244u;
    const std::uint8_t g = darkTheme ? 30u : 245u;
    const std::uint8_t b = darkTheme ? 35u : 247u;
    const std::size_t count = static_cast<std::size_t>(img.width) * img.height;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t idx = i * 4u;
        img.pixels[idx + 0] = b;
        img.pixels[idx + 1] = g;
        img.pixels[idx + 2] = r;
        img.pixels[idx + 3] = 255u;
    }
    return img;
}

/// 计算「彩色动态卡（ColorCard）」的语义渐变配色。
inline DynamicCardPalette computeDynamicCardPalette(
    std::wstring_view kind,
    int weatherCode = 0,
    bool isDaytime = true,
    std::wstring_view noteColor = L"") noexcept {
    DynamicCardPalette p;
    if (kind == L"weather" || kind == L"weatherForecast" || kind == L"daylight") {
        if (!isDaytime) {
            return {0x15223Du, 0x283E6Bu, 0x93C5FDu, false};
        }
        if (weatherCode >= 95) return {0x2B3448u, 0x45516Au, 0xFCD34Du, false};
        if ((weatherCode >= 51 && weatherCode <= 67) || (weatherCode >= 80 && weatherCode <= 86)) {
            return {0x335B88u, 0x5680ADu, 0xBAE6FDu, false};
        }
        if (weatherCode >= 71 && weatherCode <= 77) return {0x9EC2E4u, 0xD4E6F7u, 0x1D4ED8u, true};
        if (weatherCode == 45 || weatherCode == 48) return {0x859BB0u, 0xBACAD9u, 0x1E293Bu, true};
        if (weatherCode >= 1 && weatherCode <= 3) return {0x3B7AC4u, 0x6CA5DFu, 0xFFFFFFu, false};
        return {0x1D72DBu, 0x56A8F5u, 0xFFE066u, false};
    }

    if (kind == L"note") {
        if (noteColor == L"mint" || noteColor == L"薄荷") return {0xCCEFE1u, 0xE7FAF2u, 0x0F766Eu, true};
        if (noteColor == L"sky" || noteColor == L"晴空") return {0xCEE3FDu, 0xEBF3FEu, 0x1D4ED8u, true};
        if (noteColor == L"classic" || noteColor == L"经典") return {0xEAECEFu, 0xF8F9FAu, 0x374151u, true};
        return {0xFBE9A7u, 0xFEF6D2u, 0x92400Eu, true};
    }

    if (kind == L"music" || kind == L"vinylRecord") return {0x241B3Bu, 0x462658u, 0xF472B6u, false};
    if (kind == L"focus" || kind == L"pomodoro") return {0x361B2Bu, 0x62243Cu, 0xFB7185u, false};
    if (kind == L"calendar" || kind == L"lunarCalendar" || kind == L"miniCalendar" || kind == L"today") {
        return {0xEDF2FCu, 0xDDE7FAu, 0xDC2626u, true};
    }
    if (kind == L"moonPhase") return {0x12192Cu, 0x1E2942u, 0xFDE68Au, false};
    if (kind == L"battery" || kind == L"wireless" || kind == L"hydration" || kind == L"waterGoal") {
        return {0x0E372Cu, 0x1A5946u, 0x34D399u, false};
    }
    if (kind == L"system" || kind == L"systemPro" || kind == L"cpuTemp" || kind == L"netSpeed" || kind == L"netQuality" || kind == L"diskSpeed") {
        return {0x132238u, 0x1E3A5Fu, 0x38BDF8u, false};
    }
    if (kind == L"aiQuota") return {0x1B1D3Au, 0x302960u, 0xA78BFAu, false};
    return {0x1E2C42u, 0x2F4668u, 0x60A5FAu, false};
}

/// 玻璃底板逐像素合成，Skia 与 D2D1 两条渲染路径共用：
/// - LiquidGlass：中心清透，外缘一圈凸透镜把背后画面向内弯折，带细微色散与定向高光。
/// - MonetFrost：大半径磨砂，叠加壁纸主色，不折射、不描硬边。
/// 两者都会按背后画面的明暗分布自动补足面纱，保证前景文字可读。
/// darkSurface 指定前景取浅色还是深色；不传则按背景亮度自动判断。
inline GlassBackdropResult synthesizeGlassBackdrop(
    const BgraImage& rawBackdrop,
    WidgetMaterialKind material,
    const GlassParams& rawParams,
    const MonetPalette& monet,
    float cornerRadiusPx,
    float opacity = 1.0f,
    float pixelScale = 1.0f,
    std::optional<bool> darkSurface = std::nullopt,
    CursorHighlight cursor = {}) {
    GlassBackdropResult res;
    if (!rawBackdrop.valid()) return res;

    GlassParams params = rawParams;
    params.clamp();
    const bool liquid = material == WidgetMaterialKind::LiquidGlass;
    const float cardOpacity = std::clamp(opacity, 0.05f, 1.0f);
    const float px1 = std::clamp(pixelScale, 0.5f, 4.0f);
    const std::uint32_t w = rawBackdrop.width;
    const std::uint32_t h = rawBackdrop.height;
    const float halfW = static_cast<float>(w) * 0.5f;
    const float halfH = static_cast<float>(h) * 0.5f;
    const float minDim = std::min(static_cast<float>(w), static_cast<float>(h));
    const float radius = std::clamp(cornerRadiusPx, 4.0f, minDim * 0.5f);

    // 三遍盒式模糊近似高斯
    BgraImage soft;
    soft.width = w;
    soft.height = h;
    {
        const float sigma = (liquid ? params.blur * 5.0f : 12.0f + params.blur * 20.0f) * px1;
        const int r = static_cast<int>(std::lround(sigma));
        if (r >= 1) {
            std::vector<std::uint8_t> tmp, a, b;
            detail::boxBlurPass(rawBackdrop.pixels, tmp, a, w, h, r);
            detail::boxBlurPass(a, tmp, b, w, h, r);
            detail::boxBlurPass(b, tmp, soft.pixels, w, h, r);
        } else {
            soft.pixels = rawBackdrop.pixels;
        }
    }

    // 背景亮度分布与局部高频纹理复杂度：
    // 1) 取第 8 与第 92 百分位判断主体明暗；
    // 2) 在原始底图上采样相邻像素亮度梯度均值，量化动漫/照片等花哨背景的视觉干扰度。
    std::array<std::uint32_t, 64> histogram{};
    std::uint32_t samples = 0;
    double lumaSum = 0.0;
    double gradSum = 0.0;
    std::uint32_t gradSamples = 0;
    const std::uint32_t step = std::max<std::uint32_t>(1u, std::min(w, h) / 48u);
    for (std::uint32_t y = 0; y < h; y += step) {
        for (std::uint32_t x = 0; x < w; x += step) {
            const std::size_t pixIdx = (static_cast<std::size_t>(y) * w + x) * 4u;
            const std::uint8_t* s = soft.pixels.data() + pixIdx;
            const float l = detail::rgbLuma(s[2] / 255.0f, s[1] / 255.0f, s[0] / 255.0f);
            ++histogram[static_cast<std::size_t>(std::clamp(l * 63.0f, 0.0f, 63.0f))];
            lumaSum += l;
            ++samples;

            if (x + step < w && y + step < h) {
                const std::uint8_t* r0 = rawBackdrop.pixels.data() + pixIdx;
                const std::uint8_t* rx = rawBackdrop.pixels.data() + (static_cast<std::size_t>(y) * w + (x + step)) * 4u;
                const std::uint8_t* ry = rawBackdrop.pixels.data() + (static_cast<std::size_t>(y + step) * w + x) * 4u;
                const float l0 = detail::rgbLuma(r0[2] / 255.0f, r0[1] / 255.0f, r0[0] / 255.0f);
                const float lx = detail::rgbLuma(rx[2] / 255.0f, rx[1] / 255.0f, rx[0] / 255.0f);
                const float ly = detail::rgbLuma(ry[2] / 255.0f, ry[1] / 255.0f, ry[0] / 255.0f);
                gradSum += 0.5 * (std::abs(lx - l0) + std::abs(ly - l0));
                ++gradSamples;
            }
        }
    }
    const auto percentile = [&](float q) {
        const auto want = static_cast<std::uint32_t>(q * static_cast<float>(samples));
        std::uint32_t seen = 0;
        for (std::size_t i = 0; i < histogram.size(); ++i) {
            seen += histogram[i];
            if (seen > want) return static_cast<float>(i) / 63.0f;
        }
        return 1.0f;
    };
    const float meanLuma = static_cast<float>(lumaSum / std::max(1u, samples));
    const float textureComplexity = gradSamples > 0
        ? detail::clamp01(static_cast<float>(gradSum / static_cast<double>(gradSamples)) * 2.2f)
        : 0.0f;
    const bool dark = darkSurface.value_or(meanLuma < 0.50f);

    // 面纱颜色与浓度：从用户设定起步，遇高纹理复杂度壁纸或亮度不足时自适应补足护眼面纱
    float veilR = dark ? 0.07f : 1.0f, veilG = dark ? 0.08f : 1.0f, veilB = dark ? 0.10f : 1.0f;
    float veil = 0.06f + params.tintStrength * 0.36f;
    if (!liquid) {
        detail::unpackRgb(dark ? monet.darkTintRgb : monet.lightTintRgb, veilR, veilG, veilB);
        if (!dark) {
            // 提亮染色，让卡片从同色壁纸上浮起来
            veilR += (1.0f - veilR) * 0.45f;
            veilG += (1.0f - veilG) * 0.45f;
            veilB += (1.0f - veilB) * 0.45f;
        }
        veil = 0.38f + params.tintStrength * 0.40f;
    } else if (textureComplexity > 0.16f) {
        // 仅在高频杂乱壁纸上轻柔增厚护眼面纱（纯色/柔美渐变壁纸保持零额外遮罩）
        const float extraVeil = std::clamp((textureComplexity - 0.16f) * 0.24f, 0.0f, 0.18f);
        veil = std::min(0.84f, veil + extraVeil);
    }
    const float veilLuma = detail::rgbLuma(veilR, veilG, veilB);
    const float worst = percentile(dark ? 0.92f : 0.08f);
    const float target = dark ? 0.40f : 0.62f;
    if (dark ? worst > target : worst < target) {
        const float need = (target - worst) / (veilLuma - worst);
        veil = std::max(veil, std::clamp(need, 0.0f, 0.86f));
    }

    const float specRad = params.specularAngle * detail::kPi / 180.0f;
    // 角度按屏幕坐标理解：135° 为左上方来光
    const float lightX = std::cos(specRad);
    const float lightY = -std::sin(specRad);
    const float rim = liquid ? std::clamp(minDim * 0.13f, 9.0f * px1, 20.0f * px1) : 2.0f * px1;
    const float bend = liquid ? params.refraction * rim * 2.1f : 0.0f;
    const float split = liquid ? params.dispersion * rim * 0.34f : 0.0f;
    const float saturation = liquid ? params.saturation : std::min(1.5f, params.saturation * 0.95f);
    const float boxW = halfW - px1;
    const float boxH = halfH - px1;

    const bool hasCursorLight = liquid && cursor.active && cursor.intensity > 0.01f;
    const float curX = detail::clamp01(cursor.normX) * static_cast<float>(w);
    const float curY = detail::clamp01(cursor.normY) * static_cast<float>(h);
    const float curRadius = std::max(48.0f * px1, minDim * 0.62f);
    const float curInvR2 = 1.0f / (curRadius * curRadius);
    const float curStrength = detail::clamp01(cursor.intensity);

    res.image.width = w;
    res.image.height = h;
    res.image.pixels.assign(static_cast<std::size_t>(w) * h * 4u, 0u);
    double outLuma = 0.0;
    std::uint64_t outCount = 0;

    for (std::uint32_t y = 0; y < h; ++y) {
        const float py = static_cast<float>(y) + 0.5f - halfH;
        const float vertical = static_cast<float>(y) / static_cast<float>(h);
        for (std::uint32_t x = 0; x < w; ++x) {
            const float px = static_cast<float>(x) + 0.5f - halfW;
            const float d = superellipseSdf(px, py, boxW, boxH, radius);
            const float coverage = detail::clamp01(0.5f - d);
            if (coverage <= 0.0f) continue;

            const float depth = std::max(0.0f, -d);
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
            float r = soft.pixels[idx + 2] / 255.0f;
            float g = soft.pixels[idx + 1] / 255.0f;
            float b = soft.pixels[idx + 0] / 255.0f;
            float facing = 0.0f;

            if (depth < rim) {
                float nx = 0.0f, ny = 0.0f;
                superellipseNormal(px, py, boxW, boxH, radius, nx, ny);
                facing = nx * lightX + ny * lightY;
                if (bend > 0.05f || split > 0.05f) {
                    // 圆弧截面的凸透镜：贴边处斜率最大，向内迅速归零
                    const float t = 1.0f - depth / rim;
                    const float slope = 1.0f - std::sqrt(std::max(0.0f, 1.0f - t * t));
                    const float shift = bend * slope;
                    const float ca = split * slope;
                    const float sx = static_cast<float>(x) - nx * shift;
                    const float sy = static_cast<float>(y) - ny * shift;
                    float u1 = 0.0f, u2 = 0.0f;
                    detail::sampleBilinear(soft, sx - nx * ca, sy - ny * ca, r, u1, u2);
                    detail::sampleBilinear(soft, sx, sy, u1, g, u2);
                    detail::sampleBilinear(soft, sx + nx * ca, sy + ny * ca, u1, u2, b);
                }
            }

            const float luma = detail::rgbLuma(r, g, b);
            r = detail::clamp01(luma + (r - luma) * saturation);
            g = detail::clamp01(luma + (g - luma) * saturation);
            b = detail::clamp01(luma + (b - luma) * saturation);
            r += (veilR - r) * veil;
            g += (veilG - g) * veil;
            b += (veilB - b) * veil;

            float white = (1.0f - vertical) * (dark ? 0.025f : 0.05f);
            float cursorRimBoost = 0.0f;
            if (hasCursorLight) {
                const float dx = static_cast<float>(x) + 0.5f - curX;
                const float dy = static_cast<float>(y) + 0.5f - curY;
                const float falloff = std::exp(-(dx * dx + dy * dy) * curInvR2 * 2.4f);
                // 克制的表面追光漫反射 + 边缘倒角聚光增益
                white += falloff * curStrength * (dark ? 0.085f : 0.11f);
                cursorRimBoost = falloff * curStrength;
            }
            if (params.borderEnabled) {
                // 主光侧与对角的反光侧更亮，侧面只留一线微光
                const float lit = 0.22f + 0.78f * std::pow(std::abs(facing), 1.6f) * (facing > 0.0f ? 1.0f : 0.72f);
                const float line = detail::clamp01(1.0f - std::abs(depth - 1.5f * px1) / (1.0f * px1));
                white += line * (lit + cursorRimBoost * 0.55f) * (liquid ? (dark ? 0.46f : 0.88f) : (dark ? 0.14f : 0.34f));
                if (liquid && depth < rim) {
                    const float t = 1.0f - depth / rim;
                    white += t * t * t * (lit + cursorRimBoost * 0.45f) * (dark ? 0.10f : 0.22f);
                }
            }
            white = detail::clamp01(white);
            r += (1.0f - r) * white;
            g += (1.0f - g) * white;
            b += (1.0f - b) * white;

            if (params.borderEnabled) {
                // 最外一线压暗，让卡片在浅色壁纸上仍有明确轮廓
                const float outer = detail::clamp01(1.0f - depth / (0.9f * px1)) * (liquid ? (dark ? 0.34f : 0.26f) : 0.10f);
                r *= 1.0f - outer;
                g *= 1.0f - outer;
                b *= 1.0f - outer;
            }

            if ((x & 3u) == 0u && (y & 3u) == 0u) {
                outLuma += detail::rgbLuma(r, g, b);
                ++outCount;
            }
            const float alpha = coverage * cardOpacity;
            res.image.pixels[idx + 0] = detail::toByte(b * alpha);
            res.image.pixels[idx + 1] = detail::toByte(g * alpha);
            res.image.pixels[idx + 2] = detail::toByte(r * alpha);
            res.image.pixels[idx + 3] = detail::toByte(alpha);
        }
    }

    res.averageLuma = outCount > 0 ? static_cast<float>(outLuma / static_cast<double>(outCount)) : meanLuma;
    res.textureComplexity = textureComplexity;
    res.preferDarkText = !dark;
    return res;
}

/// 纯 C++23 矩形结构（用于全屏/最大化窗口遮挡休眠判定）。
struct ScreenRect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    constexpr bool valid() const noexcept { return right > left && bottom > top; }
    constexpr bool contains(const ScreenRect& inner, std::int32_t tolerancePx = 2) const noexcept {
        if (!valid() || !inner.valid()) return false;
        const std::int32_t tol = tolerancePx < 0 ? 0 : tolerancePx;
        return left <= inner.left + tol &&
               top <= inner.top + tol &&
               right >= inner.right - tol &&
               bottom >= inner.bottom - tol;
    }
};

/// 遮挡检测窗口样本（与 Win32 解耦，便于跨平台单测）。
struct OccluderWindow {
    ScreenRect bounds{};
    bool visible = false;
    bool minimized = false;
    bool cloaked = false;
    bool isWidgetSelf = false;
    bool isDesktopShell = false;
    bool isToolOrOverlay = false;
    bool opaque = true;
};

inline bool isWidgetRectOccluded(
    const ScreenRect& widgetRect,
    const std::vector<OccluderWindow>& occluders,
    std::int32_t tolerancePx = 2) noexcept {
    if (!widgetRect.valid()) return false;
    for (const auto& win : occluders) {
        if (!win.visible || win.minimized || win.cloaked || !win.opaque) continue;
        if (win.isWidgetSelf || win.isDesktopShell || win.isToolOrOverlay) continue;
        if (win.bounds.contains(widgetRect, tolerancePx)) {
            return true;
        }
    }
    return false;
}

inline bool areAllWidgetsOccluded(
    const std::vector<ScreenRect>& widgetRects,
    const std::vector<OccluderWindow>& occluders,
    std::int32_t tolerancePx = 2) noexcept {
    if (widgetRects.empty()) return false;
    for (const auto& wr : widgetRects) {
        if (!wr.valid()) continue;
        if (!isWidgetRectOccluded(wr, occluders, tolerancePx)) {
            return false;
        }
    }
    return true;
}

} // namespace island::desktop_glass
