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

/// 桌面小组件视觉主题体系。
enum class WidgetTheme : std::uint8_t {
    Default = 0, ///< 点屿原生设计（保留原有全部原创排版与色彩体系）
    MacOS = 1,   ///< macOS 液态玻璃主题（对齐 macOS 实机卡片比例、单色水晶与极简排版）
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
    WidgetTheme widgetTheme = WidgetTheme::Default;   ///< 桌面小组件视觉主题（默认 / macOS）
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

constexpr WidgetTheme parseWidgetTheme(std::wstring_view raw) noexcept {
    if (raw == L"macos" || raw == L"macOS" || raw == L"MacOS") return WidgetTheme::MacOS;
    return WidgetTheme::Default;
}

constexpr WidgetTheme parseWidgetThemeUtf8(std::string_view raw) noexcept {
    if (raw == "macos" || raw == "macOS" || raw == "MacOS") return WidgetTheme::MacOS;
    return WidgetTheme::Default;
}

constexpr std::wstring_view widgetThemeKeyWide(WidgetTheme theme) noexcept {
    return theme == WidgetTheme::MacOS ? L"macos" : L"default";
}

constexpr float cornerRadiusForPreset(
    CornerPreset preset,
    float w,
    float h,
    WidgetTheme theme = WidgetTheme::Default) noexcept {
    const float minDim = std::min(w, h);
    if (minDim < 100.0f) {
        // 1×1 / 2×1 / 4×1 紧凑微件保持精致圆润胶囊/方圆比例
        return preset == CornerPreset::Small ? minDim * 0.28f
             : (preset == CornerPreset::Large ? minDim * 0.48f : minDim * 0.38f);
    }
    if (theme == WidgetTheme::MacOS) {
        // 1:1 对齐 macOS 实机小组件饱满连续曲率圆角比例（164×164 小卡 ~27px，圆润如鹅卵石水滴玻璃）
        switch (preset) {
        case CornerPreset::Small:  return 22.0f;
        case CornerPreset::Large:  return 32.0f;
        case CornerPreset::Medium:
        default:                   return 27.0f;
        }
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

inline float srgbToLinear(float v) noexcept {
    const float c = clamp01(v);
    return c <= 0.04045f ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float rgbLinearLuma(float r, float g, float b) noexcept {
    return 0.2126f * srgbToLinear(r) + 0.7152f * srgbToLinear(g) + 0.0722f * srgbToLinear(b);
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

/// 生成 macOS 主题专用的流光蓝光影预览底板（还原实机桌面斜向流光波纹、左上暖沙高光与深邃宝石蓝海浪）。
inline BgraImage makeMacOSPreviewBackdrop(
    std::uint32_t width,
    std::uint32_t height) {
    BgraImage img;
    img.width = std::max<std::uint32_t>(1u, width);
    img.height = std::max<std::uint32_t>(1u, height);
    img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u, 255u);

    const float invW = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.width - 1u));
    const float invH = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.height - 1u));
    for (std::uint32_t y = 0; y < img.height; ++y) {
        const float v = static_cast<float>(y) * invH;
        const std::size_t row = static_cast<std::size_t>(y) * img.width * 4u;
        for (std::uint32_t x = 0; x < img.width; ++x) {
            const float u = static_cast<float>(x) * invW;
            // 复刻实机桌面标志性构图：左上温润暖灰沙 + 中部斜向流光蓝白波纹 + 右下深邃皇家蓝海浪
            const float diag = u * 0.78f + v * 0.66f;
            const float oceanMask = detail::clamp01((diag - 0.50f) * 3.2f);
            const float warmSand = std::exp(-((u - 0.14f) * (u - 0.14f) * 3.0f + (v - 0.34f) * (v - 0.34f) * 4.2f));
            const float skyCyan = std::exp(-((u - 0.70f) * (u - 0.70f) * 3.6f + (v - 0.16f) * (v - 0.16f) * 4.8f));
            const float waveCrest = std::exp(-std::pow((u * 0.84f + v * 0.56f - 0.72f) * 16.0f, 2.0f));
            const float ribbon = std::sin((u * 2.0f - v * 1.35f) * detail::kPi) * 0.5f + 0.5f;

            // 基础蓝调从柔和天空灰蓝过渡到深邃深邃皇家蓝
            float r = 0.54f * (1.0f - oceanMask) + 0.03f * oceanMask;
            float g = 0.64f * (1.0f - oceanMask) + 0.24f * oceanMask;
            float b = 0.78f * (1.0f - oceanMask) + 0.78f * oceanMask;

            // 叠加左上温润暖灰沙（左上柔和暖沙灰过渡）
            r += (0.82f - r) * warmSand * 0.74f;
            g += (0.77f - g) * warmSand * 0.72f;
            b += (0.70f - b) * warmSand * 0.74f;

            // 叠加右上清透晴空蓝（收敛青绿溢色，对齐实机右上天气卡片通透天蓝）
            r += (0.16f - r) * skyCyan * 0.52f;
            g += (0.56f - g) * skyCyan * 0.50f;
            b += (0.86f - b) * skyCyan * 0.54f;

            // 叠加右下波浪明暗层次与克制斜向晶白折痕（呈现清晰折射而不刺眼）
            r += (0.08f * ribbon + 0.30f * waveCrest);
            g += (0.10f * ribbon + 0.32f * waveCrest);
            b += (0.10f * ribbon + 0.30f * waveCrest);

            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            img.pixels[idx + 0] = detail::toByte(b);
            img.pixels[idx + 1] = detail::toByte(g);
            img.pixels[idx + 2] = detail::toByte(r);
            img.pixels[idx + 3] = 255u;
        }
    }
    return img;
}

/// 解析 `#RRGGBB` 或 `RRGGBB` 十六进制颜色字符串（忽略前后空白）。
inline std::optional<std::uint32_t> parseHexRgbWide(std::wstring_view raw) noexcept {
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t' || raw.front() == L'\r' || raw.front() == L'\n')) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t' || raw.back() == L'\r' || raw.back() == L'\n')) {
        raw.remove_suffix(1);
    }
    if (!raw.empty() && raw.front() == L'#') {
        raw.remove_prefix(1);
    }
    if (raw.size() != 6u) {
        return std::nullopt;
    }
    std::uint32_t rgb = 0u;
    for (const wchar_t ch : raw) {
        std::uint32_t nibble = 0u;
        if (ch >= L'0' && ch <= L'9') {
            nibble = static_cast<std::uint32_t>(ch - L'0');
        } else if (ch >= L'a' && ch <= L'f') {
            nibble = 10u + static_cast<std::uint32_t>(ch - L'a');
        } else if (ch >= L'A' && ch <= L'F') {
            nibble = 10u + static_cast<std::uint32_t>(ch - L'A');
        } else {
            return std::nullopt;
        }
        rgb = (rgb << 4u) | nibble;
    }
    return rgb;
}

