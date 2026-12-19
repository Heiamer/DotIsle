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

// ---- 2. 连续超椭圆圆角、同心圆角与一致外边距（Compact 全圆角胶囊 / Expanded 40–44px 大卡）----
inline constexpr float kCompactHeightDip = 42.0f;
inline constexpr float kCompactCapsuleRadiusDip = 21.0f;
inline constexpr float kExpandedRadiusMinDip = 40.0f;
inline constexpr float kExpandedRadiusMaxDip = 44.0f;
inline constexpr float kExpandedCornerRadiusDip = 42.0f; // 标准 40–44px 连续超椭圆大卡圆角
inline constexpr float kExpandedPaddingDip = 18.0f;      // 一致外边距，内容严禁顶到胶囊边缘
inline constexpr float kMinConcentricInnerRadiusDip = 8.0f;
inline constexpr float kExpandedMinHeightDip = 104.0f;
inline constexpr float kExpandedDefaultHeightDip = 168.0f;
inline constexpr float kExpandedMaxHeightDip = 188.0f;
inline constexpr float kCompactNarrowHideTrailingDip = 176.0f;
inline constexpr float kSatelliteRadiusDip = 21.0f;
inline constexpr float kSatelliteGapDip = 8.0f;
inline constexpr unsigned kMaxExpandedCoreButtons = 2u;

// ---- 3. Apple 系统语义色、IM 品牌色与活动主色 Key Line ----
inline constexpr uint32_t kSystemBlue = 0x0A84FFu;   // 主要强调 / 跳转终端或 IDE / 立即入会
inline constexpr uint32_t kSystemGreen = 0x30D158u;  // 批准 / 在线 / 标记已读
inline constexpr uint32_t kSystemRed = 0xFF453Au;    // 拒绝 / 静音警告 / 紧急告警
inline constexpr uint32_t kSystemOrange = 0xFF9F0Au; // 待审批提示 / 会前倒计时
inline constexpr uint32_t kSystemIndigo = 0x5E5CE6u; // AI 额度 / 扩展强调

// IM 6 源品牌色（用于 Key Line 与来源标识）
inline constexpr uint32_t kImWechatRgb = 0x07C160u;
inline constexpr uint32_t kImQqRgb = 0x12B7F5u;
inline constexpr uint32_t kImDiscordRgb = 0x5865F2u;
inline constexpr uint32_t kImTelegramRgb = 0x2AABEEu;
inline constexpr uint32_t kImDingtalkRgb = 0x0089FFu;
inline constexpr uint32_t kImFeishuRgb = 0x00D6B9u;

// Key Line（深色模式下按当前活动主色绘制的精致轮廓描边，透明度 0.22–0.35）
inline constexpr float kKeyLineMinAlpha = 0.22f;
inline constexpr float kKeyLineMaxAlpha = 0.35f;
inline constexpr float kKeyLineDefaultAlpha = 0.28f;
inline constexpr float kKeyLineUrgentAlpha = 0.34f;

inline constexpr uint32_t kSecondaryCapsuleBg = 0x1C1C1Eu;        // Apple 次要胶囊常规底色
inline constexpr uint32_t kSecondaryCapsuleHoverBg = 0x2C2C2Eu;   // Apple 次要胶囊悬停底色
inline constexpr uint32_t kSecondaryCapsulePressedBg = 0x3A3A3Cu; // Apple 次要胶囊按下底色
inline constexpr uint32_t kRowSurfaceBg = 0x1C1C1Eu;              // 展开卡内嵌容器底色
inline constexpr uint32_t kRowSurfaceHoverBg = 0x2C2C2Eu;         // 展开卡内嵌容器悬停底色

inline constexpr uint32_t kTextPrimary = 0xFFFFFFu;
inline constexpr uint32_t kTextSecondary = 0xEBEBF5u;
inline constexpr float kTextSecondaryAlpha = 0.68f;
inline constexpr float kDividerAlpha = 0.12f;

// 大号 Medium+ 字阶常量（减少小字，保障一眼可读）
inline constexpr float kCompactTitleFontDip = 13.5f;
inline constexpr float kCompactValueFontDip = 14.5f;
inline constexpr float kExpandedTitleFontDip = 16.0f;
inline constexpr float kExpandedBodyFontDip = 13.0f;
inline constexpr float kExpandedSecondaryFontDip = 11.5f;
inline constexpr float kExpandedButtonFontDip = 13.5f;

