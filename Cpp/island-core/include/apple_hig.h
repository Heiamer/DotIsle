#pragma once
// Apple HIG Dynamic Island / Live Activities 设计令牌、几何规范与弹性弹簧参数（零 Win32 依赖，可跨平台单测）
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace island::apple_hig {

// ---- 1. 纯黑 OLED 胶囊表面与极细内描边 ----
inline constexpr uint32_t kOledSurfaceRgb = 0x000000u;
inline constexpr float kOledSurfaceAlpha = 1.0f;

inline constexpr uint32_t kInnerStrokeRgb = 0xFFFFFFu;
inline constexpr float kInnerStrokeAlpha = 0.12f; // 位于 0.10–0.14 区间，明暗壁纸下均具清晰边界
inline constexpr float kInnerStrokeMinAlpha = 0.10f;
inline constexpr float kInnerStrokeMaxAlpha = 0.14f;
inline constexpr float kInnerStrokeWidthDip = 1.0f; // 1.0 / scale（在 200% DPI 下为 0.5px，100% 下为 1.0px）

// ---- 2. 连续超椭圆圆角规范（Compact 全圆角胶囊 / Expanded 40–44px 大卡）----
inline constexpr float kCompactHeightDip = 42.0f;
inline constexpr float kCompactCapsuleRadiusDip = 21.0f;
inline constexpr float kExpandedRadiusMinDip = 40.0f;
inline constexpr float kExpandedRadiusMaxDip = 44.0f;
inline constexpr float kExpandedCornerRadiusDip = 42.0f; // 标准 40–44px 连续超椭圆大卡圆角
inline constexpr float kSatelliteRadiusDip = 21.0f;
inline constexpr float kSatelliteGapDip = 8.0f;

// ---- 3. Apple 系统语义色与次要胶囊色 ----
inline constexpr uint32_t kSystemBlue = 0x0A84FFu;   // 主要强调 / 跳转终端或 IDE / 立即入会
inline constexpr uint32_t kSystemGreen = 0x30D158u;  // 批准 / 在线 / 标记已读
inline constexpr uint32_t kSystemRed = 0xFF453Au;    // 拒绝 / 静音警告 / 紧急告警
inline constexpr uint32_t kSystemOrange = 0xFF9F0Au; // 待审批提示 / 会前倒计时
inline constexpr uint32_t kSystemIndigo = 0x5E5CE6u; // AI 额度 / 扩展强调

inline constexpr uint32_t kSecondaryCapsuleBg = 0x1C1C1Eu;        // Apple 次要胶囊常规底色
inline constexpr uint32_t kSecondaryCapsuleHoverBg = 0x2C2C2Eu;   // Apple 次要胶囊悬停底色
inline constexpr uint32_t kSecondaryCapsulePressedBg = 0x3A3A3Cu; // Apple 次要胶囊按下底色
inline constexpr uint32_t kRowSurfaceBg = 0x1C1C1Eu;              // 展开卡行底色
inline constexpr uint32_t kRowSurfaceHoverBg = 0x2C2C2Eu;         // 展开卡行悬停底色

inline constexpr uint32_t kTextPrimary = 0xFFFFFFu;
inline constexpr uint32_t kTextSecondary = 0xEBEBF5u;
inline constexpr float kTextSecondaryAlpha = 0.68f;
inline constexpr float kDividerAlpha = 0.12f;

// ---- 4. 弹性展开弹簧（Apple HIG Live Activities: response ≈ 0.42s, damping ≈ 0.82）----
inline constexpr double kExpandResponseSec = 0.42;
inline constexpr double kExpandDamping = 0.82;
inline constexpr double kExpandOmega = (2.0 * std::numbers::pi_v<double>) / kExpandResponseSec; // ≈ 14.959965 rad/s
inline constexpr double kExpandStiffness = kExpandOmega * kExpandOmega;                         // ≈ 223.8005
inline constexpr double kExpandDurationMs = 420.0;

// ---- 5. 几何与对比度纯函数 ----
[[nodiscard]] inline constexpr float compactRadiusForHeight(float heightDip) noexcept {
    return heightDip > 0.0f ? heightDip * 0.5f : 0.0f;
}

[[nodiscard]] inline constexpr float expandedRadiusForHeight(float heightDip,
                                                             float preferredDip = kExpandedCornerRadiusDip) noexcept {
    if (heightDip <= 0.0f) return 0.0f;
    const float clampedPref = std::clamp(preferredDip, kExpandedRadiusMinDip, kExpandedRadiusMaxDip);
    return std::min(clampedPref, heightDip * 0.5f);
}

[[nodiscard]] inline constexpr float innerStrokeWidthForScale(float dpiScale) noexcept {
    const float s = dpiScale > 0.5f ? dpiScale : 1.0f;
    return std::clamp(1.0f / s, 0.5f, 1.0f);
}

// 计算 Apple 胶囊按钮上的最佳高对比度文字颜色（深色按钮配纯白字，高亮绿/橙配纯黑字）
[[nodiscard]] inline uint32_t buttonLabelColor(uint32_t bgRgb) noexcept {
    const float r = static_cast<float>((bgRgb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((bgRgb >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>(bgRgb & 0xFFu) / 255.0f;
    const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    return luma > 0.56f ? 0x000000u : 0xFFFFFFu;
}

// 常驻模式 Apple OLED 长条配色（彻底移除 M3E 色调块）
struct PersistentOledPalette {
    uint32_t outerBgRgb = kOledSurfaceRgb;
    float outerBgAlpha = kOledSurfaceAlpha;
    uint32_t borderRgb = kInnerStrokeRgb;
    float borderAlpha = kInnerStrokeAlpha;
    uint32_t hoverRgb = kSecondaryCapsuleHoverBg;
    float hoverAlpha = 0.85f;
    uint32_t dividerRgb = kInnerStrokeRgb;
    float dividerAlpha = kDividerAlpha;
    uint32_t textPrimaryRgb = kTextPrimary;
    uint32_t textSecondaryRgb = kTextSecondary;
    float textSecondaryAlpha = kTextSecondaryAlpha;
    uint32_t quickBtnIdleRgb = kSecondaryCapsuleBg;
    uint32_t quickBtnHoverRgb = kSecondaryCapsuleHoverBg;
    uint32_t accentBlueRgb = kSystemBlue;
    uint32_t accentGreenRgb = kSystemGreen;
    uint32_t accentRedRgb = kSystemRed;
    uint32_t accentOrangeRgb = kSystemOrange;
};

[[nodiscard]] inline constexpr PersistentOledPalette persistentOledPalette() noexcept {
    return PersistentOledPalette{};
}

} // namespace island::apple_hig