/// 根据单个组件自定义颜色（预设名或 `#RRGGBB`）派生 现代柔和双色微渐层与自适应前景对比度。
inline std::optional<DynamicCardPalette> makeDynamicCardFromCustomColor(std::wstring_view customCardColor) noexcept {
    while (!customCardColor.empty() && (customCardColor.front() == L' ' || customCardColor.front() == L'\t')) {
        customCardColor.remove_prefix(1);
    }
    while (!customCardColor.empty() && (customCardColor.back() == L' ' || customCardColor.back() == L'\t')) {
        customCardColor.remove_suffix(1);
    }
    if (customCardColor.empty() || customCardColor == L"auto" || customCardColor == L"default") {
        return std::nullopt;
    }
    if (customCardColor == L"porcelain") return DynamicCardPalette{0xFFFFFFu, 0xF4F6FAu, 0x007AFFu, true};
    if (customCardColor == L"graphite")  return DynamicCardPalette{0x1A1B1Fu, 0x26282Fu, 0xFF9F0Au, false};
    if (customCardColor == L"berry")     return DynamicCardPalette{0x8E213Cu, 0xC43B5Au, 0xFFFFFFu, false};
    if (customCardColor == L"sky")       return DynamicCardPalette{0x2C76D6u, 0x68AFF8u, 0xFFFFFFu, false};
    if (customCardColor == L"glacier")   return DynamicCardPalette{0x2D7FB8u, 0x5AAEE0u, 0xFFFFFFu, false};
    if (customCardColor == L"forest")    return DynamicCardPalette{0x1F5E4Bu, 0x34866Eu, 0xFFFFFFu, false};
    if (customCardColor == L"terracotta") return DynamicCardPalette{0x9A3B26u, 0xCC6242u, 0xFFFFFFu, false};
    if (customCardColor == L"rose")      return DynamicCardPalette{0x9E3A55u, 0xC9647Eu, 0xFFFFFFu, false};
    if (customCardColor == L"indigo")    return DynamicCardPalette{0x28355Eu, 0x44578Cu, 0xFFFFFFu, false};
    if (customCardColor == L"violet")    return DynamicCardPalette{0x3E3364u, 0x5F5092u, 0xFDE68Au, false};

    const auto parsed = parseHexRgbWide(customCardColor);
    if (!parsed.has_value()) {
        return std::nullopt;
    }
    float r = 0.0f, g = 0.0f, b = 0.0f;
    detail::unpackRgb(*parsed, r, g, b);
    const float linLuma = detail::rgbLinearLuma(r, g, b);
    const bool preferDark = linLuma >= 0.36f;

    float h = 0.0f, s = 0.0f, l = 0.0f;
    detail::rgbToHsl(r, g, b, h, s, l);

    float tr = 0.0f, tg = 0.0f, tb = 0.0f;
    float br = 0.0f, bg = 0.0f, bb = 0.0f;
    float ar = 0.0f, ag = 0.0f, ab = 0.0f;

    if (preferDark) {
        // 浅色自定义卡：顶部清亮、底部柔和微降，文字用深炭墨水，强调色取同色系深沉色
        const float topL = detail::clamp01(l + 0.025f);
        const float botL = detail::clamp01(l - 0.055f);
        const float botS = detail::clamp01(s * 0.96f);
        detail::hslToRgb(h, s, topL, tr, tg, tb);
        detail::hslToRgb(h, botS, botL, br, bg, bb);
        if (s < 0.12f) {
            return DynamicCardPalette{detail::packRgb(tr, tg, tb), detail::packRgb(br, bg, bb), 0x007AFFu, true};
        }
        detail::hslToRgb(h, std::clamp(s * 1.15f, 0.45f, 0.85f), 0.34f, ar, ag, ab);
        return DynamicCardPalette{detail::packRgb(tr, tg, tb), detail::packRgb(br, bg, bb), detail::packRgb(ar, ag, ab), true};
    }

    // 中深色自定义卡：顶部略沉稳、底部柔和提亮呈现 现代微光梯度，前景自动切纯白高对比度
    const float topL = detail::clamp01(l * 0.88f);
    const float botL = detail::clamp01(std::min(0.68f, l + 0.09f));
    const float botS = detail::clamp01(s * 0.94f);
    detail::hslToRgb(h, s, topL, tr, tg, tb);
    detail::hslToRgb(h, botS, botL, br, bg, bb);
    if (s < 0.14f && l < 0.20f) {
        // 极深炭黑底色搭配经典暖金点缀
        return DynamicCardPalette{detail::packRgb(tr, tg, tb), detail::packRgb(br, bg, bb), 0xFF9F0Au, false};
    }
    return DynamicCardPalette{detail::packRgb(tr, tg, tb), detail::packRgb(br, bg, bb), 0xFFFFFFu, false};
}