// ---- 4. 弹性展开弹簧与动效 2 秒上限（Apple HIG live-activities.md）----
inline constexpr double kExpandResponseSec = 0.42;
inline constexpr double kExpandDamping = 0.82;
inline constexpr double kExpandOmega = (2.0 * std::numbers::pi_v<double>) / kExpandResponseSec; // ≈ 14.959965 rad/s
inline constexpr double kExpandStiffness = kExpandOmega * kExpandOmega;                         // ≈ 223.8005
inline constexpr double kExpandDurationMs = 420.0;
inline constexpr double kMaxAnimationDurationSec = 2.0;
inline constexpr double kMaxAnimationDurationMs = 2000.0;

[[nodiscard]] inline constexpr double clampAnimationDurationMs(double durationMs) noexcept {
    return std::clamp(durationMs, 150.0, kMaxAnimationDurationMs);
}

// ---- 5. 几何、同心圆角、自适应高度、Key Line 与对比度纯函数 ----
[[nodiscard]] inline constexpr float compactRadiusForHeight(float heightDip) noexcept {
    return heightDip > 0.0f ? heightDip * 0.5f : 0.0f;
}

[[nodiscard]] inline constexpr float expandedRadiusForHeight(float heightDip,
                                                             float preferredDip = kExpandedCornerRadiusDip) noexcept {
    if (heightDip <= 0.0f) return 0.0f;
    const float clampedPref = std::clamp(preferredDip, kExpandedRadiusMinDip, kExpandedRadiusMaxDip);
    return std::min(clampedPref, heightDip * 0.5f);
}

// 同心圆角公式：innerRadius = max(8, outerRadius - padding)
[[nodiscard]] inline constexpr float concentricInnerRadius(float outerRadiusDip,
                                                           float paddingDip = kExpandedPaddingDip) noexcept {
    return std::max(kMinConcentricInnerRadiusDip, outerRadiusDip - std::max(0.0f, paddingDip));
}

[[nodiscard]] inline constexpr float concentricSubRadius(float outerRadiusDip, float insetDip,
                                                         float elementHeightDip) noexcept {
    const float raw = concentricInnerRadius(outerRadiusDip, insetDip);
    return elementHeightDip > 0.0f ? std::min(raw, elementHeightDip * 0.5f) : raw;
}

[[nodiscard]] inline constexpr float innerStrokeWidthForScale(float dpiScale) noexcept {
    const float s = dpiScale > 0.5f ? dpiScale : 1.0f;
    return std::clamp(1.0f / s, 0.5f, 1.0f);
}

// Compact 双区（Leading + Trailing）对称紧贴中心布局与窄宽度优雅降级
struct CompactSlotLayout {
    float leadingX = 14.0f;
    float leadingW = 120.0f;
    float trailingX = 150.0f;
    float trailingW = 64.0f;
    bool showTrailing = true;
    bool narrowMode = false;
};

[[nodiscard]] inline constexpr CompactSlotLayout computeCompactSlots(float totalWidthDip, float trailingPreferredDip,
                                                                     float horizontalInsetDip = 14.0f,
                                                                     float centerGapDip = 8.0f) noexcept {
    CompactSlotLayout out{};
    const float inset = std::max(8.0f, horizontalInsetDip);
    const float innerW = std::max(24.0f, totalWidthDip - inset * 2.0f);
    if (totalWidthDip < kCompactNarrowHideTrailingDip || trailingPreferredDip <= 0.0f) {
        out.leadingX = inset;
        out.leadingW = innerW;
        out.trailingX = totalWidthDip - inset;
        out.trailingW = 0.0f;
        out.showTrailing = false;
        out.narrowMode = totalWidthDip < kCompactNarrowHideTrailingDip;
        return out;
    }
    const float maxTrailing = innerW * 0.42f;
    const float tW = std::clamp(trailingPreferredDip, 36.0f, std::max(36.0f, maxTrailing));
    const float lW = std::max(28.0f, innerW - tW - centerGapDip);
    out.leadingX = inset;
    out.leadingW = lW;
    out.trailingX = totalWidthDip - inset - tW;
    out.trailingW = tW;
    out.showTrailing = true;
    out.narrowMode = false;
    return out;
}

// Expanded 自适应动态高度（信息少时收紧，信息多时撑开，绝不留死板大白块）
[[nodiscard]] inline constexpr float adaptiveExpandedHeight(size_t itemCount, bool hasFooterButtons,
                                                            bool hasSubtitleOrProgress,
                                                            bool isFixedConsole = false) noexcept {
    if (isFixedConsole) return kExpandedDefaultHeightDip;
    float h = kExpandedMinHeightDip;
    if (itemCount == 0) {
        h = hasFooterButtons ? 128.0f : 108.0f;
    } else if (itemCount == 1) {
        h = hasFooterButtons ? 136.0f : 116.0f;
    } else if (itemCount == 2) {
        h = hasFooterButtons ? 156.0f : 138.0f;
    } else {
        h = hasFooterButtons ? 168.0f : 154.0f;
    }
    if (hasSubtitleOrProgress && itemCount <= 2) h += 12.0f;
    return std::clamp(h, kExpandedMinHeightDip, kExpandedMaxHeightDip);
}

