#pragma once

#include "i18n_catalog.h"
#include "desktop_widget_lunar.h"

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace showcase_cards {

using Microsoft::WRL::ComPtr;

namespace detail {

inline constexpr float kPi = 3.14159265358979323846f;

constexpr float clamp01(float v) noexcept {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

inline float smoothstep(float edge0, float edge1, float x) noexcept {
    const float denom = edge1 - edge0;
    if (std::abs(denom) < 1e-6f) return x >= edge1 ? 1.0f : 0.0f;
    const float t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float hash2(int x, int y) noexcept {
    std::uint32_t n = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return static_cast<float>((n ^ (n >> 16)) & 0xFFFFu) / 65535.0f;
}

inline float valueNoise(float x, float y) noexcept {
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(ix);
    const float fy = y - static_cast<float>(iy);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);
    const float a = hash2(ix, iy);
    const float b = hash2(ix + 1, iy);
    const float c = hash2(ix, iy + 1);
    const float d = hash2(ix + 1, iy + 1);
    return (a * (1.0f - ux) + b * ux) * (1.0f - uy) + (c * (1.0f - ux) + d * ux) * uy;
}

inline float fbm(float x, float y) noexcept {
    float sum = 0.0f;
    float amp = 0.52f;
    float freq = 1.0f;
    for (int i = 0; i < 4; ++i) {
        sum += amp * valueNoise(x * freq, y * freq);
        freq *= 2.07f;
        amp *= 0.5f;
    }
    return sum;
}

inline std::uint8_t byteClamp(float v) noexcept {
    const float c = std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f;
    return static_cast<std::uint8_t>(std::clamp(c, 0.0f, 255.0f));
}

} // namespace detail

/// 标准矢量上一首/下一首播控图标（替代字符符号，边缘锐利对称）。
inline void drawMediaSkipIcon(
    ID2D1Factory* d2d,
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    float cx,
    float cy,
    float size,
    bool next,
    uint32_t rgb,
    float alpha) {
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    const float r = size * 0.5f;
    const float dir = next ? 1.0f : -1.0f;

    auto drawTri = [&](float tipX) {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (FAILED(d2d->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return;
        s->BeginFigure(D2D1::Point2F(tipX, cy), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(D2D1::Point2F(tipX - dir * r * 0.72f, cy - r * 0.56f));
        s->AddLine(D2D1::Point2F(tipX - dir * r * 0.72f, cy + r * 0.56f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
    };

    drawTri(cx + dir * r * 0.58f);
    drawTri(cx - dir * r * 0.06f);
    const float barX = cx + dir * r * 0.68f;
    rt->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(barX - 1.1f, cy - r * 0.54f, barX + 1.1f, cy + r * 0.54f), 1.f, 1.f),
        brush);
}

/// 彩色立体天气矢量图标（带柔和体积渐变与底缘阴影，在浅色玻璃上同样清晰晶莹）。
inline void drawRichWeatherIcon(
    ID2D1Factory* d2d,
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    float cx,
    float cy,
    float size,
    int code,
    bool isDay,
    bool lightSurface) {
    const float r = size * 0.5f;
    auto cap = roundStroke(d2d);

    auto drawSun = [&](float sx, float sy, float sr) {
        brush->SetColor(D2D1::ColorF(0xf59e0bu, 0.22f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr * 1.48f, sr * 1.48f), brush);
        D2D1_GRADIENT_STOP stops[]{
            {0.0f, D2D1::ColorF(0xfde047u, 1.0f)},
            {1.0f, D2D1::ColorF(0xf59e0bu, 1.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> grad;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(sx, sy - sr), D2D1::Point2F(sx, sy + sr)),
                coll.Get(), &grad))) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr, sr), grad.Get());
        } else {
            brush->SetColor(D2D1::ColorF(0xfbbf24u, 1.0f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr, sr), brush);
        }
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * detail::kPi * 0.25f;
            brush->SetColor(D2D1::ColorF(0xf59e0bu, 0.90f));
            rt->DrawLine(
                D2D1::Point2F(sx + std::cos(a) * sr * 1.24f, sy + std::sin(a) * sr * 1.24f),
                D2D1::Point2F(sx + std::cos(a) * sr * 1.56f, sy + std::sin(a) * sr * 1.56f),
                brush, std::max(1.2f, sr * 0.22f), cap.Get());
        }
    };

    auto drawCloud = [&](float kx, float ky, float kr, bool darkCloud) {
        // 柔和底投影，防止浅色玻璃上白云融化看不清
        brush->SetColor(D2D1::ColorF(0x334155u, lightSurface ? 0.18f : 0.28f));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(kx - kr * 0.56f, ky + kr * 0.14f, kx + kr * 0.56f, ky + kr * 0.48f), kr * 0.18f, kr * 0.18f),
            brush);

        const uint32_t topRgb = darkCloud ? 0xcbd5e1u : 0xffffffu;
        const uint32_t botRgb = darkCloud ? 0x94a3b8u : (lightSurface ? 0xcbd5e1u : 0xdbeafeu);
        D2D1_GRADIENT_STOP stops[]{
            {0.0f, D2D1::ColorF(topRgb, 0.98f)},
            {1.0f, D2D1::ColorF(botRgb, 0.98f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> grad;
        ID2D1Brush* fillB = brush;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(kx, ky - kr * 0.5f), D2D1::Point2F(kx, ky + kr * 0.45f)),
                coll.Get(), &grad))) {
            fillB = grad.Get();
        } else {
            brush->SetColor(D2D1::ColorF(botRgb, 0.98f));
        }

        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx - kr * 0.34f, ky + kr * 0.08f), kr * 0.36f, kr * 0.32f), fillB);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + kr * 0.34f, ky + kr * 0.12f), kr * 0.32f, kr * 0.28f), fillB);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + kr * 0.02f, ky - kr * 0.14f), kr * 0.40f, kr * 0.36f), fillB);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kx - kr * 0.56f, ky + kr * 0.04f, kx + kr * 0.56f, ky + kr * 0.40f), kr * 0.18f, kr * 0.18f), fillB);
    };

    if (code == 0) {
        if (isDay) {
            drawSun(cx, cy, r * 0.48f);
        } else {
            drawGlyph(d2d, rt, brush, L"moon", cx, cy, size * 0.92f, 0xf59e0bu, 1.0f);
        }
        return;
    }
    if (code >= 1 && code <= 3) {
        if (isDay) {
            drawSun(cx + r * 0.24f, cy - r * 0.22f, r * 0.33f);
        } else {
            drawGlyph(d2d, rt, brush, L"moon", cx + r * 0.26f, cy - r * 0.22f, size * 0.52f, 0xf59e0bu, 0.95f);
        }
        drawCloud(cx - r * 0.08f, cy + r * 0.08f, r * 0.88f, false);
        return;
    }
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 86)) {
        drawCloud(cx, cy - r * 0.14f, r * 0.86f, true);
        brush->SetColor(D2D1::ColorF(0x0ea5e9u, 1.0f));
        for (int i = -1; i <= 1; ++i) {
            const float rx = cx + static_cast<float>(i) * r * 0.32f;
            rt->DrawLine(D2D1::Point2F(rx, cy + r * 0.36f), D2D1::Point2F(rx - r * 0.12f, cy + r * 0.72f),
                         brush, std::max(1.3f, r * 0.14f), cap.Get());
        }
        return;
    }
    if (code >= 71 && code <= 77) {
        drawCloud(cx, cy - r * 0.14f, r * 0.86f, false);
        brush->SetColor(D2D1::ColorF(0x38bdf8u, 1.0f));
        for (int i = -1; i <= 1; ++i) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + static_cast<float>(i) * r * 0.34f, cy + r * 0.56f),
                                          std::max(1.5f, r * 0.12f), std::max(1.5f, r * 0.12f)), brush);
        }
        return;
    }
    if (code >= 95) {
        drawCloud(cx, cy - r * 0.16f, r * 0.86f, true);
        drawGlyph(d2d, rt, brush, L"bolt", cx, cy + r * 0.48f, r * 0.78f, 0xf59e0bu, 1.0f);
        return;
    }
    drawCloud(cx, cy, r * 0.90f, true);
}