/// 计算「彩色动态卡（ColorCard）」的语义渐变配色（现代低躁度高级色阶，支持按组件自定义颜色）。
inline DynamicCardPalette computeDynamicCardPalette(
    std::wstring_view kind,
    int weatherCode = 0,
    bool isDaytime = true,
    std::wstring_view noteColor = L"",
    std::wstring_view customCardColor = L"") noexcept {
    if (const auto custom = makeDynamicCardFromCustomColor(customCardColor); custom.has_value()) {
        return *custom;
    }
    // 1. Weather / Daylight（通透晴空蔚蓝 / 柔和云霭蓝灰 / 星河夜空靛蓝）
    if (kind == L"weather" || kind == L"weatherForecast" || kind == L"daylight") {
        if (!isDaytime) {
            return {0x13203Au, 0x273D66u, 0xFDE68Au, false};
        }
        if (weatherCode >= 95) return {0x2B3648u, 0x43536Cu, 0xFCD34Du, false};
        if ((weatherCode >= 51 && weatherCode <= 67) || (weatherCode >= 80 && weatherCode <= 86)) {
            return {0x38587Au, 0x5A7EA3u, 0xE0F2FEu, false};
        }
        if (weatherCode >= 71 && weatherCode <= 77) return {0xDFECF8u, 0xF0F6FCu, 0x007AFFu, true};
        if (weatherCode == 45 || weatherCode == 48) return {0x6F849Au, 0x94A8BCu, 0xFFFFFFu, false};
        if (weatherCode >= 1 && weatherCode <= 3) return {0x4C79A8u, 0x7BA4CCu, 0xFFFFFFu, false};
        return {0x2C76D6u, 0x68AFF8u, 0xFFD60Au, false};
    }

    // 2. Notes（温润白瓷纸底 + 经典温暖琥珀顶栏；保留薄荷/晴空/经典自定义配色）
    if (kind == L"note") {
        if (noteColor == L"mint" || noteColor == L"薄荷") return {0xCCEFE1u, 0xE7FAF2u, 0x0F766Eu, true};
        if (noteColor == L"sky" || noteColor == L"晴空") return {0xD8E9FEu, 0xEFF6FFu, 0x007AFFu, true};
        if (noteColor == L"classic" || noteColor == L"经典") return {0xF2F2F7u, 0xFFFFFFu, 0xEAB308u, true};
        return {0xFFFDF9u, 0xFBF7EEu, 0xEAB308u, true};
    }

    // 3. Calendar / Reminders / Screen Time（纯净白瓷卡 + 克制系统强调色）
    if (kind == L"calendar" || kind == L"lunarCalendar" || kind == L"miniCalendar" || kind == L"today" || kind == L"schedule") {
        return {0xFFFFFFu, 0xF6F7F9u, 0xFF3B30u, true};
    }
    if (kind == L"todos" || kind == L"screenTime" || kind == L"focusStats" || kind == L"clipboard") {
        return {0xFFFFFFu, 0xF5F6FAu, 0x007AFFu, true};
    }

    // 4. Music / Vinyl（沉稳丝绒莓红微光，告别荧光俗红）
    if (kind == L"music" || kind == L"vinylRecord") return {0x8E213Cu, 0xC43B5Au, 0xFFFFFFu, false};

    // 5. Clock / Stocks / Fitness（深邃曜石钛灰与石墨炭黑）
    if (kind == L"clock" || kind == L"analogClock" || kind == L"worldClock" ||
        kind == L"squareClock" || kind == L"glassClock" || kind == L"flipClock") {
        return {0x1A1B1Fu, 0x26282Fu, 0xFF9F0Au, false};
    }
    if (kind == L"systemPro" || kind == L"netSpeed" || kind == L"netQuality" || kind == L"diskSpeed" || kind == L"cpuTemp") {
        return {0x191A1Eu, 0x23252Cu, 0x30D158u, false};
    }
    if (kind == L"activityRings") return {0x141518u, 0x1D1F24u, 0xFF375Fu, false};

    // 6. Batteries / Wireless / Storage / System（纯净白瓷卡 + 清新系统强调色）
    if (kind == L"battery" || kind == L"wireless") return {0xFFFFFFu, 0xF4F6F9u, 0x34C759u, true};
    if (kind == L"storage" || kind == L"system") return {0xFFFFFFu, 0xF4F6FAu, 0x007AFFu, true};

    // 7. 饮水 / 习惯 / 白噪音（高级莫兰迪自然空气感色调）
    if (kind == L"hydration" || kind == L"waterGoal") return {0x2D7FB8u, 0x5AAEE0u, 0xFFFFFFu, false};
    if (kind == L"habitTracker" || kind == L"uptime") return {0x1F5E4Bu, 0x34866Eu, 0xFFFFFFu, false};
    if (kind == L"whiteNoise") return {0x1E4E5Fu, 0x357587u, 0xFFFFFFu, false};

    // 8. 专注 / 番茄钟 / 纪念日 / 倒计时（陶土暖橙、干枯玫瑰、焦糖暖金）
    if (kind == L"focus" || kind == L"pomodoro") return {0x9A3B26u, 0xCC6242u, 0xFFFFFFu, false};
    if (kind == L"anniversary") return {0x9E3A55u, 0xC9647Eu, 0xFFFFFFu, false};
    if (kind == L"countdown" || kind == L"yearProgress") return {0x8C5320u, 0xC18242u, 0xFFFFFFu, false};

    // 9. Shortcuts / Journal / Astronomy / AI Intelligence（克制冷静深靛蓝与暮光紫灰）
    if (kind == L"quickToggle" || kind == L"quickDock" || kind == L"shortcuts" ||
        kind == L"launcher" || kind == L"appFolder" || kind == L"volumeSlider" || kind == L"dropzone") {
        return {0x28355Eu, 0x44578Cu, 0xFFFFFFu, false};
    }
    if (kind == L"quote" || kind == L"polaroidMemories") return {0x322C4Du, 0x524878u, 0xFDE68Au, false};
    if (kind == L"moonPhase") return {0x0E1526u, 0x1C2942u, 0xFDE68Au, false};
    if (kind == L"aiQuota" || kind == L"aiAgentBoard" || kind == L"declarative") {
        return {0x1C223Bu, 0x2E385Cu, 0xC4B5FDu, false};
    }
    return {0x264B7Cu, 0x426FA6u, 0xFFFFFFu, false};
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

    // 双尺度光学滤波（点屿原生与 macOS 主题统一共享真·晶透液态玻璃光学引擎）：
    // - LiquidGlass：中心清澈透亮（默认仅极轻 1px 抗锯齿微柔，彻底告别“毛玻璃发糊感”，隔着玻璃能清晰看见背后壁纸细节；
    //   用户拉高模糊滑块时才平滑增强雾度），边缘凸透镜倒角带同步采样高清 rimSoft 实现丝滑折射弯折！
    // - MonetFrost：大半径柔和喷砂磨砂（10~24px 三遍高斯近似），呈现真正丝绒毛玻璃质感。
    BgraImage soft;
    soft.width = w;
    soft.height = h;
    BgraImage rimSoft;
    {
        if (liquid) {
            if (params.blur <= 0.05f) {
                soft.pixels = rawBackdrop.pixels;
            } else {
                const float sigma = (0.25f + params.blur * 1.45f) * px1;
                const int r = static_cast<int>(std::lround(sigma));
                if (r >= 1) {
                    std::vector<std::uint8_t> tmp;
                    detail::boxBlurPass(rawBackdrop.pixels, tmp, soft.pixels, w, h, r);
                    if (params.blur > 0.72f) {
                        std::vector<std::uint8_t> pass2;
                        detail::boxBlurPass(soft.pixels, tmp, pass2, w, h, std::max(1, r / 2));
                        soft.pixels.swap(pass2);
                    }
                } else {
                    soft.pixels = rawBackdrop.pixels;
                }
            }
        } else {
            // MonetFrost 采用大半径丝绒散射模糊（10~24px），保留背景莫奈色光流动而非糊成死平板
            const float sigma = (10.0f + params.blur * 14.0f) * px1;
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
    }
    const bool needRimSource = liquid && (params.refraction > 0.02f || params.dispersion > 0.02f);
    if (needRimSource) {
        rimSoft.width = w;
        rimSoft.height = h;
        rimSoft.pixels = rawBackdrop.pixels;
    }

    // 背景亮度统计与局部高频纹理复杂度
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
    const float meanLuma = static_cast<float>(lumaSum / std::max(1u, samples));
    const float textureComplexity = gradSamples > 0
        ? detail::clamp01(static_cast<float>(gradSum / static_cast<double>(gradSamples)) * 2.2f)
        : 0.0f;
    // 亮暗自适应阈值：
    // - macOS 主题液态玻璃在极亮/纯白壁纸（meanLuma >= 0.72，如白底漫画/纯浅壁纸）自动切为「晶透白玻璃 + 深炭字」，
    //   彻底杜绝在纯白壁纸上把卡片压成一块灰蒙蒙的补丁！在中亮彩图/蓝海浪/夜景（meanLuma < 0.72）保持优雅晶透白字；
    // - 点屿原生主题采用 0.54 均衡阈值。
    const float autoDarkThreshold = (liquid && params.widgetTheme == WidgetTheme::MacOS) ? 0.78f : 0.56f;
    const bool dark = darkSurface.value_or(meanLuma < autoDarkThreshold);

    // 基础光学染色（点屿原生与 macOS 主题统一升级为清澈晶透玻璃，绝不灰蒙蒙！）：
    // - LiquidGlass (light / 白底浅壁纸)：近乎无色透明清澈水晶（仅 4%~8% 极轻柔白透光），完全透出背后浅色壁纸与线条；
    // - LiquidGlass (dark / 彩图深壁纸)：极轻清透微吸光，让白字锐利清澈而不发灰闷；
    // - MonetFrost：莫奈壁纸取色磨砂。
    const bool isMacGlassDark = liquid && (params.widgetTheme == WidgetTheme::MacOS) && dark;
    const bool isLightCrystal = liquid && !dark;
    float veilR = isMacGlassDark ? 0.24f : (dark ? 0.08f : 0.992f);
    float veilG = isMacGlassDark ? 0.27f : (dark ? 0.10f : 0.994f);
    float veilB = isMacGlassDark ? 0.32f : (dark ? 0.13f : 1.000f);
    float baseVeil = isLightCrystal
        ? (0.04f + params.tintStrength * 0.12f)
        : (isMacGlassDark
            ? (0.045f + params.tintStrength * 0.095f)
            : (liquid
                ? (0.04f + params.tintStrength * 0.14f)
                : (0.24f + params.tintStrength * 0.28f)));
    if (!liquid) {
        detail::unpackRgb(dark ? monet.darkTintRgb : monet.lightTintRgb, veilR, veilG, veilB);
        if (!dark) {
            veilR += (1.0f - veilR) * 0.56f;
            veilG += (1.0f - veilG) * 0.56f;
            veilB += (1.0f - veilB) * 0.56f;
        }
    } else if (!isMacGlassDark && !isLightCrystal && textureComplexity > 0.22f) {
        baseVeil = std::min(0.36f, baseVeil + std::clamp((textureComplexity - 0.22f) * 0.14f, 0.0f, 0.09f));
    }

    const float specRad = params.specularAngle * detail::kPi / 180.0f;
    // 角度按屏幕坐标理解：135° 为左上方来光
    const float lightX = std::cos(specRad);
    const float lightY = -std::sin(specRad);
    // 真实厚水晶凸透镜倒角带（12~22px @1x），曲率圆润自然，消除高对比线条上的长条拉丝感！
    const float rim = liquid ? std::clamp(minDim * 0.135f, 12.0f * px1, 22.0f * px1) : (8.0f * px1);
    const float bend = liquid ? params.refraction * rim * 1.90f : 0.0f;
    const float split = liquid ? params.dispersion * rim * 0.18f : 0.0f;
    const float saturation = liquid
        ? std::min(params.saturation, isLightCrystal ? 1.12f : 1.18f)
        : std::min(1.5f, params.saturation * 0.95f);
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
            float rimT = 0.0f;

            if (depth < rim) {
                float nx = 0.0f, ny = 0.0f;
                superellipseNormal(px, py, boxW, boxH, radius, nx, ny);
                facing = nx * lightX + ny * lightY;
                rimT = 1.0f - depth / rim;
                if (bend > 0.05f || split > 0.05f) {
                    // 真实非球面凸透镜折射位移（Snell's Law 截面）：
                    // 在整个 14~26px 倒角带内平滑强烈向内弯折背景光带，并按 rimT 过渡采样高清 rimSoft，
                    // 呈现出与 macOS 实机一模一样的水晶边缘折射畸变与细腻色散！
                    const float slope = std::pow(rimT, 1.55f);
                    const float shift = bend * slope;
                    const float ca = split * slope;
                    const float sx = static_cast<float>(x) - nx * shift;
                    const float sy = static_cast<float>(y) - ny * shift;
                    float sr = 0.0f, sg = 0.0f, sb = 0.0f, u1 = 0.0f, u2 = 0.0f;
                    detail::sampleBilinear(soft, sx - nx * ca, sy - ny * ca, sr, u1, u2);
                    detail::sampleBilinear(soft, sx, sy, u1, sg, u2);
                    detail::sampleBilinear(soft, sx + nx * ca, sy + ny * ca, u1, u2, sb);
                    if (needRimSource) {
                        float cr = 0.0f, cg = 0.0f, cb = 0.0f;
                        detail::sampleBilinear(rimSoft, sx - nx * ca, sy - ny * ca, cr, u1, u2);
                        detail::sampleBilinear(rimSoft, sx, sy, u1, cg, u2);
                        detail::sampleBilinear(rimSoft, sx + nx * ca, sy + ny * ca, u1, u2, cb);
                        // 折射带越靠近边缘越清澈锐利，让弯曲的光线线条肉眼一眼清晰可见！
                        const float crispMix = std::clamp(std::pow(rimT, 0.72f) * 0.92f, 0.0f, 0.92f);
                        sr += (cr - sr) * crispMix;
                        sg += (cg - sg) * crispMix;
                        sb += (cb - sb) * crispMix;
                    }
                    r = sr;
                    g = sg;
                    b = sb;
                }
            }

            // 玻璃折射带微微增强色彩通透度（模拟高折射率水晶介质的提鲜效应）
            const float localSat = saturation + (liquid ? rimT * 0.14f : 0.0f);
            const float luma = detail::rgbLuma(r, g, b);
            r = detail::clamp01(luma + (r - luma) * localSat);
            g = detail::clamp01(luma + (g - luma) * localSat);
            b = detail::clamp01(luma + (b - luma) * localSat);

            // 基础光学染色（macOS 液态玻璃极轻盈通透，与周围壁纸无缝一体）
            r += (veilR - r) * baseVeil;
            g += (veilG - g) * baseVeil;
            b += (veilB - b) * baseVeil;

            // 莫奈毛玻璃专属：确定性高频亚像素喷砂磨砂颗粒（放在对比度安全护眼之前，既保留真实“毛”砂触感，
            // 又确保暗/亮极端壁纸下卡片中央全像素严格满足 WCAG >= 4.5:1 可读性红线）。
            if (!liquid) {
                std::uint32_t gh = (x * 374761393u) ^ (y * 668265263u) ^ 0x9E3779B9u;
                gh = (gh ^ (gh >> 13)) * 1274126177u;
                gh ^= (gh >> 16);
                const float grain = (static_cast<float>(gh & 0xFFFFu) / 65535.0f - 0.5f) * (dark ? 0.034f : 0.042f);
                r = detail::clamp01(r + grain);
                g = detail::clamp01(g + grain);
                b = detail::clamp01(b + grain);
            }

            // 逐像素保色相光学护眼：
            // - macOS 深色液态玻璃（isMacGlassDark）：仅用于中暗/彩图壁纸，温和保护极亮局部高光而不灰闷；
            // - 浅色晶透液态玻璃（!dark）：纯白/浅壁纸零压暗！仅对深色线条局部温和提亮保底（WCAG >= 4.5:1），
            //   因此白底壁纸保持 100% 晶亮通透，完全不会变灰蒙蒙！
            // - 默认深色液态玻璃 / 莫奈：严格守护 WCAG >= 4.5:1 安全可读区间。
            const float linLuma = detail::rgbLinearLuma(r, g, b);
            if (isMacGlassDark) {
                constexpr float kGentleKnee = 0.34f;
                constexpr float kGentleCap = 0.50f;
                if (linLuma > kGentleKnee) {
                    const float excess = linLuma - kGentleKnee;
                    const float compressed = kGentleKnee + (kGentleCap - kGentleKnee) * (excess / (excess + (kGentleCap - kGentleKnee) * 1.15f));
                    const float srgbScale = std::pow(std::clamp(compressed / std::max(linLuma, 1e-5f), 0.0f, 1.0f), 1.0f / 2.2f);
                    r *= srgbScale;
                    g *= srgbScale;
                    b *= srgbScale;
                }
            } else if (dark) {
                const float kKnee = liquid ? 0.125f : 0.105f;
                const float kCap = liquid ? 0.166f : 0.140f;
                if (linLuma > kKnee) {
                    const float excess = linLuma - kKnee;
                    const float compressed = kKnee + (kCap - kKnee) * (excess / (excess + (kCap - kKnee)));
                    const float srgbScale = std::pow(std::clamp(compressed / std::max(linLuma, 1e-5f), 0.0f, 1.0f), 1.0f / 2.2f);
                    r *= srgbScale;
                    g *= srgbScale;
                    b *= srgbScale;
                    const float tintBack = std::clamp((linLuma - kKnee) * 0.12f, 0.0f, 0.08f);
                    r += (veilR - r) * tintBack;
                    g += (veilG - g) * tintBack;
                    b += (veilB - b) * tintBack;
                }
            } else {
                const float kFloor = liquid ? 0.242f : 0.258f;
                if (linLuma < kFloor) {
                    const float curSrgb = std::pow(std::max(linLuma, 1e-5f), 1.0f / 2.2f);
                    const float tgtSrgb = std::pow(kFloor, 1.0f / 2.2f);
                    const float lift = std::clamp((tgtSrgb - curSrgb) / std::max(0.05f, 1.0f - curSrgb), 0.0f, 0.94f);
                    r += (veilR - r) * lift;
                    g += (veilG - g) * lift;
                    b += (veilB - b) * lift;
                }
            }

            // 顶部极轻环境天光 + 悬停追光 + 莫奈毛玻璃左上冷光薄釉 + 45° 斜向菲涅尔折光边
            float white = (1.0f - vertical) * (isLightCrystal ? 0.035f : (isMacGlassDark ? 0.022f : (liquid ? (dark ? 0.014f : 0.045f) : (dark ? 0.028f : 0.085f))));
            if (!liquid) {
                // 左上斜向柔和玻璃薄釉漫反射（真实"玻璃"冷光层，同时保证暗色莫奈可读性 >= 4.5:1）。
                const float diagGlaze = detail::clamp01(1.0f - (static_cast<float>(x) / static_cast<float>(w) * 0.55f + vertical * 0.85f));
                white += diagGlaze * diagGlaze * (dark ? 0.026f : 0.10f);
            }
            float cursorRimBoost = 0.0f;
            if (hasCursorLight) {
                const float dx = static_cast<float>(x) + 0.5f - curX;
                const float dy = static_cast<float>(y) + 0.5f - curY;
                const float falloff = std::exp(-(dx * dx + dy * dy) * curInvR2 * 2.4f);
                white += falloff * curStrength * (dark ? 0.085f : 0.11f);
                cursorRimBoost = falloff * curStrength;
            }
            if (params.borderEnabled) {
                if (liquid) {
                    // 双主题统一原生级 45° 斜向菲涅尔双弧折光边：
                    // 四条直边基线极轻，仅在左上弧与右下弧弯折处自然闪耀玻璃高光；
                    // 浅白壁纸上同时叠加一圈极细腻清澈的 1px 冰灰微轮廓（Beer-Lambert 玻璃边缘存在感），
                    // 让纯白壁纸上的玻璃卡片像真正透明水晶块一样清晰立住，绝不消失也绝不灰蒙蒙！
                    const float primaryArc = std::pow(std::max(0.0f, facing), 2.30f);
                    const float counterArc = std::pow(std::max(0.0f, -facing), 2.50f) * 0.72f;
                    const float rimLight = 0.075f + 0.925f * (primaryArc + counterArc);
                    const float hairline = detail::clamp01(1.0f - std::abs(depth - 0.90f * px1) / (1.05f * px1));
                    white += hairline * (rimLight + cursorRimBoost * 0.55f) * (dark ? 0.54f : 0.76f);
                    if (depth < rim) {
                        const float bevelGlow = std::pow(rimT, 4.8f);
                        white += bevelGlow * (0.14f + 0.86f * (primaryArc + counterArc) + cursorRimBoost * 0.40f) * (dark ? 0.17f : 0.22f);
                    }
                    if (!dark) {
                        // 纯白壁纸上的透明玻璃极细边缘轮廓线（仅 ~12% 冰灰折光壁，清晰勾出水晶边而不灰脏）
                        const float crystalEdge = detail::clamp01(1.0f - depth / (1.25f * px1)) * (0.11f + 0.05f * (1.0f - std::max(0.0f, facing)));
                        r *= 1.0f - crystalEdge;
                        g *= 1.0f - crystalEdge;
                        b *= 1.0f - crystalEdge * 0.92f;
                    }
                } else {
                    // 莫奈毛玻璃：清澈柔滑的 1.3px 磨砂玻璃折射亮边 + 轻微内倒角散射光晕 + 浅底微冰灰界定
                    const float primaryArc = std::pow(std::max(0.0f, facing), 1.90f);
                    const float counterArc = std::pow(std::max(0.0f, -facing), 2.20f) * 0.58f;
                    const float rimLight = 0.18f + 0.82f * (primaryArc + counterArc);
                    const float hairline = detail::clamp01(1.0f - std::abs(depth - 1.0f * px1) / (1.25f * px1));
                    white += hairline * rimLight * (dark ? 0.46f : 0.72f);
                    if (depth < rim) {
                        const float frostBevel = std::pow(rimT, 3.2f);
                        white += frostBevel * (0.22f + 0.78f * primaryArc) * (dark ? 0.12f : 0.18f);
                    }
                }
            }
            white = detail::clamp01(white);
            r += (1.0f - r) * white;
            g += (1.0f - g) * white;
            b += (1.0f - b) * white;

            if (params.borderEnabled && !liquid) {
                const float outer = detail::clamp01(1.0f - depth / (1.0f * px1)) * (dark ? 0.12f : 0.10f);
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

/// 1D 精确平方欧氏距离变换（Felzenszwalb-Huttenlocher 线性时间下包络算法，O(N) 零近似伪影）。
namespace detail {
inline void edt1d(
    const float* f,
    int n,
    float* d,
    std::vector<int>& v,
    std::vector<float>& z) {
    if (n <= 0) return;
    if (static_cast<int>(v.size()) < n) v.resize(static_cast<std::size_t>(n));
    if (static_cast<int>(z.size()) < n + 1) z.resize(static_cast<std::size_t>(n) + 1u);
    int k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
        float s = 0.0f;
        while (true) {
            const int vk = v[static_cast<std::size_t>(k)];
            const float denom = 2.0f * static_cast<float>(q - vk);
            s = ((f[q] + static_cast<float>(q * q)) - (f[vk] + static_cast<float>(vk * vk))) / denom;
            if (s <= z[static_cast<std::size_t>(k)] && k > 0) {
                --k;
            } else {
                break;
            }
        }
        ++k;
        v[static_cast<std::size_t>(k)] = q;
        z[static_cast<std::size_t>(k)] = s;
        z[static_cast<std::size_t>(k) + 1u] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[static_cast<std::size_t>(k) + 1u] < static_cast<float>(q)) {
            ++k;
        }
        const int vk = v[static_cast<std::size_t>(k)];
        const float dx = static_cast<float>(q - vk);
        d[q] = dx * dx + f[vk];
    }
}

/// 单通道灰度图快速 2 遍盒式模糊（用于柔和悬浮阴影）。
inline void boxBlurAlphaPass(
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
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(wi);
        int sum = 0;
        for (int k = -r; k <= r; ++k) sum += src[row + static_cast<std::size_t>(std::clamp(k, 0, wi - 1))];
        for (int x = 0; x < wi; ++x) {
            tmp[row + static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(sum * invSpan + 0.5f), 0, 255));
            sum += static_cast<int>(src[row + static_cast<std::size_t>(std::clamp(x + r + 1, 0, wi - 1))]) -
                   static_cast<int>(src[row + static_cast<std::size_t>(std::clamp(x - r, 0, wi - 1))]);
        }
    }
    for (int x = 0; x < wi; ++x) {
        int sum = 0;
        for (int k = -r; k <= r; ++k) sum += tmp[static_cast<std::size_t>(std::clamp(k, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)];
        for (int y = 0; y < hi; ++y) {
            dst[static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)] =
                static_cast<std::uint8_t>(std::clamp(static_cast<int>(sum * invSpan + 0.5f), 0, 255));
            sum += static_cast<int>(tmp[static_cast<std::size_t>(std::clamp(y + r + 1, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)]) -
                   static_cast<int>(tmp[static_cast<std::size_t>(std::clamp(y - r, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)]);
        }
    }
}
} // namespace detail

/// 3D 液态玻璃立体字形折射参数（对齐锁屏原图：平顶清澈水膜主体 + 柔和窄倒角折射 + 极轻丝绸微边，绝不重浮雕）。
struct LiquidGlassGlyphParams {
    float bevelPx = 9.0f;        ///< 边缘柔和折射倒角宽度（逻辑像素，窄而精致，中心保持平坦清澈）
    float refraction = 0.72f;    ///< 折射弯折强度 [0.0, 1.5]
    float dispersion = 0.22f;    ///< 细腻微色散强度 [0.0, 1.0]
    float specular = 0.45f;      ///< 边缘丝绸微光与暗边克制度 [0.0, 1.5]
    float volumeFrost = 0.07f;   ///< 玻璃本体清透体色浓度 [0.0, 0.35]
    float shadowAlpha = 0.08f;   ///< 极轻柔和悬浮托影 [0.0, 0.6]
    float lightAngleDeg = 128.0f;///< 主光源角度（度，默认左上方来光）
    float opacity = 1.0f;        ///< 整体不透明度
};

/// 将任意抗锯齿 Alpha 掩码（如 3D 胖体数字、衬线字形或液态水滴）合成为真实物理折射的 3D 透明水晶雕塑（预乘 BGRA）。
/// 直接叠加于桌面壁纸之上，无任何卡片外框：笔画内部真实折射弯曲背后山峦/云朵/壁纸纹理，
/// 边缘具有厚水晶全内反射暗折角、左上锐利镜面高光弧、右下二次反光与柔和悬浮投影。
inline BgraImage synthesizeLiquidGlassFromMask(
    const BgraImage& rawBackdrop,
    const std::vector<std::uint8_t>& alphaMask,
    const LiquidGlassGlyphParams& gp = {},
    float pixelScale = 1.0f) {
    BgraImage out;
    if (!rawBackdrop.valid()) return out;
    const std::uint32_t w = rawBackdrop.width;
    const std::uint32_t h = rawBackdrop.height;
    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (alphaMask.size() < count) return out;

    const float px1 = std::clamp(pixelScale, 0.5f, 4.0f);
    const float bevel = std::max(3.0f * px1, gp.bevelPx * px1);
    const float cardOpacity = std::clamp(gp.opacity, 0.05f, 1.0f);

    // 1. 准备极轻抗锯齿背景源（保留背后雪山/云朵锐利细节，同时防止折射锯齿）
    BgraImage crispBg;
    crispBg.width = w;
    crispBg.height = h;
    {
        const int r = std::max(1, static_cast<int>(std::lround(0.75f * px1)));
        std::vector<std::uint8_t> tmp;
        detail::boxBlurPass(rawBackdrop.pixels, tmp, crispBg.pixels, w, h, r);
    }

    // 2. 精确线性时间 2D 欧氏距离场（计算内部距离 insideDist，用于 3D 充气凸起高度场与平滑法线）
    constexpr float kInf = 1e12f;
    std::vector<float> tmpDist(count, 0.0f);
    std::vector<float> sqDist(count, 0.0f);
    const int wi = static_cast<int>(w);
    const int hi = static_cast<int>(h);
    std::vector<float> lineIn(static_cast<std::size_t>(std::max(wi, hi)));
    std::vector<float> lineOut(static_cast<std::size_t>(std::max(wi, hi)));
    std::vector<int> vBuf;
    std::vector<float> zBuf;

    // 行变换
    for (int y = 0; y < hi; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(wi);
        for (int x = 0; x < wi; ++x) {
            lineIn[static_cast<std::size_t>(x)] = (alphaMask[row + static_cast<std::size_t>(x)] >= 128u) ? kInf : 0.0f;
        }
        detail::edt1d(lineIn.data(), wi, lineOut.data(), vBuf, zBuf);
        for (int x = 0; x < wi; ++x) {
            tmpDist[row + static_cast<std::size_t>(x)] = lineOut[static_cast<std::size_t>(x)];
        }
    }
    // 列变换
    for (int x = 0; x < wi; ++x) {
        for (int y = 0; y < hi; ++y) {
            lineIn[static_cast<std::size_t>(y)] = tmpDist[static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)];
        }
        detail::edt1d(lineIn.data(), hi, lineOut.data(), vBuf, zBuf);
        for (int y = 0; y < hi; ++y) {
            sqDist[static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)] =
                std::sqrt(std::max(0.0f, lineOut[static_cast<std::size_t>(y)]));
        }
    }

    // 2b. 对欧氏距离场做 2 遍轻柔平滑，消除字体骨架脊线（medial axis crease），
    //     使每个数字的 3D 凸起剖面呈现如真正熔融液态玻璃般丝滑圆润的光学曲面！
    {
        const int sr = std::max(1, static_cast<int>(std::lround(1.8f * px1)));
        const float invSpan = 1.0f / static_cast<float>(2 * sr + 1);
        std::vector<float> smoothTmp(count, 0.0f);
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < hi; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(wi);
                float sum = 0.0f;
                for (int k = -sr; k <= sr; ++k) sum += sqDist[row + static_cast<std::size_t>(std::clamp(k, 0, wi - 1))];
                for (int x = 0; x < wi; ++x) {
                    smoothTmp[row + static_cast<std::size_t>(x)] = sum * invSpan;
                    sum += sqDist[row + static_cast<std::size_t>(std::clamp(x + sr + 1, 0, wi - 1))] -
                           sqDist[row + static_cast<std::size_t>(std::clamp(x - sr, 0, wi - 1))];
                }
            }
            for (int x = 0; x < wi; ++x) {
                float sum = 0.0f;
                for (int k = -sr; k <= sr; ++k) sum += smoothTmp[static_cast<std::size_t>(std::clamp(k, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)];
                for (int y = 0; y < hi; ++y) {
                    sqDist[static_cast<std::size_t>(y) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)] = sum * invSpan;
                    sum += smoothTmp[static_cast<std::size_t>(std::clamp(y + sr + 1, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)] -
                           smoothTmp[static_cast<std::size_t>(std::clamp(y - sr, 0, hi - 1)) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)];
                }
            }
        }
    }

    // 3. 极轻柔和外悬浮托影（几乎隐形，避免塑料浮雕脏边）
    std::vector<std::uint8_t> shadowMask;
    const int shOffX = static_cast<int>(std::lround(0.8f * px1));
    const int shOffY = static_cast<int>(std::lround(2.0f * px1));
    if (gp.shadowAlpha > 0.005f) {
        std::vector<std::uint8_t> t1, t2;
        const int sr = std::max(2, static_cast<int>(std::lround(4.5f * px1)));
        detail::boxBlurAlphaPass(alphaMask, t1, t2, w, h, sr);
        detail::boxBlurAlphaPass(t2, t1, shadowMask, w, h, sr);
    }

    const float rad = gp.lightAngleDeg * detail::kPi / 180.0f;
    const float lx = std::cos(rad);
    const float ly = -std::sin(rad);
    const float lLen = std::hypot(lx, ly);
    const float lnx = lLen > 1e-4f ? (lx / lLen) : -0.6f;
    const float lny = lLen > 1e-4f ? (ly / lLen) : -0.8f;

    out.width = w;
    out.height = h;
    out.pixels.assign(count * 4u, 0u);

    const int gradStep = std::max(1, static_cast<int>(std::lround(1.5f * px1)));
    for (int y = 0; y < hi; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(wi);
        const int ym = std::max(0, y - gradStep);
        const int yp = std::min(hi - 1, y + gradStep);
        const float vNorm = static_cast<float>(y) / static_cast<float>(std::max(1, hi));
        for (int x = 0; x < wi; ++x) {
            const std::size_t idx = row + static_cast<std::size_t>(x);
            const float cov = static_cast<float>(alphaMask[idx]) / 255.0f;

            // 外侧悬浮阴影采样
            float shA = 0.0f;
            if (!shadowMask.empty()) {
                const int sx = x - shOffX;
                const int sy = y - shOffY;
                if (sx >= 0 && sx < wi && sy >= 0 && sy < hi) {
                    shA = (static_cast<float>(shadowMask[static_cast<std::size_t>(sy) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(sx)]) / 255.0f) *
                          gp.shadowAlpha * cardOpacity;
                }
            }
            if (cov <= 0.002f) {
                if (shA > 0.002f) {
                    const std::size_t pIdx = idx * 4u;
                    // 极克制深冷灰影（预乘 BGRA）
                    out.pixels[pIdx + 0] = detail::toByte(0.06f * shA);
                    out.pixels[pIdx + 1] = detail::toByte(0.04f * shA);
                    out.pixels[pIdx + 2] = detail::toByte(0.03f * shA);
                    out.pixels[pIdx + 3] = detail::toByte(shA);
                }
                continue;
            }

            const float depth = sqDist[idx];
            const float uRaw = detail::clamp01(depth / bevel);
            // 平顶清澈液态水膜剖面：内部平坦通透，仅外缘平滑弯折（绝不中间鼓包像 3D 浮雕）
            const float u = uRaw * uRaw * (3.0f - 2.0f * uRaw);
            const float rimT = 1.0f - u;

            // 内部距离梯度指向中心，取反即外向单位法线 (nx, ny)
            const int xm = std::max(0, x - gradStep);
            const int xp = std::min(wi - 1, x + gradStep);
            const float gx = sqDist[row + static_cast<std::size_t>(xp)] - sqDist[row + static_cast<std::size_t>(xm)];
            const float gy = sqDist[static_cast<std::size_t>(yp) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)] -
                             sqDist[static_cast<std::size_t>(ym) * static_cast<std::size_t>(wi) + static_cast<std::size_t>(x)];
            const float gLen = std::hypot(gx, gy);
            const float nx = (gLen > 1e-4f) ? (-gx / gLen) : 0.0f;
            const float ny = (gLen > 1e-4f) ? (-gy / gLen) : -1.0f;

            // 柔和自然的水膜边缘折射：
            // 中心保留极轻柔水波偏移，主要折射集中在紧贴轮廓的柔和窄倒角带，把雪山拉出自然透明波纹而不锐利生硬
            const float edgeCurve = std::pow(rimT, 1.55f);
            const float bend = gp.refraction * bevel * 1.65f * edgeCurve;
            const float ca = gp.dispersion * bevel * 0.14f * edgeCurve;
            const float coreShift = gp.refraction * bevel * 0.08f * (1.0f - rimT);
            const float shift = bend + coreShift;
            const float sx = static_cast<float>(x) - nx * shift;
            const float sy = static_cast<float>(y) - ny * shift;

            float r = 0.0f, g = 0.0f, b = 0.0f, u1 = 0.0f, u2 = 0.0f;
            detail::sampleBilinear(crispBg, sx - nx * ca, sy - ny * ca, r, u1, u2);
            detail::sampleBilinear(crispBg, sx, sy, u1, g, u2);
            detail::sampleBilinear(crispBg, sx + nx * ca, sy + ny * ca, u1, u2, b);

            // 轻微提鲜，保持通透自然，不过度锐化对比
            const float luma = detail::rgbLuma(r, g, b);
            const float sat = 1.04f + 0.10f * rimT;
            r = detail::clamp01(luma + (r - luma) * sat);
            g = detail::clamp01(luma + (g - luma) * sat);
            b = detail::clamp01(luma + (b - luma) * sat);

            // 1) Beer-Lambert 同色系玻璃自吸收（彻底告别脏黑浮雕边！）：
            //    透明厚玻璃不发黑，而是让透过的壁纸光在本体与边缘按幂次自然加深色彩浓度：
            //    暖杏粉壁纸 -> 温柔玫瑰杏色边；蓝白雪山壁纸 -> 晶莹蓝灰冰晶边；纯白白云 -> 柔和浅银灰微边！
            const float facing = nx * lnx + ny * lny;
            const float edgeRing = detail::clamp01(1.0f - std::abs(depth - 0.9f * px1) / (1.5f * px1));
            const float rimGlowBand = std::pow(rimT, 2.2f);
            const float absorbPower = 1.0f + gp.volumeFrost * 1.35f +
                                      (edgeRing * 1.85f + rimGlowBand * (0.62f - 0.18f * std::max(0.0f, facing))) * gp.specular;
            r = std::pow(std::max(r, 0.002f), absorbPower);
            g = std::pow(std::max(g, 0.002f), absorbPower);
            b = std::pow(std::max(b, 0.002f), absorbPower);
            // 仅对接近纯白（> 0.78）区域补极柔冷银冰晶存在感，避免纯白云上字形融化
            const float whiteFactor = detail::clamp01((luma - 0.76f) * 4.2f);
            const float whiteGuard = whiteFactor * (0.055f + edgeRing * 0.24f + rimGlowBand * 0.11f) * gp.specular;
            const float darkGuard = 1.0f - whiteGuard;
            r *= darkGuard;
            g *= darkGuard;
            b *= darkGuard;

            // 2) 极轻薄清透玻璃体色（深底略提亮透水光，亮底保持原本柔和暖色不发灰）
            if (luma < 0.45f) {
                const float lift = (0.45f - luma) * 0.22f * (0.72f + 0.28f * rimT);
                r += (1.0f - r) * lift;
                g += (1.0f - g) * lift;
                b += (1.0f - b) * lift;
            }

            // 3) 锁屏同款精致柔和顶部内高光丝线（距轮廓 ~1.8px 处温柔提亮，中心 100% 平坦干净）
            const float topInnerLine = detail::clamp01(1.0f - std::abs(depth - 2.0f * px1) / (2.5f * px1));
            const float topMask = std::pow(std::max(0.0f, -ny * 0.85f + facing * 0.35f), 1.30f);
            const float botMask = std::pow(std::max(0.0f, ny * 0.75f - facing * 0.25f), 1.80f);
            const float topCaustic = topInnerLine * topMask * 0.56f * gp.specular;
            const float counterCaustic = topInnerLine * botMask * 0.22f * gp.specular;
            const float softRimSheen = std::pow(rimT, 4.0f) * 0.08f * gp.specular;
            const float topSheen = (1.0f - vNorm) * 0.030f;
            const float specHi = detail::clamp01(topCaustic + counterCaustic + softRimSheen + topSheen);
            r += (1.0f - r) * specHi;
            g += (1.0f - g) * specHi;
            b += (1.0f - b) * specHi;

            // 预乘合成：将字形玻璃按抗锯齿 cov 叠在柔和外投影之上
            const float glassA = cov * cardOpacity;
            const float outA = glassA + shA * (1.0f - glassA);
            const std::size_t pIdx = idx * 4u;
            const float premulR = r * glassA + 0.03f * shA * (1.0f - glassA);
            const float premulG = g * glassA + 0.04f * shA * (1.0f - glassA);
            const float premulB = b * glassA + 0.06f * shA * (1.0f - glassA);
            out.pixels[pIdx + 0] = detail::toByte(premulB);
            out.pixels[pIdx + 1] = detail::toByte(premulG);
            out.pixels[pIdx + 2] = detail::toByte(premulR);
            out.pixels[pIdx + 3] = detail::toByte(outA);
        }
    }
    return out;
}