enum class ActivityToneKind {
    Neutral,
    Music,
    AiApproval,
    AiRunning,
    AiCompleted,
    AiFailed,
    CalendarUrgent,
    CalendarNormal,
    ImWechat,
    ImQq,
    ImDiscord,
    ImTelegram,
    ImDingtalk,
    ImFeishu,
    Timer,
    Shelf,
    Clipboard,
    Quota,
    Plugin,
};

struct KeyLineStyle {
    uint32_t rgb = kInnerStrokeRgb;
    float alpha = kInnerStrokeAlpha;
    float strokeWidthDip = kInnerStrokeWidthDip;
};

// 确保 Key Line 颜色在纯黑 #000000 OLED 上具备清晰辨识度（亮度过暗时自动提亮）
[[nodiscard]] inline uint32_t ensureKeyLineVisibility(uint32_t rgb) noexcept {
    float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    if (luma < 0.30f) {
        const float lift = 0.36f - luma;
        r = std::clamp(r + lift, 0.0f, 1.0f);
        g = std::clamp(g + lift, 0.0f, 1.0f);
        b = std::clamp(b + lift, 0.0f, 1.0f);
    }
    const auto toU8 = [](float v) noexcept -> uint32_t {
        return static_cast<uint32_t>(std::clamp(std::lround(v * 255.0f), 0l, 255l));
    };
    return (toU8(r) << 16) | (toU8(g) << 8) | toU8(b);
}

[[nodiscard]] inline uint32_t resolveKeyLineColor(ActivityToneKind kind, uint32_t mediaAccentRgb = 0u) noexcept {
    switch (kind) {
    case ActivityToneKind::Music:
        return ensureKeyLineVisibility(mediaAccentRgb != 0u ? mediaAccentRgb : kSystemBlue);
    case ActivityToneKind::AiApproval:
        return kSystemOrange;
    case ActivityToneKind::AiRunning:
        return kSystemBlue;
    case ActivityToneKind::AiCompleted:
        return kSystemGreen;
    case ActivityToneKind::AiFailed:
        return kSystemRed;
    case ActivityToneKind::CalendarUrgent:
        return kSystemRed;
    case ActivityToneKind::CalendarNormal:
        return kSystemBlue;
    case ActivityToneKind::ImWechat:
        return kImWechatRgb;
    case ActivityToneKind::ImQq:
        return kImQqRgb;
    case ActivityToneKind::ImDiscord:
        return kImDiscordRgb;
    case ActivityToneKind::ImTelegram:
        return kImTelegramRgb;
    case ActivityToneKind::ImDingtalk:
        return kImDingtalkRgb;
    case ActivityToneKind::ImFeishu:
        return kImFeishuRgb;
    case ActivityToneKind::Timer:
        return kSystemOrange;
    case ActivityToneKind::Shelf:
        return kSystemGreen;
    case ActivityToneKind::Clipboard:
        return kSystemBlue;
    case ActivityToneKind::Quota:
        return kSystemIndigo;
    case ActivityToneKind::Plugin:
        return kSystemBlue;
    case ActivityToneKind::Neutral:
    default:
        return kInnerStrokeRgb;
    }
}

[[nodiscard]] inline KeyLineStyle resolveKeyLineStyle(ActivityToneKind kind, uint32_t mediaAccentRgb = 0u,
                                                      float dpiScale = 1.0f, bool darkMode = true) noexcept {
    const float width = innerStrokeWidthForScale(dpiScale);
    if (kind == ActivityToneKind::Neutral || !darkMode) {
        return KeyLineStyle{kInnerStrokeRgb, kInnerStrokeAlpha, width};
    }
    const bool urgent = (kind == ActivityToneKind::AiApproval || kind == ActivityToneKind::AiFailed ||
                         kind == ActivityToneKind::CalendarUrgent);
    const float alpha =
        std::clamp(urgent ? kKeyLineUrgentAlpha : kKeyLineDefaultAlpha, kKeyLineMinAlpha, kKeyLineMaxAlpha);
    return KeyLineStyle{resolveKeyLineColor(kind, mediaAccentRgb), alpha, width};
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