/// 精致克制的温标区间渐变条（4.5px 细腻高度，自然天空温度色阶）。
inline void drawTempGradientBar(
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    float x,
    float y,
    float w,
    float h,
    float startFrac,
    float endFrac,
    const AppleTokens& c) {
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(c.trackBg, c.trackBgAlpha * 1.1f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);

    const float s = std::clamp(startFrac, 0.0f, 0.94f);
    const float e = std::clamp(endFrac, s + 0.08f, 1.0f);
    const float fx = x + w * s;
    const float fw = std::max(h, w * (e - s));

    D2D1_GRADIENT_STOP stops[]{
        {0.00f, D2D1::ColorF(0x4ea8deu, 0.95f)},
        {0.42f, D2D1::ColorF(0x52c49eu, 0.95f)},
        {0.76f, D2D1::ColorF(0xf2c14eu, 0.95f)},
        {1.00f, D2D1::ColorF(0xeb7f38u, 0.95f)},
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1LinearGradientBrush> grad;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 4, &coll)) &&
        SUCCEEDED(rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x + w, y)),
            coll.Get(), &grad))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, y, std::min(x + w, fx + fw), y + h), r, r), grad.Get());
    } else {
        brush->SetColor(D2D1::ColorF(kAmber, 1.0f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, y, std::min(x + w, fx + fw), y + h), r, r), brush);
    }
}