/// 生成蓝天白云与雪山实拍感验收底板（专供检验 3D 液态玻璃立体数字穿过山脊与云层时的真实物理折射效果）。
inline BgraImage makeAlpinePreviewBackdrop(std::uint32_t width, std::uint32_t height) {
    BgraImage img;
    img.width = std::max<std::uint32_t>(1u, width);
    img.height = std::max<std::uint32_t>(1u, height);
    img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u, 255u);

    const float invW = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.width - 1u));
    const float invH = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.height - 1u));
    for (std::uint32_t y = 0; y < img.height; ++y) {
        const float v = static_cast<float>(y) * invH;
        const std::size_t row = static_cast<std::size_t>(y) * img.width * 4u;
        for (std::uint32_t x = 0; x < img.width; ++x) {
            const float u = static_cast<float>(x) * invW;
            // 顶部清澈蓝天
            float r = 0.42f + 0.28f * v;
            float g = 0.72f + 0.16f * v;
            float b = 0.90f + 0.06f * (1.0f - v);

            // 蓬松多层立体白云（多中心高斯团叠加）
            const float c1 = std::exp(-((u - 0.16f) * (u - 0.16f) * 24.f + (v - 0.34f) * (v - 0.34f) * 22.f));
            const float c2 = std::exp(-((u - 0.50f) * (u - 0.50f) * 18.f + (v - 0.26f) * (v - 0.26f) * 26.f));
            const float c3 = std::exp(-((u - 0.80f) * (u - 0.80f) * 16.f + (v - 0.22f) * (v - 0.22f) * 24.f));
            const float c4 = std::exp(-((u - 0.32f) * (u - 0.32f) * 32.f + (v - 0.46f) * (v - 0.46f) * 28.f));
            const float cloud = detail::clamp01((c1 + c2 + c3 + c4) * 1.15f);
            const float cloudShade = detail::clamp01((v - 0.18f) * 1.8f) * 0.16f;
            r += (0.96f - cloudShade - r) * cloud;
            g += (0.97f - cloudShade * 0.85f - g) * cloud;
            b += (0.99f - cloudShade * 0.65f - b) * cloud;

            // 高对比度自然雪山群峰（多频锯齿山脊 + 碎雪纹理，复刻真实高山冰川层次）
            const float ridge = 0.50f
                - 0.14f * std::abs(std::sin(u * 4.5f + 0.35f))
                - 0.055f * std::abs(std::cos(u * 11.2f - 0.8f))
                - 0.025f * std::sin(u * 27.0f)
                - 0.012f * std::cos(u * 59.0f);
            if (v > ridge) {
                const float md = detail::clamp01((v - ridge) * 4.0f);
                float mr = 0.10f + 0.09f * (1.0f - md);
                float mg = 0.24f + 0.11f * (1.0f - md);
                float mb = 0.45f + 0.13f * (1.0f - md);
                // 多频自然积雪山沟与冰川碎纹
                const float n1 = std::sin(u * 23.0f + v * 19.0f) * std::cos(u * 37.0f - v * 29.0f);
                const float n2 = std::sin(u * 61.0f - v * 43.0f) * 0.5f + 0.5f;
                const float ridgeSnow = detail::clamp01(1.0f - (v - ridge) * 16.0f);
                const float slopeSnow = detail::clamp01((n1 * 0.65f + n2 * 0.55f - 0.28f) * 2.6f) * (1.0f - md * 0.45f);
                const float snow = detail::clamp01(std::max(ridgeSnow * 0.90f, slopeSnow * 0.88f));
                mr += (0.94f - mr) * snow;
                mg += (0.96f - mg) * snow;
                mb += (0.99f - mb) * snow;
                const float edgeBlend = detail::clamp01((v - ridge) * 140.0f);
                r += (mr - r) * edgeBlend;
                g += (mg - g) * edgeBlend;
                b += (mb - b) * edgeBlend;
            }

            // 底部前景暖灰岩石（复刻实拍图底缘石块层次）
            const float rockLine = 0.84f - 0.05f * std::sin(u * 9.0f) - 0.03f * std::cos(u * 22.0f);
            if (v > rockLine) {
                const float rk = detail::clamp01((v - rockLine) * 80.0f);
                const float grain = 0.5f + 0.5f * std::sin(u * 55.0f + v * 30.0f);
                const float rr = 0.24f + 0.26f * grain;
                const float rg = 0.23f + 0.24f * grain;
                const float rb = 0.21f + 0.21f * grain;
                r += (rr - r) * rk;
                g += (rg - g) * rk;
                b += (rb - b) * rk;
            }

            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            img.pixels[idx + 0] = detail::toByte(b);
            img.pixels[idx + 1] = detail::toByte(g);
            img.pixels[idx + 2] = detail::toByte(r);
            img.pixels[idx + 3] = 255u;
        }
    }
    return img;
}

