#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifdef _WIN32
#include <d2d1_1.h>
#endif

namespace island {

/// 灵动岛原生多模材质着色器常量缓冲（严格 80 字节、16 字节对齐，独立于锁定着色器）
/// shaderMode 约定（存储于 dispersion 字段）：
///   0.0f = 凝光视效完整渲染（高斯模糊背景 -> Luminosity + Overlay 双层混色 -> 柔雾内晕 -> 非对称双弧轮廓高光）
///   1.0f = 原生云母材质（桌面壁纸大半径平滑模糊 -> 饱和度提纯 -> Dark Mica Luminosity + Tint -> Fluent 1px 微光边）
///   2.0f = 凝光视效前景光学层（叠于实时 WUC 凝光背板或透明预览之上：可选柔光染色 + 凝光内晕 + 非对称双弧高光边 + 防色带颗粒）
///   3.0f = 莫奈毛玻璃（移植自桌面小组件 MonetFrost：大半径柔雾磨砂 + 实时莫奈色域深面纱 + 135° 柔和微光边 + 纯白高可读保障）
struct IslandLiquidGlassParams {
    float left = 0.f;
    float top = 0.f;
    float width = 220.f;
    float height = 42.f;

    float radius = 21.f;
    float scale = 1.f;
    float rimWidth = 3.5f;             // 凝光轮廓高光带宽（DIP）或云母边宽
    float refractionThickness = 0.12f; // 凝光柔雾内晕强度（innerGlowAlpha）

    float ior = 0.80f;                 // 凝光轮廓主高光强度（edgeAlpha）或云母亮度混合权重
    float slopeFactor = 0.24f;         // 保亮度主题染色强度（themeTintAlpha）
    float saturation = 1.42f;          // 背景饱和度补偿
    float dispersion = 0.f;            // 着色模式：0=完整凝光, 1=原生云母, 2=凝光前景光学层

    float tintR = 0.125f;              // 主题染色 / 云母基底 R
    float tintG = 0.133f;              // 主题染色 / 云母基底 G
    float tintB = 0.156f;              // 主题染色 / 云母基底 B
    float veilCenterAlpha = 0.46f;     // 云母基底浓度 / 前景凝光补底透明度