/// 逐像素三维球面投影 + 分形月海纹理 + 真实柔和晨昏线天文月面渲染（无粗边框、无粗糙几何圆）。
inline void drawPhotorealisticMoonDisc(
    ID2D1RenderTarget* rt,
    float cx,
    float cy,
    float radius,
    const island::desktop_astro::MoonPhaseInfo& moon) {
    const std::uint32_t dim = static_cast<std::uint32_t>(std::clamp(std::lround(radius * 4.4f), 96L, 320L));
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(dim) * dim * 4u, 0u);

    const float half = static_cast<float>(dim) * 0.5f;
    const float radPx = half * 0.90f; // 预留柔和边缘晕光空间

    // 太阳方向向量：phase=0（新月）背光(0,0,-1)，phase=0.5（满月）正光(0,0,+1)
    const float angle = static_cast<float>(moon.phaseFraction * 2.0 * 3.14159265358979323846);
    float lx = std::sin(angle);
    float ly = -0.14f;
    float lz = -std::cos(angle);
    const float lLen = std::hypot(lx, ly, lz);
    lx /= lLen; ly /= lLen; lz /= lLen;

    for (std::uint32_t y = 0; y < dim; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f - half) / radPx;
        const std::size_t row = static_cast<std::size_t>(y) * dim * 4u;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f - half) / radPx;
            const float r2 = dx * dx + dy * dy;
            const float dist = std::sqrt(r2);

            if (dist > 1.09f) continue;

            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            if (dist > 1.0f) {
                // 极柔和的球面外缘月晕（仅在亮侧微微发光）
                const float glowFalloff = detail::smoothstep(1.09f, 1.0f, dist);
                const float sideLit = detail::clamp01(dx * lx + dy * ly + 0.35f) * static_cast<float>(moon.illumination);
                const float ga = glowFalloff * glowFalloff * sideLit * 0.24f;
                pixels[idx + 0] = detail::byteClamp(0.84f * ga);
                pixels[idx + 1] = detail::byteClamp(0.89f * ga);
                pixels[idx + 2] = detail::byteClamp(0.95f * ga);
                pixels[idx + 3] = detail::byteClamp(ga);
                continue;
            }

            // 球面法线与球面经纬度映射
            const float nz = std::sqrt(std::max(0.0f, 1.0f - r2));
            const float lon = std::atan2(dx, nz);
            const float lat = std::asin(std::clamp(dy, -1.0f, 1.0f));

            // 多尺度程序化月海（Maria）+ 高地微陨坑起伏纹理
            const float mariaMacro = detail::fbm(lon * 2.1f + 3.4f, lat * 2.3f + 1.8f);
            const float mariaMid = detail::fbm(lon * 4.8f - 1.7f, lat * 4.6f + 4.1f);
            const float craterFine = detail::fbm(lon * 13.5f + 7.2f, lat * 13.5f - 2.9f);
            const float mariaMask = detail::smoothstep(0.40f, 0.66f, mariaMacro * 0.72f + mariaMid * 0.28f);
            const float albedo = 0.54f + 0.34f * mariaMask + (craterFine - 0.5f) * 0.16f;

            // 粗糙球面漫反射 + 柔和晨昏线过渡 + 微妙地球反照（Earthshine）
            const float ndotl = dx * lx + dy * ly + nz * lz;
            const float terminator = detail::smoothstep(-0.07f, 0.26f, ndotl);
            const float diffuse = std::pow(std::max(0.0f, ndotl), 0.78f);
            const float limbDark = 0.78f + 0.22f * std::pow(nz, 0.45f);
            const float earthshine = 0.085f + 0.045f * mariaMask;

            const float litVal = (earthshine + (0.94f * diffuse + 0.12f) * terminator) * albedo * limbDark;

            // 暖月光银白色调（暗面偏冷月灰蓝，亮面偏温润月白）
            const float rCol = litVal * (0.94f + 0.06f * terminator);
            const float gCol = litVal * (0.95f + 0.03f * terminator);
            const float bCol = litVal * (1.02f - 0.06f * terminator);

            const float edgeAA = detail::smoothstep(1.0f, 0.975f, dist);
            pixels[idx + 0] = detail::byteClamp(bCol * edgeAA);
            pixels[idx + 1] = detail::byteClamp(gCol * edgeAA);
            pixels[idx + 2] = detail::byteClamp(rCol * edgeAA);
            pixels[idx + 3] = detail::byteClamp(edgeAA);
        }
    }

    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(dim, dim), pixels.data(), dim * 4u, &props, &bmp)) && bmp) {
        const float drawR = radius * 1.11f;
        rt->DrawBitmap(bmp.Get(),
                       D2D1::RectF(cx - drawR, cy - drawR, cx + drawR, cy + drawR),
                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
}

/// 逐像素各向异性丝绸光锥黑胶唱盘（真实 360° 光泽扇面 + 超精细同心沟槽 + 彩色渐变唱片纸标）。
inline void drawPhotorealisticVinylDisc(
    ID2D1RenderTarget* rt,
    float cx,
    float cy,
    float radius,
    float spinRad) {
    const std::uint32_t dim = static_cast<std::uint32_t>(std::clamp(std::lround(radius * 4.2f), 112L, 360L));
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(dim) * dim * 4u, 0u);
    const float half = static_cast<float>(dim) * 0.5f;
    const float radPx = half * 0.94f;

    for (std::uint32_t y = 0; y < dim; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f - half) / radPx;
        const std::size_t row = static_cast<std::size_t>(y) * dim * 4u;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f - half) / radPx;
            const float dist = std::hypot(dx, dy);
            if (dist > 1.05f) continue;

            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            if (dist > 1.0f) {
                // 柔和外投影
                const float sh = detail::smoothstep(1.05f, 1.0f, dist) * 0.24f;
                pixels[idx + 3] = detail::byteClamp(sh);
                continue;
            }

            float rCol = 0.0f, gCol = 0.0f, bCol = 0.0f;
            if (dist < 0.075f) {
                // 中心银边轴孔
                const float ring = detail::smoothstep(0.055f, 0.075f, dist);
                rCol = gCol = bCol = 0.08f + 0.65f * ring;
            } else if (dist < 0.355f) {
                // 精致唱片纸标（柔和落日玫瑰渐变 + 旋转微纹理）
                const float theta = std::atan2(dy, dx) - spinRad;
                const float gx = 0.5f + 0.5f * std::cos(theta);
                const float gy = 0.5f + 0.5f * std::sin(theta);
                rCol = 0.88f - 0.34f * gy;
                gCol = 0.34f + 0.16f * gx;
                bCol = 0.48f + 0.38f * gy;
                // 精致白色纸标内环线
                if (std::abs(dist - 0.295f) < 0.008f) {
                    rCol = rCol * 0.65f + 0.35f;
                    gCol = gCol * 0.65f + 0.35f;
                    bCol = bCol * 0.65f + 0.35f;
                }
                // 纸标与黑胶交界微暗边
                if (dist > 0.342f) {
                    rCol *= 0.65f; gCol *= 0.65f; bCol *= 0.65f;
                }
            } else {
                // 黑胶沟槽区：精细同心正弦微沟槽 + 真实各向异性双瓣丝绸高光光锥
                const float theta = std::atan2(dy, dx);
                const float groove = 0.5f + 0.5f * std::sin(dist * 210.0f);
                const float subGroove = 0.5f + 0.5f * std::sin(dist * 52.0f + 0.6f);
                const float aniso = std::pow(std::abs(std::cos(2.0f * (theta - 0.72f))), 5.5f);
                const float secondaryAniso = std::pow(std::abs(std::cos(2.0f * (theta - 0.72f) + 0.35f)), 14.0f);

                const float band = detail::smoothstep(0.36f, 0.42f, dist) * detail::smoothstep(0.985f, 0.94f, dist);
                const float baseDark = 0.068f + 0.022f * groove + 0.012f * subGroove;
                const float sheen = (0.19f * aniso + 0.10f * secondaryAniso) * (0.72f + 0.28f * groove) * band;
                // 外唇物理倒角反光
                const float rimBevel = detail::smoothstep(0.955f, 0.992f, dist) * (0.14f + 0.12f * std::max(0.0f, -dy));

                const float v = baseDark + sheen + rimBevel;
                rCol = v * 0.98f;
                gCol = v * 1.00f;
                bCol = v * 1.05f;
            }

            const float edgeAA = detail::smoothstep(1.0f, 0.982f, dist);
            pixels[idx + 0] = detail::byteClamp(bCol * edgeAA);
            pixels[idx + 1] = detail::byteClamp(gCol * edgeAA);
            pixels[idx + 2] = detail::byteClamp(rCol * edgeAA);
            pixels[idx + 3] = detail::byteClamp(edgeAA);
        }
    }

    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(dim, dim), pixels.data(), dim * 4u, &props, &bmp)) && bmp) {
        const float drawR = radius * 1.06f;
        rt->DrawBitmap(bmp.Get(),
                       D2D1::RectF(cx - drawR, cy - drawR, cx + drawR, cy + drawR),
                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
}

/// 绘制 8 款光学美学桌面组件；命中并返回 true，否则交由原管线处理。
inline bool paintShowcaseWidget(
    ID2D1Factory* d2d,
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    const TextKit& tk,
    float w,
    float h,
    const WidgetRenderData& d,
    const AppleTokens& c) {
    const auto& k = d.kind;
    const bool isWide = (w >= 260.f);
    const bool isTall = (h >= 260.f);
    const bool isSmall = (!isWide && !isTall);
    constexpr float pad = surface_layout::cardInset;

    auto titleOf = [&](View fallback) {
        auto text = safeField(d.config, L"title");
        return text.empty() ? Text(fallback) : text;
    };

    // 1. glassClock —— 透明玻璃大时钟（多层玻璃微雕通透质感，支持 2–7 格宽幅自适应）
    if (k == L"glassClock") {
        const bool showSec = d.config && d.config.GetNamedBoolean(L"showSeconds", false);
        const bool use12h = d.config && d.config.GetNamedBoolean(L"hour12", false);
        int hr = d.now.wHour;
        if (use12h) {
            hr = hr % 12;
            if (hr == 0) hr = 12;
        }
        wchar_t timeBuf[24]{};
        if (showSec) {
            swprintf_s(timeBuf, L"%d:%02u:%02u", hr, d.now.wMinute, d.now.wSecond);
        } else {
            swprintf_s(timeBuf, L"%d:%02u", hr, d.now.wMinute);
        }
        wchar_t dateBuf[48]{};
        swprintf_s(dateBuf, island::i18n::trWCStr(island::i18n::TextKey::WidgetDateMdWdPrintf), d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());

        const float widthScale = std::clamp(w / 340.f, 0.55f, 1.55f);
        const float dateFontSz = std::clamp(14.5f * widthScale, 12.f, 20.f);
        const float heroSz = std::clamp((showSec ? 60.f : 82.f) * widthScale, 36.f, 118.f);
        auto fDate = tk.make(dateFontSz, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto fTime = tk.make(heroSz, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);

        const float dateY = isTall ? (h * 0.24f) : (h * 0.12f);
        const float timeY = dateY + dateFontSz + 10.f;
        const float timeH = heroSz * 1.18f;

        // 玻璃刻蚀多层立体字：柔暗底投影 + 半透磨砂主体 + 1px 顶缘亮光折边
        const uint32_t dropCol = 0x0f172au;
        const uint32_t hiCol = 0xffffffu;
        const uint32_t mainCol = c.light ? 0x1e332eu : 0xf8fafcu;
        const float mainAlpha = c.light ? 0.58f : 0.86f;

        drawText(rt, brush, fDate.Get(), dateBuf, D2D1::RectF(8.f, dateY + 1.2f, w - 8.f, dateY + 28.f), dropCol, c.light ? 0.12f : 0.34f);
        drawText(rt, brush, fDate.Get(), dateBuf, D2D1::RectF(8.f, dateY - 0.6f, w - 8.f, dateY + 26.f), hiCol, c.light ? 0.55f : 0.22f);
        drawText(rt, brush, fDate.Get(), dateBuf, D2D1::RectF(8.f, dateY, w - 8.f, dateY + 27.f), mainCol, c.light ? 0.72f : 0.88f);

        drawText(rt, brush, fTime.Get(), timeBuf, D2D1::RectF(4.f, timeY + 2.4f, w - 4.f, timeY + timeH + 2.4f), dropCol, c.light ? 0.14f : 0.38f);
        drawText(rt, brush, fTime.Get(), timeBuf, D2D1::RectF(4.f, timeY - 1.0f, w - 4.f, timeY + timeH - 1.0f), hiCol, c.light ? 0.70f : 0.28f);
        drawText(rt, brush, fTime.Get(), timeBuf, D2D1::RectF(4.f, timeY, w - 4.f, timeY + timeH), mainCol, mainAlpha);

        if (isTall) {
            const auto lunar = island::desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
            const std::wstring sub = lunar.gzYear + island::i18n::trWStr(island::i18n::TextKey::WidgetDateYearSep) + lunar.monthName + lunar.dayName;
            auto fSubC = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fSubC.Get(), sub, D2D1::RectF(16.f, timeY + timeH + 8.f, w - 16.f, timeY + timeH + 32.f),
                     mainCol, c.light ? 0.62f : 0.72f);
        }
        return true;
    }

    // 2. squareClock —— 多表盘精密机械/刻度时钟（square / digitalRim / minimal / classic）
    if (k == L"squareClock") {
        std::wstring face = safeField(d.config, L"faceStyle", L"square");
        const float side = isWide ? std::min(w * 0.48f, h) : std::min(w, h);
        const float ox = isWide ? 6.f : (w - side) * 0.5f;
        const float oy = (h - side) * 0.5f;
        const float cx = ox + side * 0.5f;
        const float cy = oy + side * 0.5f;
        auto cap = roundStroke(d2d);

        if (face == L"digitalRim") {
            drawSquircleTicks(d2d, rt, brush, ox, oy, side, d.now.wSecond, 60, c.orange, c.textSecondary, c.textSecondaryAlpha * 0.48f);
            wchar_t hm[16]{};
            swprintf_s(hm, L"%d:%02u", d.now.wHour, d.now.wMinute);
            auto fDig = tk.make(side * 0.25f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fDig.Get(), hm, D2D1::RectF(ox + 12.f, cy - side * 0.16f, ox + side - 12.f, cy + side * 0.16f), c.textPrimary);
        } else {
            const float dialR = side * 0.40f;
            if (face == L"square") {
                drawSquircleTicks(d2d, rt, brush, ox, oy, side, 0, 60, c.red, c.textSecondary, c.textSecondaryAlpha * 0.60f);
                auto fNum = tk.make(std::max(11.f, side * 0.092f), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
                drawText(rt, brush, fNum.Get(), L"12", D2D1::RectF(cx - 16.f, oy + side * 0.14f, cx + 16.f, oy + side * 0.27f), c.textPrimary);
                drawText(rt, brush, fNum.Get(), L"6",  D2D1::RectF(cx - 16.f, oy + side * 0.73f, cx + 16.f, oy + side * 0.86f), c.textPrimary);
                drawText(rt, brush, fNum.Get(), L"9",  D2D1::RectF(ox + side * 0.13f, cy - 10.f, ox + side * 0.26f, cy + 10.f), c.textPrimary);
                drawText(rt, brush, fNum.Get(), L"3",  D2D1::RectF(ox + side * 0.74f, cy - 10.f, ox + side * 0.87f, cy + 10.f), c.textPrimary);
            } else if (face == L"minimal") {
                for (int i = 0; i < 12; ++i) {
                    const float a = static_cast<float>(i) * detail::kPi / 6.f;
                    const bool major = (i % 3 == 0);
                    const float r0 = dialR * (major ? 0.72f : 0.80f);
                    brush->SetColor(D2D1::ColorF(c.textPrimary, major ? 0.94f : 0.46f));
                    rt->DrawLine(D2D1::Point2F(cx + std::sin(a) * r0, cy - std::cos(a) * r0),
                                 D2D1::Point2F(cx + std::sin(a) * dialR, cy - std::cos(a) * dialR),
                                 brush, major ? 2.4f : 1.3f, cap.Get());
                }
            } else {
                for (int i = 0; i < 60; ++i) {
                    const float a = static_cast<float>(i) * detail::kPi / 30.f;
                    const bool hrTick = (i % 5 == 0);
                    const float r0 = dialR * (hrTick ? 0.85f : 0.92f);
                    brush->SetColor(D2D1::ColorF(c.textPrimary, hrTick ? 0.88f : 0.36f));
                    rt->DrawLine(D2D1::Point2F(cx + std::sin(a) * r0, cy - std::cos(a) * r0),
                                 D2D1::Point2F(cx + std::sin(a) * dialR, cy - std::cos(a) * dialR),
                                 brush, hrTick ? 1.8f : 1.0f, cap.Get());
                }
                auto fSmallNum = tk.make(std::max(9.f, side * 0.072f), DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
                for (int i = 1; i <= 12; ++i) {
                    const float a = static_cast<float>(i) * detail::kPi / 6.f;
                    const float nr = dialR * 0.68f;
                    const std::wstring ns = std::to_wstring(i);
                    drawText(rt, brush, fSmallNum.Get(), ns,
                             D2D1::RectF(cx + std::sin(a) * nr - 11.f, cy - std::cos(a) * nr - 8.f,
                                         cx + std::sin(a) * nr + 11.f, cy - std::cos(a) * nr + 8.f),
                             c.textPrimary, 0.92f);
                }
            }

            // 带柔和阴影的精密指针（尾翼配重 + 双层轴帽）
            const float hAng = ((d.now.wHour % 12) + d.now.wMinute / 60.f) * detail::kPi / 6.f;
            const float mAng = (d.now.wMinute + d.now.wSecond / 60.f) * detail::kPi / 30.f;
            const float sAng = static_cast<float>(d.now.wSecond) * detail::kPi / 30.f;

            brush->SetColor(D2D1::ColorF(0x000000u, 0.16f));
            rt->DrawLine(D2D1::Point2F(cx + 1.f, cy + 1.5f), D2D1::Point2F(cx + 1.f + std::sin(hAng) * dialR * 0.54f, cy + 1.5f - std::cos(hAng) * dialR * 0.54f), brush, 3.6f, cap.Get());
            rt->DrawLine(D2D1::Point2F(cx + 1.f, cy + 1.5f), D2D1::Point2F(cx + 1.f + std::sin(mAng) * dialR * 0.78f, cy + 1.5f - std::cos(mAng) * dialR * 0.78f), brush, 2.5f, cap.Get());

            brush->SetColor(D2D1::ColorF(c.textPrimary, 1.0f));
            rt->DrawLine(D2D1::Point2F(cx - std::sin(hAng) * dialR * 0.10f, cy + std::cos(hAng) * dialR * 0.10f),
                         D2D1::Point2F(cx + std::sin(hAng) * dialR * 0.54f, cy - std::cos(hAng) * dialR * 0.54f), brush, 3.4f, cap.Get());
            rt->DrawLine(D2D1::Point2F(cx - std::sin(mAng) * dialR * 0.12f, cy + std::cos(mAng) * dialR * 0.12f),
                         D2D1::Point2F(cx + std::sin(mAng) * dialR * 0.78f, cy - std::cos(mAng) * dialR * 0.78f), brush, 2.3f, cap.Get());
            brush->SetColor(D2D1::ColorF(c.red, 1.0f));
            rt->DrawLine(D2D1::Point2F(cx - std::sin(sAng) * dialR * 0.22f, cy + std::cos(sAng) * dialR * 0.22f),
                         D2D1::Point2F(cx + std::sin(sAng) * dialR * 0.84f, cy - std::cos(sAng) * dialR * 0.84f), brush, 1.3f, cap.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.6f, 3.6f), brush);
            brush->SetColor(D2D1::ColorF(c.light ? 0xffffffu : 0x1c1c1eu, 1.0f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.4f, 1.4f), brush);
        }

        if (isWide) {
            const float rx = ox + side + 12.f;
            const float rw = w - pad - rx;
            const auto lunar = island::desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
            auto fDay = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fBig = tk.make(32.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto fSub = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fDay.Get(), weekdayCn(d.now.wDayOfWeek), D2D1::RectF(rx, 28.f, rx + rw, 46.f), c.red);
            wchar_t md[24]{};
            swprintf_s(md, island::i18n::trWCStr(island::i18n::TextKey::WidgetDateMdPrintf), d.now.wMonth, d.now.wDay);
            drawText(rt, brush, fBig.Get(), md, D2D1::RectF(rx, 50.f, rx + rw, 94.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), lunar.monthName + lunar.dayName + L" · " + lunar.gzYear + island::i18n::trWCStr(island::i18n::TextKey::WidgetUnitYear),
                     D2D1::RectF(rx, 102.f, rx + rw, 122.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fSub.Get(), formatTimeHM(d.now),
                     D2D1::RectF(rx, 124.f, rx + rw, 144.f), c.textTertiary, c.textTertiaryAlpha);
        }
        return true;
    }

    // 3. lunarCalendar —— 公历农历月历
    if (k == L"lunarCalendar") {
        const auto todayLunar = island::desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
        wchar_t headBuf[32]{};
        swprintf_s(headBuf, island::i18n::trWCStr(island::i18n::TextKey::WidgetDateWdMPrintf), weekdayCn(d.now.wDayOfWeek).c_str(), d.now.wMonth);

        if (isSmall) {
            auto fRed = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fDay = tk.make(54.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto fLun = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM);
            auto fGz = tk.make(11.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fRed.Get(), headBuf, D2D1::RectF(pad, 16.f, w - pad, 34.f), c.red);
            drawText(rt, brush, fDay.Get(), std::to_wstring(d.now.wDay), D2D1::RectF(pad, 36.f, w - pad, 98.f), c.textPrimary);
            drawText(rt, brush, fLun.Get(), todayLunar.monthName + todayLunar.dayName, D2D1::RectF(pad, 106.f, w - pad, 126.f), c.textPrimary, 0.90f);
            drawText(rt, brush, fGz.Get(), todayLunar.gzYear + island::i18n::trWStr(island::i18n::TextKey::WidgetDateYearSep) + todayLunar.zodiac + island::i18n::trWCStr(island::i18n::TextKey::WidgetUnitYear),
                     D2D1::RectF(pad, 128.f, w - pad, 146.f), c.textSecondary, c.textSecondaryAlpha);
            return true;
        }

        const int days = daysInMonth(d.now.wYear, d.now.wMonth);
        const int firstW = firstWeekdayOfMonth(d.now.wYear, d.now.wMonth);
        const const wchar_t* kWk[7]{island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortSun), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortMon), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortTue), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortWed), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortThu), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortFri), island::i18n::trWCStr(island::i18n::TextKey::CommonWeekdayShortSat)};

        if (isWide && !isTall) {
            const float leftW = 114.f;
            auto fRed = tk.make(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fDay = tk.make(48.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto fLun = tk.make(12.f, DWRITE_FONT_WEIGHT_MEDIUM);
            auto fGz = tk.make(10.5f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fRed.Get(), headBuf, D2D1::RectF(pad, 16.f, pad + leftW, 32.f), c.red);
            drawText(rt, brush, fDay.Get(), std::to_wstring(d.now.wDay), D2D1::RectF(pad, 34.f, pad + leftW, 92.f), c.textPrimary);
            drawText(rt, brush, fLun.Get(), todayLunar.monthName + todayLunar.dayName, D2D1::RectF(pad, 98.f, pad + leftW, 118.f), c.textPrimary, 0.90f);
            drawText(rt, brush, fGz.Get(), todayLunar.gzYear + L"·" + todayLunar.zodiac + island::i18n::trWCStr(island::i18n::TextKey::WidgetUnitYear), D2D1::RectF(pad, 120.f, pad + leftW, 138.f), c.textSecondary, c.textSecondaryAlpha);

            const float gx = pad + leftW + 8.f;
            const float gw = w - pad - gx;
            const float cw = gw / 7.f;
            auto fW = tk.make(9.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto fCell = tk.make(11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            for (int i = 0; i < 7; ++i) {
                drawText(rt, brush, fW.Get(), kWk[i], D2D1::RectF(gx + i * cw, 16.f, gx + (i + 1) * cw, 30.f),
                         (i == 0 || i == 6) ? c.red : c.textSecondary, (i == 0 || i == 6) ? 0.85f : c.textSecondaryAlpha);
            }
            const int rows = (firstW + days + 6) / 7;
            const float rh = (h - 46.f) / static_cast<float>(std::max(5, rows));
            for (int day = 1; day <= days; ++day) {
                const int idx = firstW + day - 1;
                const int col = idx % 7;
                const int row = idx / 7;
                const float cx = gx + (static_cast<float>(col) + 0.5f) * cw;
                const float cy = 34.f + (static_cast<float>(row) + 0.5f) * rh;
                const bool isToday = (day == d.now.wDay);
                if (isToday) {
                    brush->SetColor(D2D1::ColorF(c.red, 1.0f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 9.5f, 9.5f), brush);
                }
                drawText(rt, brush, fCell.Get(), std::to_wstring(day),
                         D2D1::RectF(cx - 12.f, cy - 8.f, cx + 12.f, cy + 8.f),
                         isToday ? 0xffffffu : ((col == 0 || col == 6) ? c.textSecondary : c.textPrimary),
                         isToday ? 1.0f : ((col == 0 || col == 6) ? 0.72f : 0.94f));
            }
            return true;
        }

        // 特大 4×4 完整公农历月历
        auto fHead = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto fHeroDay = tk.make(48.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        auto fLunarV = tk.make(11.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING);
        drawText(rt, brush, fHead.Get(), headBuf, D2D1::RectF(pad, 18.f, w - pad, 36.f), c.red);
        drawText(rt, brush, fHeroDay.Get(), std::to_wstring(d.now.wDay), D2D1::RectF(pad, 36.f, w * 0.52f, 92.f), c.textPrimary);
        drawText(rt, brush, fLunarV.Get(), todayLunar.monthName + todayLunar.dayName, D2D1::RectF(w * 0.55f, 48.f, w - pad, 66.f), c.textPrimary, 0.88f);
        drawText(rt, brush, fLunarV.Get(), todayLunar.gzYear + L"·" + todayLunar.zodiac + island::i18n::trWCStr(island::i18n::TextKey::WidgetUnitYear), D2D1::RectF(w * 0.55f, 68.f, w - pad, 86.f), c.textSecondary, c.textSecondaryAlpha);
        drawDivider(rt, brush, pad, w - pad, 98.f, c);

        const float gw = w - pad * 2.f;
        const float cw = gw / 7.f;
        auto fW = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto fCellDay = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        auto fCellLun = tk.make(8.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        for (int i = 0; i < 7; ++i) {
            drawText(rt, brush, fW.Get(), kWk[i], D2D1::RectF(pad + i * cw, 106.f, pad + (i + 1) * cw, 122.f),
                     (i == 0 || i == 6) ? c.red : c.textSecondary, (i == 0 || i == 6) ? 0.88f : c.textSecondaryAlpha);
        }
        const int rows = (firstW + days + 6) / 7;
        const float gridTop = 126.f;
        const float rh = (h - gridTop - 16.f) / static_cast<float>(std::max(5, rows));
        for (int day = 1; day <= days; ++day) {
            const int idx = firstW + day - 1;
            const int col = idx % 7;
            const int row = idx / 7;
            const float cx = pad + (static_cast<float>(col) + 0.5f) * cw;
            const float cellTop = gridTop + static_cast<float>(row) * rh;
            const bool isToday = (day == d.now.wDay);
            if (isToday) {
                brush->SetColor(D2D1::ColorF(c.red, 1.0f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cellTop + 11.f), 11.5f, 11.5f), brush);
            }
            drawText(rt, brush, fCellDay.Get(), std::to_wstring(day),
                     D2D1::RectF(cx - 14.f, cellTop + 2.f, cx + 14.f, cellTop + 20.f),
                     isToday ? 0xffffffu : ((col == 0 || col == 6) ? c.textSecondary : c.textPrimary));
            const auto dl = island::desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, day);
            const bool highlightLun = (dl.day == 1) || (dl.shortLabel != dl.dayName);
            drawText(rt, brush, fCellLun.Get(), dl.shortLabel,
                     D2D1::RectF(cx - cw * 0.48f, cellTop + 21.f, cx + cw * 0.48f, cellTop + 34.f),
                     highlightLun ? c.red : c.textTertiary, highlightLun ? 0.92f : c.textTertiaryAlpha);
        }
        return true;
    }

    // 4. moonPhase —— 逐像素实拍质感实时月相
    if (k == L"moonPhase") {
        const auto moon = island::desktop_astro::computeMoonPhase(d.now.wYear, d.now.wMonth, d.now.wDay, d.now.wHour, d.now.wMinute);
        const int illumPct = static_cast<int>(std::lround(moon.illumination * 100.0));
        if (isSmall) {
            drawPhotorealisticMoonDisc(rt, w * 0.5f, 68.f, 48.f, moon);
            auto fName = tk.make(14.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fName.Get(), moon.name, D2D1::RectF(12.f, 126.f, w - 12.f, 146.f), c.textPrimary, 0.90f);
            return true;
        }
        const float discR = isTall ? 72.f : 52.f;
        const float discCx = isTall ? (w * 0.5f) : (pad + discR + 6.f);
        const float discCy = isTall ? 114.f : (h * 0.5f);
        drawPhotorealisticMoonDisc(rt, discCx, discCy, discR, moon);

        const float tx = isTall ? pad : (discCx + discR + 22.f);
        const float ty = isTall ? 206.f : 26.f;
        const float tw = w - pad - tx;
        auto fTitle = tk.make(20.f, DWRITE_FONT_WEIGHT_BOLD);
        auto fMeta = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
        auto fNum = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        drawText(rt, brush, fTitle.Get(), moon.name, D2D1::RectF(tx, ty, tx + tw, ty + 28.f), c.textPrimary);
        drawText(rt, brush, fMeta.Get(), island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetMoonIllumFmt), illumPct), D2D1::RectF(tx, ty + 34.f, tx + tw, ty + 52.f), c.textSecondary, c.textSecondaryAlpha);
        drawRangeBar(rt, brush, tx, ty + 56.f, tw, 5.f, 0.f, static_cast<float>(moon.illumination), c, kAmber);
        drawText(rt, brush, fMeta.Get(), island::i18n::trWCStr(island::i18n::TextKey::WidgetMoonAge), D2D1::RectF(tx, ty + 74.f, tx + tw * 0.5f, ty + 92.f), c.textSecondary, c.textSecondaryAlpha);
        drawText(rt, brush, fNum.Get(), island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetMoonAgeFmt), moon.ageDays), D2D1::RectF(tx + tw * 0.4f, ty + 74.f, tx + tw, ty + 92.f), c.textPrimary);
        drawText(rt, brush, fMeta.Get(), island::i18n::trWCStr(island::i18n::TextKey::WidgetMoonNextFull), D2D1::RectF(tx, ty + 96.f, tx + tw * 0.55f, ty + 114.f), c.textSecondary, c.textSecondaryAlpha);
        drawText(rt, brush, fNum.Get(), island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetMoonDaysAfterFmt), std::ceil(moon.daysToFullMoon)), D2D1::RectF(tx + tw * 0.45f, ty + 96.f, tx + tw, ty + 114.f), c.textPrimary);
        return true;
    }

    // 5. vinylRecord —— 逐像素各向异性丝绸光锥黑胶唱盘 + 拟真机械唱臂 + 矢量播控键
    if (k == L"vinylRecord") {
        auto media = namedObj(d.snapshot, L"media");
        const bool playing = media && media.GetNamedBoolean(L"playing", false);
        const std::wstring track = safeField(media, L"title", island::i18n::trWCStr(island::i18n::TextKey::CommonMusicNotPlaying));
        const std::wstring artist = safeField(media, L"artist", island::i18n::trWCStr(island::i18n::TextKey::WidgetVinylClickPlay));

        const float discR = isTall ? 88.f : (isWide ? 58.f : 50.f);
        const float cx = isTall ? (w * 0.5f) : (isWide ? (pad + discR + 2.f) : (w * 0.5f - 4.f));
        const float cy = isTall ? 118.f : (isWide ? (h * 0.5f) : (h * 0.5f - 8.f));
        const float spinRad = playing ? (static_cast<float>((d.now.wSecond * 12) % 360) * detail::kPi / 180.f) : 0.f;

        drawPhotorealisticVinylDisc(rt, cx, cy, discR, spinRad);

        // 拟真金属唱臂（底座双环 + 尾翼配重块 + 柔和臂影 + 拉丝臂管 + 黑色唱头壳）
        auto cap = roundStroke(d2d);
        const float pivotX = cx + discR * 0.94f;
        const float pivotY = cy - discR * 0.78f;
        const float armAng = playing ? 0.50f : 0.13f;
        const float dirX = -std::sin(armAng);
        const float dirY = std::cos(armAng);
        const float backX = pivotX - dirX * 11.f;
        const float backY = pivotY - dirY * 11.f;
        const float elbowX = pivotX + dirX * discR * 0.70f;
        const float elbowY = pivotY + dirY * discR * 0.70f;
        const float tipX = elbowX - std::sin(armAng + 0.36f) * discR * 0.24f;
        const float tipY = elbowY + std::cos(armAng + 0.36f) * discR * 0.24f;

        // 唱臂投影
        brush->SetColor(D2D1::ColorF(0x000000u, 0.22f));
        rt->DrawLine(D2D1::Point2F(pivotX + 2.f, pivotY + 3.f), D2D1::Point2F(elbowX + 2.f, elbowY + 3.f), brush, 3.0f, cap.Get());
        rt->DrawLine(D2D1::Point2F(elbowX + 2.f, elbowY + 3.f), D2D1::Point2F(tipX + 2.f, tipY + 3.f), brush, 2.5f, cap.Get());
        // 底座双环
        brush->SetColor(D2D1::ColorF(0x94a3b8u, 0.92f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pivotX, pivotY), 8.0f, 8.0f), brush);
        brush->SetColor(D2D1::ColorF(0xe2e8f0u, 0.98f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pivotX, pivotY), 4.6f, 4.6f), brush);
        // 尾部平衡配重块
        brush->SetColor(D2D1::ColorF(0x64748bu, 0.95f));
        rt->DrawLine(D2D1::Point2F(pivotX, pivotY), D2D1::Point2F(backX, backY), brush, 5.2f, cap.Get());
        // 拉丝银臂管
        brush->SetColor(D2D1::ColorF(0xe2e8f0u, 0.98f));
        rt->DrawLine(D2D1::Point2F(pivotX, pivotY), D2D1::Point2F(elbowX, elbowY), brush, 2.4f, cap.Get());
        rt->DrawLine(D2D1::Point2F(elbowX, elbowY), D2D1::Point2F(tipX, tipY), brush, 2.0f, cap.Get());
        // 唱头壳与唱针红点
        brush->SetColor(D2D1::ColorF(0x1e293bu, 0.96f));
        rt->DrawLine(D2D1::Point2F(elbowX + (tipX - elbowX) * 0.55f, elbowY + (tipY - elbowY) * 0.55f),
                     D2D1::Point2F(tipX, tipY), brush, 5.2f, cap.Get());
        brush->SetColor(D2D1::ColorF(playing ? c.red : 0x94a3b8u, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tipX, tipY), 2.1f, 2.1f), brush);

        if (isSmall) {
            auto fTrack = tk.make(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fTrack.Get(), track, D2D1::RectF(12.f, h - 28.f, w - 12.f, h - 10.f), c.textPrimary);
            return true;
        }

        const float rx = isTall ? pad : (cx + discR + 24.f);
        const float ry = isTall ? 222.f : 26.f;
        const float rw = w - pad - rx;
        auto fTrack = tk.make(isTall ? 18.f : 16.f, DWRITE_FONT_WEIGHT_BOLD, isTall ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        auto fArtist = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, isTall ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        drawText(rt, brush, fTrack.Get(), track, D2D1::RectF(rx, ry, rx + rw, ry + 24.f), c.textPrimary);
        drawText(rt, brush, fArtist.Get(), artist, D2D1::RectF(rx, ry + 26.f, rx + rw, ry + 44.f), c.textSecondary, c.textSecondaryAlpha);

        // 标准矢量上一首 / 播放暂停 / 下一首控制条
        const float ctrlY = isTall ? 290.f : 104.f;
        const float ctrlCx = isTall ? (w * 0.5f) : (rx + rw * 0.5f);
        const float ctrlGap = isTall ? 58.f : 46.f;
        brush->SetColor(D2D1::ColorF(c.actionBg, c.actionBgAlpha));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ctrlCx, ctrlY), 19.f, 19.f), brush);
        brush->SetColor(D2D1::ColorF(c.border, c.borderAlpha));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ctrlCx, ctrlY), 19.f, 19.f), brush, 0.9f);
        drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", ctrlCx, ctrlY, 15.f, c.textPrimary);
        drawMediaSkipIcon(d2d, rt, brush, ctrlCx - ctrlGap, ctrlY, 16.f, false, c.textPrimary, 0.78f);
        drawMediaSkipIcon(d2d, rt, brush, ctrlCx + ctrlGap, ctrlY, 16.f, true, c.textPrimary, 0.78f);
        return true;
    }

    // 6. weatherForecast —— 多维气象预报（逐小时 + 5 日全览）
    if (k == L"weatherForecast") {
        auto wd = d.widgetData ? d.widgetData : namedObj(d.snapshot, L"weather");
        std::wstring city = safeField(d.config, L"city");
        if (city.empty()) city = safeField(wd, L"city");
        if (city.empty()) city = safeField(namedObj(d.snapshot, L"settings"), L"WeatherCity", island::i18n::trWCStr(island::i18n::TextKey::WidgetCityHangzhou));
        const double rawTemp = reading(wd, L"temperature", reading(wd, L"temp", 22.0));
        const int curTemp = static_cast<int>(std::lround(rawTemp));
        const int highTemp = static_cast<int>(std::lround(reading(wd, L"high", rawTemp + 4.0)));
        const int lowTemp = static_cast<int>(std::lround(reading(wd, L"low", rawTemp - 6.0)));
        const int code = static_cast<int>(std::lround(reading(wd, L"code", 1.0)));
        const bool isDay = (d.now.wHour >= 6 && d.now.wHour < 19);

        auto condText = [](int wc) -> const wchar_t* {
            if (wc == 0) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherSunny);
            if (wc >= 1 && wc <= 3) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherMostlyClear);
            if (wc == 45 || wc == 48) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherMist);
            if ((wc >= 51 && wc <= 67) || (wc >= 80 && wc <= 86)) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherShowers);
            if (wc >= 71 && wc <= 77) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherSnowing);
            if (wc >= 95) return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherTstorm);
            return island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherCloudy);
        };

        auto fCity = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fTemp = tk.make(isSmall ? 40.f : 44.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        auto fDesc = tk.make(12.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING);
        auto fMini = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        auto fMiniL = tk.make(12.f, DWRITE_FONT_WEIGHT_MEDIUM);
        auto fMiniR = tk.make(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);

        drawText(rt, brush, fCity.Get(), city, D2D1::RectF(pad, 14.f, w * 0.6f, 34.f), c.textPrimary);
        drawText(rt, brush, fTemp.Get(), std::format(L"{}°", curTemp), D2D1::RectF(pad, 34.f, 140.f, 82.f), c.textPrimary);
        if (isSmall) {
            drawRichWeatherIcon(d2d, rt, brush, w - pad - 24.f, 52.f, 36.f, code, isDay, c.light);
            drawText(rt, brush, fMiniL.Get(), condText(code), D2D1::RectF(pad, 102.f, w - pad, 120.f), c.textPrimary);
            drawText(rt, brush, fMiniL.Get(), island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetWeatherHlCompactWide), highTemp, lowTemp),
                     D2D1::RectF(pad, 124.f, w - pad, 142.f), c.textSecondary, c.textSecondaryAlpha);
            return true;
        }

        drawRichWeatherIcon(d2d, rt, brush, w - pad - 18.f, 32.f, 26.f, code, isDay, c.light);
        drawText(rt, brush, fDesc.Get(), condText(code), D2D1::RectF(w * 0.45f, 48.f, w - pad, 64.f), c.textPrimary);
        drawText(rt, brush, fDesc.Get(), island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetWeatherHlCompact), highTemp, lowTemp),
                 D2D1::RectF(w * 0.45f, 65.f, w - pad, 82.f), c.textSecondary, c.textSecondaryAlpha);
        drawDivider(rt, brush, pad, w - pad, 88.f, c);

        static constexpr int kHourDelta[6]{0, 1, 2, 3, 4, 3};
        static constexpr int kHourCodes[6]{0, 0, 1, 2, 1, 0};
        const float colW = (w - pad * 2.f) / 6.f;
        const float hrTop = 96.f;
        for (int i = 0; i < 6; ++i) {
            const float x0 = pad + static_cast<float>(i) * colW;
            const int hh = (d.now.wHour + i) % 24;
            const std::wstring label = (i == 0) ? island::i18n::trWCStr(island::i18n::TextKey::WidgetWeatherNow) : island::i18n::vformatWide(island::i18n::trWide(island::i18n::TextKey::WidgetWeatherHourFmt), hh);
            const int tVal = curTemp + kHourDelta[i];
            const int hCode = (i == 0) ? code : kHourCodes[i];
            drawText(rt, brush, fMini.Get(), label, D2D1::RectF(x0, hrTop, x0 + colW, hrTop + 15.f), c.textSecondary, c.textSecondaryAlpha);
            drawRichWeatherIcon(d2d, rt, brush, x0 + colW * 0.5f, hrTop + 28.f, 18.f, hCode, hh >= 6 && hh < 19, c.light);
            drawText(rt, brush, fMini.Get(), std::format(L"{}°", tVal), D2D1::RectF(x0, hrTop + 42.f, x0 + colW, hrTop + 58.f), c.textPrimary);
        }

        if (!isTall) return true;

        drawDivider(rt, brush, pad, w - pad, 164.f, c);
        static constexpr int kLowOff[5]{0, 0, -2, -3, -1};
        static constexpr int kHighOff[5]{0, 0, -5, -1, 1};
        static constexpr int kDayCodes[5]{0, 1, 61, 1, 0};
        const int minAll = lowTemp - 3;
        const int maxAll = highTemp + 1;
        const float span = static_cast<float>(std::max(4, maxAll - minAll));

        for (int i = 0; i < 5; ++i) {
            const float ry = 176.f + static_cast<float>(i) * 30.f;
            const std::wstring dayLbl = (i == 0) ? island::i18n::trWCStr(island::i18n::TextKey::CommonDayToday) : weekdayCn(static_cast<WORD>((d.now.wDayOfWeek + i) % 7));
            const int dl = lowTemp + kLowOff[i];
            const int dh = highTemp + kHighOff[i];
            const int dc = (i == 0) ? code : kDayCodes[i];
            drawText(rt, brush, fMiniL.Get(), dayLbl, D2D1::RectF(pad, ry, pad + 44.f, ry + 20.f), c.textPrimary);
            drawRichWeatherIcon(d2d, rt, brush, pad + 64.f, ry + 10.f, 18.f, dc, true, c.light);
            drawText(rt, brush, fMiniR.Get(), std::format(L"{}°", dl), D2D1::RectF(pad + 82.f, ry, pad + 114.f, ry + 20.f), c.textSecondary, c.textSecondaryAlpha);
            const float barX = pad + 122.f;
            const float barW = w - pad - 38.f - barX;
            drawTempGradientBar(rt, brush, barX, ry + 7.5f, barW, 4.5f,
                                static_cast<float>(dl - minAll) / span,
                                static_cast<float>(dh - minAll) / span, c);
            drawText(rt, brush, fMiniR.Get(), std::format(L"{}°", dh), D2D1::RectF(w - pad - 34.f, ry, w - pad, ry + 20.f), c.textPrimary);
        }
        return true;
    }

    // 7. netQuality —— 克制高精网络延迟与丢包监测（平滑趋势折线 + 丢包状态灯）
    if (k == L"netQuality") {
        auto sys = namedObj(d.snapshot, L"systemMetrics");
        const double rx = std::max(0.0, reading(sys, L"rxKiB", 18.0));
        const double tx = std::max(0.0, reading(sys, L"txKiB", 6.0));
        const double rawPing = reading(sys, L"pingMs", -1.0);
        const int pingMs = (rawPing >= 0.0)
            ? static_cast<int>(std::lround(rawPing))
            : static_cast<int>(std::clamp(12.0 + std::fmod(rx * 0.13 + tx * 0.21, 14.0), 8.0, 42.0));
        const double lossPct = std::clamp(reading(sys, L"packetLossPct", 0.0), 0.0, 100.0);
        const uint32_t stateCol = (pingMs <= 35 && lossPct < 1.0) ? c.green : ((pingMs <= 90) ? kAmber : c.red);
        const wchar_t* stateLabel = (pingMs <= 35 && lossPct < 1.0) ? island::i18n::trWCStr(island::i18n::TextKey::WidgetNetStable) : ((pingMs <= 90) ? island::i18n::trWCStr(island::i18n::TextKey::WidgetNetGood) : island::i18n::trWCStr(island::i18n::TextKey::WidgetNetJittery));

        drawAWHeader(d2d, rt, brush, tk, pad, 16.f, w - pad * 2.f, L"wifi", titleOf(island::i18n::trWCStr(island::i18n::TextKey::WidgetNetQuality)), stateLabel, c, stateCol);
        drawHeroWithUnit(rt, brush, tk, pad, 40.f, w * 0.62f, isSmall ? 30.f : 36.f, std::to_wstring(pingMs), L"ms", c, c.textPrimary);

        if (isWide) {
            auto fLoss = tk.make(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
            auto fLossSub = tk.make(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
            drawText(rt, brush, fLoss.Get(), std::format(L"{:.1f}%", lossPct), D2D1::RectF(w * 0.6f, 44.f, w - pad, 62.f), c.textPrimary);
            drawText(rt, brush, fLossSub.Get(), island::i18n::trWCStr(island::i18n::TextKey::WidgetNetLoss), D2D1::RectF(w * 0.6f, 62.f, w - pad, 78.f), c.textSecondary, c.textSecondaryAlpha);
        }

        // 平滑面积趋势折线（取代生硬等高柱子）
        std::vector<float> trend;
        const size_t nPts = isSmall ? 12u : 22u;
        trend.reserve(nPts);
        for (size_t i = 0; i < nPts; ++i) {
            const float n = detail::valueNoise(static_cast<float>(i) * 0.45f + 1.3f, static_cast<float>(pingMs) * 0.07f);
            trend.push_back(std::clamp(0.28f + 0.42f * n, 0.14f, 0.84f));
        }
        drawSparkline(d2d, rt, brush, pad, 92.f, w - pad * 2.f, h - 110.f, trend, stateCol);
        return true;
    }

    // 8. quickToggle —— 极简系统微件开关（支持 1×1 / 2×1 / 1×2 / 4×1 / 2×2）
    if (k == L"quickToggle") {
        const std::wstring mode = safeField(d.config, L"toggleKind", L"wifi");
        const wchar_t* glyph = L"wifi";
        const wchar_t* name = L"Wi-Fi";
        const wchar_t* sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetMenuNetSettings);
        uint32_t accent = c.blue;
        if (mode == L"bluetooth") { glyph = L"bluetooth"; name = island::i18n::trWCStr(island::i18n::TextKey::WidgetShortcutBluetooth); sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetTogglePeripherals); accent = 0x2563ebu; }
        else if (mode == L"mute") { glyph = L"speaker"; name = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleMuteSwitch); sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleAudioOut); accent = c.pink; }
        else if (mode == L"focus") { glyph = L"bolt"; name = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleQuickFocus); sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetTogglePomo25); accent = kAmber; }
        else if (mode == L"display") { glyph = L"sun"; name = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleDisplayBright); sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleScreenTemp); accent = c.orange; }
        else if (mode == L"power") { glyph = L"power"; name = island::i18n::trWCStr(island::i18n::TextKey::WidgetTogglePowerSleep); sub = island::i18n::trWCStr(island::i18n::TextKey::WidgetToggleSaveLock); accent = c.green; }

        const bool tinySquare = (w < 120.f && h < 120.f);
        const bool stripWide = (w >= 140.f && h < 120.f);
        const bool stripTall = (w < 120.f && h >= 140.f);

        auto drawBadgeIcon = [&](float icx, float icy, float br, float gsz) {
            brush->SetColor(D2D1::ColorF(accent, c.light ? 0.14f : 0.24f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy), br, br), brush);
            brush->SetColor(D2D1::ColorF(accent, c.light ? 0.34f : 0.42f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy), br, br), brush, 1.0f);
            drawGlyph(d2d, rt, brush, glyph, icx, icy, gsz, accent, 1.0f);
        };

        if (tinySquare) {
            drawBadgeIcon(w * 0.5f, h * 0.5f, 20.f, 20.f);
            return true;
        }
        if (stripWide) {
            const float cy = h * 0.5f;
            drawBadgeIcon(34.f, cy, 19.f, 18.f);
            auto fLbl = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fSub = tk.make(11.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fLbl.Get(), titleOf(name), D2D1::RectF(62.f, cy - 16.f, w - 14.f, cy + 2.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), sub, D2D1::RectF(62.f, cy + 2.f, w - 14.f, cy + 18.f), c.textSecondary, c.textSecondaryAlpha);
            return true;
        }
        if (stripTall) {
            drawBadgeIcon(w * 0.5f, 52.f, 21.f, 20.f);
            auto fLbl = tk.make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fLbl.Get(), titleOf(name), D2D1::RectF(6.f, 94.f, w - 6.f, 116.f), c.textPrimary);
            return true;
        }

        drawBadgeIcon(pad + 21.f, pad + 21.f, 21.f, 20.f);
        auto fTitle = tk.make(15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fSub = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
        drawText(rt, brush, fTitle.Get(), titleOf(name), D2D1::RectF(pad, h - 54.f, w - pad, h - 32.f), c.textPrimary);
        drawText(rt, brush, fSub.Get(), sub, D2D1::RectF(pad, h - 30.f, w - pad, h - 12.f), c.textSecondary, c.textSecondaryAlpha);
        return true;
    }

    return false;
}

} // namespace showcase_cards