/// 生成暖杏粉柔光丝绸底板（暖杏粉丝绸柔光壁纸，验证 Beer-Lambert 同色吸收绝不发灰发脏）。
inline BgraImage makeWarmPeachPreviewBackdrop(std::uint32_t width, std::uint32_t height) {
    BgraImage img;
    img.width = std::max<std::uint32_t>(1u, width);
    img.height = std::max<std::uint32_t>(1u, height);
    img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u, 255u);
    const float invW = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.width - 1u));
    const float invH = 1.0f / static_cast<float>(std::max<std::uint32_t>(1u, img.height - 1u));
    for (std::uint32_t y = 0; y < img.height; ++y) {
        const float v = static_cast<float>(y) * invH;
        const std::size_t row = static_cast<std::size_t>(y) * img.width * 4u;
        for (std::uint32_t x = 0; x < img.width; ++x) {
            const float u = static_cast<float>(x) * invW;
            // 柔和奶油杏粉到蜜桃波浪弧面
            const float curve = 0.72f + 0.14f * std::sin(u * 2.6f - 0.5f);
            float r = 0.99f - 0.03f * v;
            float g = 0.87f - 0.16f * v;
            float b = 0.79f - 0.20f * v;
            if (v > curve) {
                const float blend = detail::clamp01((v - curve) * 18.0f);
                const float sr = 0.99f;
                const float sg = 0.92f - 0.05f * (v - curve);
                const float sb = 0.86f - 0.06f * (v - curve);
                r += (sr - r) * blend;
                g += (sg - g) * blend;
                b += (sb - b) * blend;
            } else {
                // 弧线上方轻柔蜜桃暗影过渡
                const float lip = std::exp(-std::pow((curve - v) * 12.0f, 2.0f)) * 0.12f;
                r -= lip * 0.25f;
                g -= lip * 0.95f;
                b -= lip * 1.15f;
            }
            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            img.pixels[idx + 0] = detail::toByte(b);
            img.pixels[idx + 1] = detail::toByte(g);
            img.pixels[idx + 2] = detail::toByte(r);
            img.pixels[idx + 3] = 255u;
        }
    }
    return img;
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