    float veilEdgeAlpha = 0.12f;       // 亮背景自适应压暗补偿
    float specularBoost = 0.90f;       // 顶部天光/凝光高光系数
    float shadowStrength = 0.12f;      // 柔雾内晕强度
    float hairAlpha = 0.80f;           // 轮廓高光主透明度
};

static_assert(sizeof(IslandLiquidGlassParams) == 80, "IslandLiquidGlassParams must be 16-byte aligned (80 bytes)");

/// 构造「凝光视效」完整/前景光学层参数（跨平台纯函数）
inline IslandLiquidGlassParams makeLuminousGlassParams(
    float rectLeft,
    float rectTop,
    float rectWidth,
    float rectHeight,
    float cornerRadius,
    float dpiScale,
    bool isExpanded,
    bool overlayOnly,
    bool wucAlreadyBlended,
    unsigned accentRgb,
    bool useMonet) noexcept {
    IslandLiquidGlassParams p{};
    p.left = rectLeft;
    p.top = rectTop;
    p.width = std::max(2.f, rectWidth);
    p.height = std::max(2.f, rectHeight);
    const float minSide = std::min(p.width, p.height);
    p.radius = std::clamp(cornerRadius, 0.f, minSide * 0.5f);
    p.scale = std::clamp(dpiScale, 0.5f, 4.f);

    // 使用连续高度插值（46dp -> 128dp）替代离散 isExpanded 布尔阶跃，消除展开/收起跨越 100dp 时的亮度突变
    const float expMix = std::clamp((p.height - 46.f) / 82.f, 0.f, 1.f);
    p.rimWidth = std::lerp(2.5f, 3.2f, expMix);
    p.refractionThickness = std::lerp(0.075f, 0.088f, expMix);
    p.ior = std::lerp(0.42f, 0.48f, expMix);
    // 底部莫奈取色凝光彩晕强度
    p.slopeFactor = useMonet ? 0.38f : 0.30f;
    p.saturation = 1.20f;
    p.dispersion = overlayOnly ? 2.0f : 0.0f;

    // 传入实时莫奈取色（accentRgb）；若无有效强调色则使用温润霞紫默认莫奈色
    const unsigned effectiveAccent = (accentRgb != 0u) ? accentRgb : 0xB894D8u;
    const float ar = static_cast<float>((effectiveAccent >> 16) & 0xffu) / 255.f;
    const float ag = static_cast<float>((effectiveAccent >> 8) & 0xffu) / 255.f;
    const float ab = static_cast<float>(effectiveAccent & 0xffu) / 255.f;
    p.tintR = ar;
    p.tintG = ag;
    p.tintB = ab;

    // 单级 DWM 12px 实时模糊背板之上，前景按逆向真值曲线由顶 0.92 丝滑过渡至底 0.62（展开态）/ 0.86->0.70（胶囊态）：
    // 白底上顶 RGB(~24) -> 中 RGB(~60) -> 底 RGB(~96)（零白灰断层、对比度 5.2~15.8:1），彩底 100% 保留原生彩度与鲜活透光
    (void)isExpanded;
    if (overlayOnly) {
        p.veilCenterAlpha = wucAlreadyBlended
            ? std::lerp(0.72f, 0.84f, expMix)
            : std::lerp(0.86f, 0.92f, expMix);
        p.veilEdgeAlpha = 0.0f;
    } else {
        p.veilCenterAlpha = std::lerp(0.74f, 0.82f, expMix);
        p.veilEdgeAlpha = 0.10f;
    }
    p.specularBoost = std::lerp(0.92f, 1.00f, expMix);
    p.shadowStrength = std::lerp(0.075f, 0.088f, expMix);
    p.hairAlpha = std::lerp(0.42f, 0.48f, expMix);
    return p;
}

/// 构造「云母材质（Windows 11 Dark Mica）」参数（直采大半径奶油模糊桌面壁纸，温润显色绝不死黑）
inline IslandLiquidGlassParams makeMicaParams(
    float rectLeft,
    float rectTop,
    float rectWidth,
    float rectHeight,
    float cornerRadius,
    float dpiScale,
    bool isExpanded,
    unsigned accentRgb,
    bool useMonet) noexcept {
    IslandLiquidGlassParams p{};
    p.left = rectLeft;
    p.top = rectTop;
    p.width = std::max(2.f, rectWidth);
    p.height = std::max(2.f, rectHeight);
    const float minSide = std::min(p.width, p.height);
    p.radius = std::clamp(cornerRadius, 0.f, minSide * 0.5f);
    p.scale = std::clamp(dpiScale, 0.5f, 4.f);

    p.rimWidth = 1.20f;
    p.refractionThickness = 0.0f;
    p.ior = 0.88f;                           // Dark Mica 温和 Luminosity 亮度归一权重
    p.slopeFactor = useMonet ? 0.08f : 0.0f; // 保持壁纸主导色温
    p.saturation = 1.48f;                    // 充分提纯桌面壁纸色彩，还原 Win11 云母温润彩晕
    p.dispersion = 1.0f;                     // 模式 1：原生云母

    // Win11 Dark Mica 标准温润灰炭基底 #202228（避免压成死黑）
    float baseR = 0.125f, baseG = 0.133f, baseB = 0.156f;
    if (useMonet) {
        const float ar = static_cast<float>((accentRgb >> 16) & 0xffu) / 255.f;
        const float ag = static_cast<float>((accentRgb >> 8) & 0xffu) / 255.f;
        const float ab = static_cast<float>(accentRgb & 0xffu) / 255.f;
        baseR = std::clamp(baseR * 0.92f + ar * 0.22f * 0.08f, 0.10f, 0.24f);
        baseG = std::clamp(baseG * 0.92f + ag * 0.22f * 0.08f, 0.10f, 0.24f);
        baseB = std::clamp(baseB * 0.92f + ab * 0.24f * 0.08f, 0.12f, 0.26f);
    }
    p.tintR = baseR;
    p.tintG = baseG;
    p.tintB = baseB;

    // 44%~48% 温润基底 + 52%~56% 亮度归一化的壁纸彩晕，一眼与纯黑曜黑哑光拉开高级质感差距
    p.veilCenterAlpha = isExpanded ? 0.44f : 0.48f;
    p.veilEdgeAlpha = 0.14f;
    p.specularBoost = isExpanded ? 0.85f : 0.72f;
    p.shadowStrength = 0.04f;
    p.hairAlpha = isExpanded ? 0.16f : 0.14f;
    return p;
}

/// 构造「莫奈毛玻璃（MonetGlass）」参数（完整移植自桌面小组件 MonetFrost 算法，并保障纯白背景文字高可见度）
inline IslandLiquidGlassParams makeMonetGlassParams(
    float rectLeft,
    float rectTop,
    float rectWidth,
    float rectHeight,
    float cornerRadius,
    float dpiScale,
    bool isExpanded,
    bool overlayOnly,
    unsigned accentRgb) noexcept {
    IslandLiquidGlassParams p{};
    p.left = rectLeft;
    p.top = rectTop;
    p.width = std::max(2.f, rectWidth);
    p.height = std::max(2.f, rectHeight);
    const float minSide = std::min(p.width, p.height);
    p.radius = std::clamp(cornerRadius, 0.f, minSide * 0.5f);
    p.scale = std::clamp(dpiScale, 0.5f, 4.f);

    p.rimWidth = 2.0f;
    p.refractionThickness = 0.0f;
    p.ior = overlayOnly ? 1.0f : 0.0f; // 1.0=叠于 WUC 24px 实时模糊背板；0.0=离线单遍预览
    p.slopeFactor = 1.0f;
    p.saturation = 1.16f;
    p.dispersion = 3.0f;               // 模式 3：灵动岛莫奈毛玻璃

    // 若当前无有效封面/系统莫奈强调色，自动回落到小组件同款莫奈柔雾蓝灰 #636B88
    const unsigned effectiveAccent = (accentRgb != 0u) ? accentRgb : 0x636B88u;
    p.tintR = static_cast<float>((effectiveAccent >> 16) & 0xffu) / 255.f;
    p.tintG = static_cast<float>((effectiveAccent >> 8) & 0xffu) / 255.f;
    p.tintB = static_cast<float>(effectiveAccent & 0xffu) / 255.f;

    // 复刻桌面小组件 MonetFrost 面纱浓度（基础 0.62 + 浅背景可读性补偿），
    // 确保叠在纯白网页上主标题对比度 >= 7:1、次级歌词 >= 4.5:1，同时保留柔润莫奈色相与背后磨砂动态穿透
    p.veilCenterAlpha = overlayOnly
        ? (isExpanded ? 0.68f : 0.70f)
        : (isExpanded ? 0.74f : 0.76f);
    p.veilEdgeAlpha = 0.14f;
    p.specularBoost = 1.0f;
    p.shadowStrength = 0.035f;
    p.hairAlpha = isExpanded ? 0.22f : 0.20f;
    return p;
}

/// 兼容旧调用签名的快捷入口（refractiveLiquid=true -> 凝光视效；false -> 云母材质）
inline IslandLiquidGlassParams makeIslandLiquidGlassParams(
    float rectLeft,
    float rectTop,
    float rectWidth,
    float rectHeight,
    float cornerRadius,
    float dpiScale,
    bool isExpanded,
    bool hasLiveHostBackdrop,
    unsigned accentRgb,
    bool useMonet,
    bool refractiveLiquid = false) noexcept {
    if (refractiveLiquid) {
        return makeLuminousGlassParams(
            rectLeft, rectTop, rectWidth, rectHeight, cornerRadius, dpiScale,
            isExpanded, hasLiveHostBackdrop, false, accentRgb, useMonet);
    }
    return makeMicaParams(
        rectLeft, rectTop, rectWidth, rectHeight, cornerRadius, dpiScale,
        isExpanded, accentRgb, useMonet);
}

#ifdef _WIN32
void createIslandLiquidGlass(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect);
#endif

} // namespace island