/// 对源背景像素做 FNV-1a 内容哈希，用于在壁纸/Live 采集/位置裁切变化时精确失效玻璃缓存。
inline std::uint64_t hashBackdropImage(const BgraImage& img) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    auto mix = [&](std::uint64_t v) noexcept {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(img.width);
    mix(img.height);
    const std::size_t n = img.pixels.size();
    mix(n);
    if (n == 0) return h;
    // 每个像素都参与哈希，确保局部背景变化不会复用旧底图。
    for (std::size_t i = 0; i + 3u < n; i += 4u) {
        const std::uint32_t px =
            static_cast<std::uint32_t>(img.pixels[i]) |
            (static_cast<std::uint32_t>(img.pixels[i + 1u]) << 8) |
            (static_cast<std::uint32_t>(img.pixels[i + 2u]) << 16) |
            (static_cast<std::uint32_t>(img.pixels[i + 3u]) << 24);
        mix(px);
    }
    if (n >= 4u) {
        const std::size_t last = n - 4u;
        const std::uint32_t tail =
            static_cast<std::uint32_t>(img.pixels[last]) |
            (static_cast<std::uint32_t>(img.pixels[last + 1u]) << 8) |
            (static_cast<std::uint32_t>(img.pixels[last + 2u]) << 16) |
            (static_cast<std::uint32_t>(img.pixels[last + 3u]) << 24);
        mix(tail);
    }
    return h;
}

/// 玻璃底图合成缓存键：覆盖采样源内容哈希、尺寸、材质、全部外观参数、DPI、深浅模式与悬停高光。
struct GlassSynthesisCacheKey {
    std::uint64_t backdropHash = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    WidgetMaterialKind material = WidgetMaterialKind::SolidDark;
    BackdropSampleMode backdropMode = BackdropSampleMode::Wallpaper;
    CornerPreset cornerPreset = CornerPreset::Medium;
    WidgetTheme widgetTheme = WidgetTheme::Default;
    std::int32_t refractionQ = 0;
    std::int32_t dispersionQ = 0;
    std::int32_t blurQ = 0;
    std::int32_t saturationQ = 0;
    std::int32_t specularAngleQ = 0;
    std::int32_t tintStrengthQ = 0;
    bool borderEnabled = true;
    std::int32_t cornerRadiusQ = 0;
    std::int32_t opacityQ = 0;
    std::int32_t dpiScaleQ = 0;
    std::int8_t forcedDarkTri = -1; // -1=nullopt, 0=false, 1=true
    std::uint32_t monetAccent = 0;
    std::uint32_t monetSeed = 0;
    std::uint32_t monetLightTint = 0;
    std::uint32_t monetDarkTint = 0;
    std::int32_t monetLumaQ = 0;
    bool monetPreferDark = false;
    bool cursorHovered = false;
    std::int32_t cursorNormXQ = 0;
    std::int32_t cursorNormYQ = 0;
    std::int32_t cursorStrengthQ = 0;

    bool operator==(const GlassSynthesisCacheKey&) const noexcept = default;
};

inline GlassSynthesisCacheKey makeGlassSynthesisCacheKey(
    const BgraImage& backdrop,
    WidgetMaterialKind material,
    const GlassParams& params,
    const MonetPalette& monet,
    float cornerRadiusPx,
    float opacity,
    float dpiScale,
    std::optional<bool> forcedDark,
    const CursorHighlight& cursorHighlight) noexcept {
    auto q1000 = [](float v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::lround(v * 1000.0f));
    };
    GlassSynthesisCacheKey key{};
    key.backdropHash = hashBackdropImage(backdrop);
    key.width = backdrop.width;
    key.height = backdrop.height;
    key.material = material;
    key.backdropMode = params.backdropMode;
    key.cornerPreset = params.cornerPreset;
    key.widgetTheme = params.widgetTheme;
    key.refractionQ = q1000(params.refraction);
    key.dispersionQ = q1000(params.dispersion);
    key.blurQ = q1000(params.blur);
    key.saturationQ = q1000(params.saturation);
    key.specularAngleQ = q1000(params.specularAngle);
    key.tintStrengthQ = q1000(params.tintStrength);
    key.borderEnabled = params.borderEnabled;
    key.cornerRadiusQ = q1000(cornerRadiusPx);
    key.opacityQ = q1000(opacity);
    key.dpiScaleQ = q1000(dpiScale);
    key.forcedDarkTri = forcedDark.has_value() ? (*forcedDark ? std::int8_t{1} : std::int8_t{0}) : std::int8_t{-1};
    key.monetAccent = monet.accentRgb;
    key.monetSeed = monet.seedRgb;
    key.monetLightTint = monet.lightTintRgb;
    key.monetDarkTint = monet.darkTintRgb;
    key.monetLumaQ = q1000(monet.averageLuma);
    key.monetPreferDark = monet.preferDarkText;
    key.cursorHovered = cursorHighlight.active;
    if (cursorHighlight.active) {
        key.cursorNormXQ = q1000(cursorHighlight.normX);
        key.cursorNormYQ = q1000(cursorHighlight.normY);
        key.cursorStrengthQ = q1000(cursorHighlight.intensity);
    }
    return key;
}

/// 有限容量玻璃底图合成 LRU 缓存（纯 C++23，零虚假静态跳过：任一真实输入变化即失效重算）。
class GlassSynthesisCache {
public:
    explicit GlassSynthesisCache(std::size_t maxEntries = 24u) noexcept
        : maxEntries_(maxEntries == 0u ? 1u : maxEntries) {}

    const GlassBackdropResult& getOrSynthesize(
        const BgraImage& backdrop,
        WidgetMaterialKind material,
        const GlassParams& params,
        const MonetPalette& monet,
        float cornerRadiusPx,
        float opacity = 1.0f,
        float dpiScale = 1.0f,
        std::optional<bool> forcedDark = std::nullopt,
        CursorHighlight cursorHighlight = {}) {
        const GlassSynthesisCacheKey key = makeGlassSynthesisCacheKey(
            backdrop, material, params, monet, cornerRadiusPx, opacity, dpiScale, forcedDark, cursorHighlight);
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].key == key) {
                ++hits_;
                if (i + 1u < entries_.size()) {
                    auto item = std::move(entries_[i]);
                    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
                    entries_.push_back(std::move(item));
                }
                return entries_.back().result;
            }
        }
        ++misses_;
        GlassBackdropResult res = synthesizeGlassBackdrop(
            backdrop, material, params, monet, cornerRadiusPx, opacity, dpiScale, forcedDark, cursorHighlight);
        if (entries_.size() >= maxEntries_) {
            entries_.erase(entries_.begin());
        }
        entries_.push_back(Entry{key, std::move(res)});
        return entries_.back().result;
    }

    void clear() noexcept {
        entries_.clear();
    }

    std::size_t size() const noexcept { return entries_.size(); }
    std::uint64_t hits() const noexcept { return hits_; }
    std::uint64_t misses() const noexcept { return misses_; }

private:
    struct Entry {
        GlassSynthesisCacheKey key{};
        GlassBackdropResult result{};
    };
    std::size_t maxEntries_ = 24u;
    std::vector<Entry> entries_;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
};

} // namespace island::desktop_glass
