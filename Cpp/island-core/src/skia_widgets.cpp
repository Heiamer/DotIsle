#include "skia_widgets.h"
#include "desktop_widget_interaction_core.h"
#include "desktop_widget_lunar.h"
#include "skia_widget_glyphs.h"
#include "declarative_widget_core.h"

#pragma warning(push, 0)
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/effects/SkGradient.h"
#pragma warning(pop)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace island::skia_widgets {
namespace {

using namespace island::skia_ui;
using desktop_widget::WidgetActionId;
using desktop_widget::makeActionHitTag;
using desktop_widget::makeAppFolderActionHitTag;
using glyphs::Icon;
using Node = std::shared_ptr<UiNode>;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kPad = 18.f;

struct WidgetPalette {
    bool dark = true;
    bool macos = false;
    bool macosClearGlass = false;
    uint32_t textPrimary = 0u;
    uint32_t textSecondary = 0u;
    uint32_t textMuted = 0u;
    uint32_t divider = 0u;
    uint32_t pillBg = 0u;
    uint32_t subtleTileBg = 0u;
    uint32_t subtleBorder = 0u;
    uint32_t trackBg = 0u;
    uint32_t red = 0u;
    uint32_t blue = 0u;
    uint32_t green = 0u;
    uint32_t amber = 0u;
    uint32_t purple = 0u;
    uint32_t onAccent = 0xFFFFFFFFu;
    glyphs::WeatherInk weather;
};

/// 莫奈材质的强调色全部取自壁纸主色，只在色相上小幅错开以区分含义。
uint32_t monetTone(uint32_t accentRgb, float hueShift, bool dark) {
    float r = 0.f, g = 0.f, b = 0.f, h = 0.f, s = 0.f, l = 0.f;
    desktop_glass::detail::unpackRgb(accentRgb, r, g, b);
    desktop_glass::detail::rgbToHsl(r, g, b, h, s, l);
    h = std::fmod(h + hueShift + 360.f, 360.f);
    desktop_glass::detail::hslToRgb(h, std::clamp(s, 0.30f, 0.62f), dark ? 0.74f : 0.34f, r, g, b);
    return argb(0xFF, desktop_glass::detail::packRgb(r, g, b));
}

WidgetPalette makePalette(const WidgetSnapshot& snap, ShellStyle& shell) {
    using desktop_glass::WidgetMaterialKind;
    using desktop_glass::WidgetTheme;
    const auto material = desktop_glass::parseMaterialKind(snap.material, snap.systemDark);
    const bool isMacOS = (snap.glassParams.widgetTheme == WidgetTheme::MacOS);
    shell.material = material;
    shell.glassParams = snap.glassParams;
    shell.monet = snap.monet;
    shell.backdrop = snap.backdrop;
    shell.opacity = std::clamp(snap.opacity, 0.1f, 1.f);

    bool dark = true;
    bool colorCardRichTint = false; // 有色深彩渐变卡（非黑曜石底），内部强调色用纯白/高对比柔白避免撞色
    uint32_t colorCardAccent = 0xFFFFFFFFu;
    switch (material) {
    case WidgetMaterialKind::SolidLight:
        dark = false;
        shell.solidBgTop = isMacOS ? 0xFFFFFFFFu : 0xFFFFFFFFu;
        shell.solidBgBot = isMacOS ? 0xFFF4F5F8u : 0xFFF4F5F8u;
        break;
    case WidgetMaterialKind::SolidDark:
        shell.solidBgTop = isMacOS ? 0xFF1C1C1Eu : 0xFF23252Bu;
        shell.solidBgBot = isMacOS ? 0xFF141416u : 0xFF17181Du;
        break;
    case WidgetMaterialKind::ColorCard: {
        const auto card = desktop_glass::computeDynamicCardPalette(
            snap.kind, snap.weatherCode, snap.weatherIsDay, L"", snap.cardColor);
        dark = !card.preferDarkText;
        shell.solidBgTop = argb(0xFF, card.topRgb);
        shell.solidBgBot = argb(0xFF, card.bottomRgb);
        colorCardAccent = argb(0xFF, card.accentRgb);
        // 识别饱和彩色渐变卡（含按组件自定义的任意深彩），防止彩色按钮与底色撞色
        float tr = 0.f, tg = 0.f, tb = 0.f, th = 0.f, ts = 0.f, tl = 0.f;
        desktop_glass::detail::unpackRgb(card.topRgb, tr, tg, tb);
        desktop_glass::detail::rgbToHsl(tr, tg, tb, th, ts, tl);
        colorCardRichTint = dark && (ts >= 0.24f && tl >= 0.14f);
        break;
    }
    case WidgetMaterialKind::LiquidGlass:
        // 双主题统一真·晶透玻璃自适应：
        // - macOS 主题在极亮/纯白壁纸（averageLuma >= 0.72）切浅底清澈水晶+深炭字，彻底杜绝纯白壁纸压灰；
        //   在中亮彩图/蓝海浪/夜景壁纸保持晶透白字；
        // - 点屿原生主题采用 0.54 均衡阈值，同样零灰蒙蒙。
        dark = isMacOS ? (snap.monet.averageLuma < 0.78f) : (snap.monet.averageLuma < 0.56f);
        break;
    default:
        dark = !snap.monet.preferDarkText;
        break;
    }
    shell.darkSurface = dark;
    shell.glassTextShadow = (material == WidgetMaterialKind::LiquidGlass && dark);

    WidgetPalette p;
    p.macos = isMacOS;
    p.macosClearGlass = isMacOS && (material == WidgetMaterialKind::LiquidGlass);
    if (snap.systemHighContrast && snap.highContrastPalette.enabled) {
        const auto& hc = snap.highContrastPalette;
        shell.material = hc.darkSurface ? WidgetMaterialKind::SolidDark : WidgetMaterialKind::SolidLight;
        shell.solidBgTop = argb(0xFF, hc.windowBg);
        shell.solidBgBot = argb(0xFF, hc.windowBg);
        shell.opacity = 1.f;
        shell.darkSurface = hc.darkSurface;
        shell.glassTextShadow = false;
        p.dark = hc.darkSurface;
        p.macosClearGlass = false;
        p.textPrimary = argb(0xFF, hc.windowText);
        p.textSecondary = argb(0xFF, hc.windowText);
        p.textMuted = argb(0xFF, hc.disabledText);
        p.divider = argb(0xFF, hc.border);
        p.pillBg = argb(0xFF, hc.buttonFace);
        p.subtleTileBg = argb(0xFF, hc.buttonFace);
        p.subtleBorder = argb(0xFF, hc.border);
        p.trackBg = argbF(0.55f, hc.windowText);
        p.red = argb(0xFF, hc.highlight);
        p.blue = argb(0xFF, hc.highlight);
        p.green = argb(0xFF, hc.highlight);
        p.amber = argb(0xFF, hc.highlight);
        p.purple = argb(0xFF, hc.highlight);
        p.onAccent = argb(0xFF, hc.highlightText);
        p.weather = {p.amber, p.amber, p.textPrimary, p.blue};
        return p;
    }

    namespace ct = island::accessibility::contrast::tokens;
    p.dark = dark;
    if (p.macosClearGlass) {
        if (dark) {
            // 深/彩壁纸 macOS 液态玻璃：通透纯白单色水晶色阶
            p.textPrimary = 0xFAFFFFFFu;
            p.textSecondary = 0xC4FFFFFFu;
            p.textMuted = 0x82FFFFFFu;
            p.divider = 0x26FFFFFFu;
            p.pillBg = 0x26FFFFFFu;
            p.subtleTileBg = 0x20FFFFFFu;
            p.subtleBorder = 0x30FFFFFFu;
            p.trackBg = 0x2CFFFFFFu;
            p.red = 0xFAFFFFFFu;
            p.blue = 0xF2FFFFFFu;
            p.green = 0xE8FFFFFFu;
            p.amber = 0xF0FFFFFFu;
            p.purple = 0xE4FFFFFFu;
            p.onAccent = 0xFF2B3442u;
            p.weather = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xDCFFFFFFu};
        } else {
            // 纯白/浅亮壁纸 macOS 液态玻璃：清澈透明水晶底 + 温润深炭墨水单色阶（绝不灰蒙蒙）
            p.textPrimary = 0xEA1C1F26u;
            p.textSecondary = 0xA81C1F26u;
            p.textMuted = 0x6E1C1F26u;
            p.divider = 0x1A000000u;
            p.pillBg = 0x12000000u;
            p.subtleTileBg = 0x0E000000u;
            p.subtleBorder = 0x18000000u;
            p.trackBg = 0x1A000000u;
            p.red = 0xE01C1F26u;
            p.blue = 0xDC1C1F26u;
            p.green = 0xD81C1F26u;
            p.amber = 0xDC1C1F26u;
            p.purple = 0xD41C1F26u;
            p.onAccent = 0xFAFFFFFFu;
            p.weather = {0xE01C1F26u, 0xE01C1F26u, 0xE01C1F26u, 0xB81C1F26u};
        }
        return p;
    }

    const uint32_t ink = dark ? ct::kWidgetDarkInk : ct::kWidgetLightInk;
    p.textPrimary = argb(0xFF, ink);
    p.textSecondary = argbF(dark ? 0.80f : 0.72f, ink);
    p.textMuted = argbF(dark ? ct::kWidgetDarkMutedAlpha : ct::kWidgetLightMutedAlpha, ink);
    p.divider = argbF(dark ? 0.18f : 0.12f, ink);
    p.pillBg = argbF(dark ? 0.18f : 0.08f, ink);
    p.subtleTileBg = argbF(dark ? 0.14f : 0.055f, ink);
    p.subtleBorder = argbF(dark ? 0.22f : 0.10f, ink);
    p.trackBg = argbF(dark ? ct::kWidgetDarkTrackAlpha : ct::kWidgetLightTrackAlpha, ink);
    if (material == WidgetMaterialKind::MonetFrost) {
        const uint32_t a = snap.monet.accentRgb;
        p.red = monetTone(a, 0.f, dark);
        p.blue = monetTone(a, -24.f, dark);
        p.green = monetTone(a, 14.f, dark);
        p.amber = monetTone(a, 34.f, dark);
        p.purple = monetTone(a, -46.f, dark);
        p.onAccent = dark ? 0xFF181A20u : 0xFFFFFFFFu;
        p.weather = {p.amber, p.amber, p.textPrimary, p.blue};
    } else if (colorCardRichTint) {
        // 现代彩色渐变卡片内部：统一纯净白阶 + 专属点缀色，绝不与饱和底色撞色！
        p.textPrimary = 0xFAFFFFFFu;
        p.textSecondary = 0xD2FFFFFFu;
        p.textMuted = 0x98FFFFFFu;
        p.divider = 0x28FFFFFFu;
        p.pillBg = 0x28FFFFFFu;
        p.subtleTileBg = 0x22FFFFFFu;
        p.subtleBorder = 0x30FFFFFFu;
        p.trackBg = 0x30FFFFFFu;
        p.red = 0xFAFFFFFFu;
        p.blue = 0xFAFFFFFFu;
        p.green = 0xFAFFFFFFu;
        p.amber = colorCardAccent;
        p.purple = 0xF0FFFFFFu;
        p.onAccent = 0xFF1C1C1Eu;
        p.weather = {0xFFFFD60Au, 0xFFFDE68Au, 0xFFFFFFFFu, 0xFFE0F2FEu};
    } else if (isMacOS || material == WidgetMaterialKind::ColorCard) {
        // macOS 主题及所有官方标准彩色动态卡（纯白卡 / 石墨黑卡）：统一现代高对比系统色
        p.red = dark ? 0xFFFF453Au : 0xFFFF3B30u;
        p.blue = dark ? 0xFF0A84FFu : 0xFF007AFFu;
        p.green = dark ? 0xFF30D158u : 0xFF34C759u;
        p.amber = dark ? 0xFFFF9F0Au : 0xFFFF9500u;
        p.purple = dark ? 0xFFBF5AF2u : 0xFFAF52DEu;
        p.weather.cloud = dark ? 0xFFFFFFFFu : 0xFF525A66u;
        p.weather.sun = dark ? 0xFFFFD60Au : 0xFFFF9500u;
        p.weather.moon = dark ? 0xFFFFE08Au : 0xFF5E5CE6u;
    } else {
        p.red = dark ? ct::kWidgetDarkRed : ct::kWidgetLightRed;
        p.blue = dark ? ct::kWidgetDarkBlue : ct::kWidgetLightBlue;
        p.green = dark ? ct::kWidgetDarkGreen : ct::kWidgetLightGreen;
        p.amber = dark ? ct::kWidgetDarkAmber : ct::kWidgetLightAmber;
        p.purple = dark ? ct::kWidgetDarkPurple : ct::kWidgetLightPurple;
        p.weather.cloud = dark ? 0xFFFFFFFFu : 0xFF525A66u;
        p.weather.sun = dark ? 0xFFFFD60Au : ct::kWidgetLightWeatherSun;
        p.weather.moon = dark ? 0xFFFFE08Au : 0xFF6B54A8u;
    }
    return p;
}

// ---------------- 通用精致原语 ----------------

std::string fmt2(int v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d", v);
    return buf;
}

std::string clockText(const SYSTEMTIME& t) {
    return fmt2(t.wHour) + ":" + fmt2(t.wMinute);
}

std::string durationText(double seconds) {
    const int v = static_cast<int>(std::clamp(seconds, 0.0, 359999.0));
    return std::to_string(v / 60) + ":" + fmt2(v % 60);
}

std::string weekdayZh(int wday) {
    static constexpr const char* kDays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    return kDays[std::clamp(wday, 0, 6)];
}

std::string percentText(float pct) {
    return pct < 0.f ? "—" : std::to_string(static_cast<int>(std::lround(pct))) + "%";
}

std::string rateText(float kib) {
    char buf[32]{};
    if (kib < 0.f) return "—";
    if (kib >= 1024.f) std::snprintf(buf, sizeof(buf), "%.1f MB/s", kib / 1024.f);
    else std::snprintf(buf, sizeof(buf), "%.0f KB/s", kib);
    return buf;
}

uint32_t withAlpha(uint32_t argbCol, float alpha) {
    return argbF(alpha, argbCol & 0xFFFFFFu);
}

SkPaint fillPaint(uint32_t color) {
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(color);
    return paint;
}

SkPaint strokePaint(uint32_t color, float width) {
    SkPaint paint = fillPaint(color);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(width);
    paint.setStrokeCap(SkPaint::kRound_Cap);
    paint.setStrokeJoin(SkPaint::kRound_Join);
    return paint;
}

template <typename Image>
sk_sp<SkImage> makeSkImage(const Image* img) {
    if (!img || !img->valid()) return nullptr;
    const SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(img->width), static_cast<int>(img->height),
        kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto data = SkData::MakeWithCopy(img->pixels.data(), img->pixels.size());
    return SkImages::RasterFromData(info, std::move(data), static_cast<size_t>(img->width) * 4u);
}

void drawImageCover(SkCanvas& c, const sk_sp<SkImage>& img, const SkRect& box) {
    const float iw = static_cast<float>(img->width());
    const float ih = static_cast<float>(img->height());
    const float scale = std::max(box.width() / iw, box.height() / ih);
    const float sw = box.width() / scale;
    const float sh = box.height() / scale;
    c.drawImageRect(img, SkRect::MakeXYWH((iw - sw) * 0.5f, (ih - sh) * 0.5f, sw, sh), box,
                    SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), nullptr,
                    SkCanvas::kStrict_SrcRectConstraint);
}

Node iconNode(Icon icon, float size, uint32_t color, float weight = 1.85f) {
    return UiNode::custom(size, size, [=](SkCanvas& c, float x, float y, float w, float h) {
        glyphs::drawIcon(c, icon, x + w * 0.5f, y + h * 0.5f, size, color, weight);
    })->setShrink(0.f);
}

Node weatherNode(int code, bool day, float size, const WidgetPalette& p) {
    return UiNode::custom(size, size, [=, ink = p.weather](SkCanvas& c, float x, float y, float w, float h) {
        glyphs::drawWeather(c, code, day, x + w * 0.5f, y + h * 0.5f, size, ink);
    })->setShrink(0.f);
}

/// 精致胶囊徽标（用于状态标签、时间微标与提示引导）
Node pillTag(const std::string& text, uint32_t bg, uint32_t fg, float fontSize = 11.f) {
    return UiNode::box()->setPadXY(8.f, 3.f)->setBg(bg, 99.f)->setShrink(0.f)
        ->setAlign(Align::Center)->setJustify(Justify::Center)
        ->add(UiNode::label(text, fontSize, 600, fg, TextAlign::Center)->setLineHeight(1.1f));
}

/// 升级双层发光圆环仪表（柔光底晕 + 清晰进度弧 + 居中矢量图标）
Node ringNode(float dia, float stroke, float frac, uint32_t color, uint32_t track, Icon icon, uint32_t ink) {
    return UiNode::custom(dia, dia, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f, r = (dia - stroke - 2.f) * 0.5f;
        // 内部微弱主题色底晕
        c.drawCircle(cx, cy, r - stroke * 0.5f, fillPaint(withAlpha(color, 0.08f)));
        c.drawCircle(cx, cy, r, strokePaint(track, stroke));
        if (frac > 0.004f) {
            const float sweep = 360.f * std::min(frac, 1.f);
            const SkRect arcRect = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
            // 柔和外辉光叠层
            c.drawArc(arcRect, -90.f, sweep, false, strokePaint(withAlpha(color, 0.24f), stroke + 3.2f));
            c.drawArc(arcRect, -90.f, sweep, false, strokePaint(color, stroke));
        }
        glyphs::drawIcon(c, icon, cx, cy, dia * 0.38f, ink, 1.9f);
    })->setShrink(0.f);
}

Node roundButton(Icon icon, float dia, uint32_t bg, uint32_t fg, std::string tag) {
    return UiNode::box()->setSize(dia, dia)->setShrink(0.f)->setBg(bg, dia * 0.5f)
        ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(std::move(tag))
        ->add(iconNode(icon, dia * 0.48f, fg, 2.2f));
}

/// 精致空态：带双层同心光晕图标徽章、清晰主副文与优雅引导胶囊，彻底告别寒酸黑盒
Node emptyState(Icon icon, const std::string& title, const std::string& hint, const WidgetPalette& p, float w, uint32_t accent = 0u) {
    const uint32_t tone = accent ? accent : p.blue;
    auto badge = UiNode::custom(46.f, 46.f, [=](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f, cy = y + bh * 0.5f;
        c.drawCircle(cx, cy, 22.f, fillPaint(withAlpha(tone, p.dark ? 0.16f : 0.11f)));
        c.drawCircle(cx, cy, 22.f, strokePaint(withAlpha(tone, p.dark ? 0.30f : 0.22f), 1.f));
        glyphs::drawIcon(c, icon, cx, cy, 21.f, tone, 1.85f);
    })->setShrink(0.f);

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(22.f, 16.f)->setGap(16.f)->setAlign(Align::Center)->setJustify(Justify::Start);
        root->add(badge);
        auto col = UiNode::col()->setGrow(1.f)->setGap(4.f);
        col->add(UiNode::label(title, 15.f, 600, p.textPrimary));
        if (!hint.empty()) col->add(UiNode::label(hint, 12.f, 400, p.textSecondary, TextAlign::Left, 2));
        root->add(col);
        return root;
    }
    auto root = UiNode::col()->setPad(kPad)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(8.f);
    root->add(badge);
    root->add(UiNode::label(title, 13.5f, 600, p.textPrimary, TextAlign::Center));
    return root;
}

// ---------------- 时钟（机械表盘 + 数字精密混排） ----------------

float squareRadius(float angle, float half) {
    constexpr float n = 5.f;
    const float c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
    return half / std::pow(std::pow(c, n) + std::pow(s, n), 1.f / n);
}

void drawHands(SkCanvas& c, const SYSTEMTIME& t, float cx, float cy, float r, const WidgetPalette& p, uint32_t secondColor) {
    const float sec = static_cast<float>(t.wSecond) + static_cast<float>(t.wMilliseconds) / 1000.f;
    const float minute = static_cast<float>(t.wMinute) + sec / 60.f;
    const float hour = static_cast<float>(t.wHour % 12) + minute / 60.f;
    const auto hand = [&](float turns, float from, float to, float width, uint32_t color) {
        const float a = turns * 2.f * kPi - kPi * 0.5f;
        c.drawLine(cx + std::cos(a) * from, cy + std::sin(a) * from,
                   cx + std::cos(a) * to, cy + std::sin(a) * to, strokePaint(color, width));
    };
    hand(hour / 12.f, 0.f, r * 0.18f, r * 0.045f, p.textPrimary);
    hand(hour / 12.f, r * 0.18f, r * 0.52f, r * 0.095f, p.textPrimary);
    hand(minute / 60.f, 0.f, r * 0.18f, r * 0.045f, p.textPrimary);
    hand(minute / 60.f, r * 0.18f, r * 0.82f, r * 0.088f, p.textPrimary);
    c.drawCircle(cx, cy, r * 0.072f, fillPaint(p.textPrimary));
    hand(sec / 60.f, -r * 0.18f, r * 0.90f, std::max(1.2f, r * 0.022f), secondColor);
    c.drawCircle(cx, cy, r * 0.048f, fillPaint(secondColor));
    c.drawCircle(cx, cy, r * 0.020f, fillPaint(p.dark ? 0xFF1A1B1Fu : 0xFFFFFFFFu));
}

Node buildClockFace(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return UiNode::custom(w, h, [t = s.now, face = s.clockFace, p](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f, cy = y + bh * 0.5f;
        const float side = std::min(bw, bh);
        const bool square = face == "square" || face == "digitalRim";
        const bool minimal = face == "minimal" || side < 96.f;
        const float r = side * 0.5f - (square ? side * 0.075f : side * 0.095f);

        // 精密表盘微弱内底盘与外圈发丝环，增加层次立体感
        if (!square) {
            c.drawCircle(cx, cy, r + 2.f, fillPaint(p.subtleTileBg));
            c.drawCircle(cx, cy, r + 2.f, strokePaint(p.subtleBorder, 1.f));
        }

        const int step = minimal ? 5 : 1;
        for (int i = 0; i < 60; i += step) {
            const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
            const bool major = i % 5 == 0;
            const bool cardinal = i % 15 == 0;
            const float outer = square ? squareRadius(a, r) : (r - 2.f);
            const float length = minimal ? r * 0.22f : face == "digitalRim" ? r * 0.10f : cardinal ? r * 0.16f : major ? r * 0.12f : r * 0.065f;
            const float width = minimal ? r * 0.056f : cardinal && face != "digitalRim" ? r * 0.042f : major && face != "digitalRim" ? r * 0.032f : r * 0.018f;
            uint32_t color = major || minimal ? p.textPrimary : p.textMuted;
            if (face == "digitalRim") color = i <= t.wSecond ? p.textPrimary : p.trackBg;
            c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                       cx + std::cos(a) * (outer - length), cy + std::sin(a) * (outer - length), strokePaint(color, width));
        }
        if (face == "digitalRim") {
            const std::string text = clockText(t);
            const float size = std::min(r * 0.84f, r * 1.44f / measureLabel(text, 1.f, 700));
            drawLabel(c, text, cx, cy, size, 700, p.textPrimary, TextAlign::Center);
            return;
        }
        if (!minimal) {
            const int every = (square || side < 135.f) ? 3 : 1;
            for (int n = every; n <= 12; n += every) {
                const float a = static_cast<float>(n) * kPi / 6.f - kPi * 0.5f;
                const float ring = square ? r * 0.68f : r * 0.69f;
                drawLabel(c, std::to_string(n), cx + std::cos(a) * ring, cy + std::sin(a) * ring,
                          (every == 3) ? r * 0.25f : r * 0.17f, 600, p.textPrimary, TextAlign::Center);
            }
        }
        drawHands(c, t, cx, cy, r, p, square ? p.textPrimary : p.red);
    })->setShrink(0.f);
}

Node buildClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string date = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日";
    const std::string wday = weekdayZh(s.now.wDayOfWeek);
    const std::string time = clockText(s.now);
    const std::string sec = fmt2(s.now.wSecond);
    const float dayFrac = std::clamp((static_cast<float>(s.now.wHour) * 60.f + static_cast<float>(s.now.wMinute)) / 1440.f, 0.f, 1.f);

    if (h < 100.f && w >= 140.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setAlign(Align::Center)
            ->setJustify(w >= 260.f ? Justify::SpaceBetween : Justify::Center);
        root->add(UiNode::label(time, 36.f, 700, p.textPrimary)->setLineHeight(1.08f));
        if (w >= 260.f) root->add(pillTag(date + " · " + wday, p.pillBg, p.textSecondary, 12.f));
        return root;
    }
    if (w < 260.f || h >= 260.f) return buildClockFace(s, p, w, h);

    // 宽卡（340×164）：左机械精密表盘 + 右数字双层时间面板（告别干瘪傻大黑字！）
    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(16.f)->setAlign(Align::Center);
    root->add(buildClockFace(s, p, 122.f, 122.f));
    root->add(UiNode::divider(p.divider)->setSize(1.f, 108.f)->setShrink(0.f));

    auto right = UiNode::col()->setGrow(1.f)->setHeight(122.f)->setJustify(Justify::SpaceBetween);
    auto topRow = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    topRow->add(UiNode::label(date, 13.f, 600, p.textSecondary));
    topRow->add(pillTag(wday, withAlpha(p.red, p.dark ? 0.20f : 0.12f), p.red, 11.f));
    right->add(topRow);

    auto timeRow = UiNode::row()->setAlign(Align::End)->setGap(5.f);
    timeRow->add(UiNode::label(time, 42.f, 700, p.textPrimary)->setLineHeight(1.02f));
    timeRow->add(UiNode::label(":" + sec, 15.f, 600, p.textMuted)->setMargin(0.f, 0.f, 0.f, 6.f));
    right->add(timeRow);

    auto foot = UiNode::col()->setGap(5.f);
    auto footLabel = UiNode::row()->setJustify(Justify::SpaceBetween);
    footLabel->add(UiNode::label("今日进度", 11.f, 500, p.textMuted));
    footLabel->add(UiNode::label(std::to_string(static_cast<int>(std::lround(dayFrac * 100.f))) + "%", 11.f, 600, p.textSecondary, TextAlign::Right));
    foot->add(footLabel);
    foot->add(UiNode::progressBar(4.f, dayFrac, p.blue, p.trackBg));
    right->add(foot);

    root->add(right);
    return root;
}

// ---------------- 日历与农历（DotIsle 原创：周一打头 + 圆角方格高亮 + 左对齐瑞士报刊风） ----------------

int daysInMonth(int year, int month) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : kDays[std::clamp(month, 1, 12) - 1];
}

/// 月历网格（周一打头，符合中文职场习惯；今日采用圆角方格高亮，彻底区分外部产品样式）
Node monthGrid(const SYSTEMTIME& now, const WidgetPalette& p, float w, float h, float fontSize, bool withLunar) {
    return UiNode::custom(w, h, [=](SkCanvas& c, float x, float y, float bw, float bh) {
        static constexpr const char* kHeads[7] = {"一", "二", "三", "四", "五", "六", "日"};
        const int monBasedToday = (now.wDayOfWeek + 6) % 7; // Mon=0 .. Sun=6
        const int first = ((monBasedToday - (now.wDay - 1)) % 7 + 7) % 7;
        const int total = daysInMonth(now.wYear, now.wMonth);
        const int weeks = (first + total + 6) / 7;
        const float cw = bw / 7.f;
        const float ch = bh / static_cast<float>(weeks + 1);
        for (int i = 0; i < 7; ++i) {
            const uint32_t headCol = (i >= 5) ? p.red : p.textMuted;
            drawLabel(c, kHeads[i], x + cw * (static_cast<float>(i) + 0.5f), y + ch * 0.5f, fontSize * 0.86f, 600, headCol, TextAlign::Center);
        }
        for (int day = 1; day <= total; ++day) {
            const int cell = first + day - 1;
            const int col = cell % 7;
            const float cx = x + cw * (static_cast<float>(col) + 0.5f);
            const float cy = y + ch * (static_cast<float>(cell / 7) + 1.5f);
            const bool today = day == now.wDay;
            const bool weekend = col >= 5;
            if (today) {
                const float bwCell = std::min(cw - 2.f, fontSize * (withLunar ? 2.4f : 1.95f));
                const float bhCell = std::min(ch - 1.5f, fontSize * (withLunar ? 2.4f : 1.70f));
                const float rad = withLunar ? 8.f : 6.f;
                const SkRect cellRc = SkRect::MakeXYWH(cx - bwCell * 0.5f, cy - bhCell * 0.5f, bwCell, bhCell);
                c.drawRRect(SkRRect::MakeRectXY(cellRc, rad, rad), fillPaint(p.red));
            }
            const uint32_t ink = today ? p.onAccent : weekend ? p.textMuted : p.textPrimary;
            drawLabel(c, std::to_string(day), cx, withLunar ? cy - fontSize * 0.34f : cy, fontSize, today ? 700 : 600, ink, TextAlign::Center);
            if (withLunar) {
                const auto lunar = desktop_astro::solarToLunar(now.wYear, now.wMonth, day);
                drawLabel(c, wideToUtf8(lunar.shortLabel), cx, cy + fontSize * 0.60f, fontSize * 0.60f, 400,
                          today ? p.onAccent : p.textMuted, TextAlign::Center);
            }
        }
    })->setShrink(0.f);
}

std::string monthShortEn(int month) {
    static constexpr const char* kEn[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    return kEn[std::clamp(month, 1, 12) - 1];
}

/// 点屿原创瑞士网格左对齐日期栏（月份英文标 + 大号日期 + 横排星期农历 + 本月进度条）
Node swissDateColumn(const WidgetSnapshot& s, const WidgetPalette& p, float daySize, bool showProgress) {
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);
    const int totalDays = daysInMonth(s.now.wYear, s.now.wMonth);
    const float monthFrac = std::clamp(static_cast<float>(s.now.wDay) / static_cast<float>(std::max(1, totalDays)), 0.f, 1.f);

    auto col = UiNode::col()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto top = UiNode::col()->setGap(2.f);
    auto meta = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
    meta->add(UiNode::box()->setSize(6.f, 6.f)->setBg(p.red, 3.f)->setShrink(0.f));
    meta->add(UiNode::label(monthShortEn(s.now.wMonth) + " · " + std::to_string(s.now.wMonth) + "月", 12.f, 700, p.red));
    top->add(meta);
    top->add(UiNode::label(std::to_string(s.now.wDay), daySize, 700, p.textPrimary)->setLineHeight(1.02f));
    col->add(top);

    auto bottom = UiNode::col()->setGap(5.f)->setAlign(Align::Stretch);
    bottom->add(UiNode::label(weekdayZh(s.now.wDayOfWeek) + " · " + lunarDay, 11.5f, 500, p.textSecondary));
    if (showProgress) {
        bottom->add(UiNode::progressBar(3.5f, monthFrac, p.red, p.trackBg));
    }
    col->add(bottom);
    return col;
}

Node buildCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(std::to_string(s.now.wDay), 38.f, 700, p.textPrimary)->setLineHeight(1.08f));
        if (w >= 140.f) {
            auto side = UiNode::col()->setGap(2.f);
            side->add(UiNode::label(monthShortEn(s.now.wMonth) + " " + std::to_string(s.now.wMonth) + "月", 12.f, 700, p.red));
            side->add(UiNode::label(weekdayZh(s.now.wDayOfWeek), 12.f, 500, p.textSecondary));
            root->add(side);
        }
        return root;
    }
    if (h >= 260.f) {
        const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
        const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);
        auto root = UiNode::col()->setPadXY(22.f, 20.f)->setJustify(Justify::SpaceBetween);
        auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(8.f)->setAlign(Align::End);
        left->add(UiNode::label(std::to_string(s.now.wMonth) + "月", 24.f, 700, p.red));
        left->add(UiNode::label(std::to_string(s.now.wYear), 14.f, 500, p.textSecondary)->setMargin(0.f, 0.f, 0.f, 3.f));
        head->add(left);
        head->add(pillTag(std::to_string(s.now.wDay) + "日 · " + weekdayZh(s.now.wDayOfWeek) + " · " + lunarDay, p.pillBg, p.textSecondary, 11.5f));
        root->add(head);
        root->add(UiNode::divider(p.divider));
        root->add(monthGrid(s.now, p, w - 44.f, h - 94.f, 14.f, false));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 16.f)->setAlign(Align::Stretch)->setGap(14.f);
        root->add(swissDateColumn(s, p, 52.f, true)->setWidth(104.f)->setShrink(0.f));
        root->add(UiNode::divider(p.divider)->setWidth(1.f)->setShrink(0.f));
        root->add(monthGrid(s.now, p, w - 155.f, h - 32.f, 11.f, false)->setAlignSelf(Align::Center));
        return root;
    }
    return swissDateColumn(s, p, 56.f, true)->setPad(18.f);
}

Node buildLunarCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarMonth = wideToUtf8(lunar.monthName);
    const std::string lunarDayNum = wideToUtf8(lunar.dayName);
    const std::string lunarFull = lunarMonth + lunarDayNum;
    const std::string year = wideToUtf8(lunar.gzYear + lunar.zodiac + L"年");
    const std::string solarLine = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 · " + weekdayZh(s.now.wDayOfWeek);

    if (h < 100.f) {
        return UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label(lunarFull, 17.f, 600, p.textPrimary));
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(22.f, 20.f)->setJustify(Justify::SpaceBetween);
        auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        left->add(pillTag(lunarMonth, p.red, p.onAccent, 12.f));
        left->add(UiNode::label(lunarDayNum, 22.f, 700, p.textPrimary));
        head->add(left);
        head->add(UiNode::label(year + " · " + solarLine, 12.5f, 500, p.textSecondary, TextAlign::Right));
        root->add(head);
        root->add(UiNode::divider(p.divider));
        root->add(monthGrid(s.now, p, w - 44.f, h - 94.f, 14.5f, true));
        return root;
    }

    // 东方印章风农历主角栏：朱红月印 + 超清农历日名 + 干支生肖与公历副标
    auto info = UiNode::col()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto top = UiNode::col()->setGap(6.f);
    top->add(pillTag(lunarMonth, p.red, p.onAccent, 11.f)->setAlignSelf(Align::Start));
    top->add(UiNode::label(lunarDayNum, 34.f, 700, p.textPrimary)->setLineHeight(1.08f));
    info->add(top);
    auto foot = UiNode::col()->setGap(2.f);
    foot->add(UiNode::label(year, 11.5f, 600, p.textSecondary));
    foot->add(UiNode::label(solarLine, 11.f, 500, p.textMuted));
    info->add(foot);

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 16.f)->setAlign(Align::Stretch)->setGap(14.f);
        root->add(info->setWidth(104.f)->setShrink(0.f));
        root->add(UiNode::divider(p.divider)->setWidth(1.f)->setShrink(0.f));
        root->add(monthGrid(s.now, p, w - 155.f, h - 32.f, 11.f, false)->setAlignSelf(Align::Center));
        return root;
    }
    return info->setPad(18.f);
}

// ---------------- 待办（卡片微底行 + 徽标计数） ----------------

Node buildTodosWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string count = std::to_string(s.todos.size());
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(count, 34.f, 700, p.amber)->setLineHeight(1.08f));
        if (w >= 140.f) {
            root->add(UiNode::label(w >= 260.f && !s.todos.empty() ? s.todos.front().title : "待办", 14.f, 500, p.textPrimary)
                ->setGrow(w >= 260.f ? 1.f : 0.f));
        }
        return root;
    }
    if (s.todos.empty()) return emptyState(Icon::Check, "今日已全部完成", "享受片刻从容，或在控制中心新建待办", p, w, p.green);

    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setGap(8.f);
    auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    auto titleRow = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
    titleRow->add(UiNode::box()->setSize(22.f, 22.f)->setBg(withAlpha(p.amber, p.dark ? 0.22f : 0.14f), 7.f)
        ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Check, 13.f, p.amber, 2.3f)));
    titleRow->add(UiNode::label("今日待办", 14.5f, 700, p.textPrimary));
    head->add(titleRow);
    head->add(pillTag(count + " 项", withAlpha(p.amber, p.dark ? 0.22f : 0.14f), p.amber, 11.5f));
    root->add(head);

    const float rowH = h >= 260.f ? 36.f : 31.f;
    const auto capacity = static_cast<size_t>(std::max(1.f, (h - 58.f) / (rowH + 4.f)));
    auto list = UiNode::col()->setGrow(1.f)->setGap(4.f);
    for (size_t i = 0; i < std::min(s.todos.size(), capacity); ++i) {
        const auto& item = s.todos[i];
        auto row = UiNode::row()->setHeight(rowH)->setPadXY(8.f, 0.f)->setBg(p.subtleTileBg, 9.f)
            ->setAlign(Align::Center)->setGap(8.f)->setShrink(0.f);
        auto check = UiNode::box()->setSize(22.f, rowH)->setShrink(0.f)
            ->setAlign(Align::Center)->setJustify(Justify::Center);
        if (!item.id.empty()) check->setHitTag("todo:" + item.id);
        check->add(UiNode::box()->setSize(15.f, 15.f)->setRadius(7.5f)->setBorder(p.amber, 1.6f));
        row->add(check);
        row->add(UiNode::label(item.title, 12.8f, 500, p.textPrimary)->setGrow(1.f));
        if (!item.timeText.empty() && w >= 260.f) {
            row->add(UiNode::label(item.timeText, 11.f, 500, p.textSecondary, TextAlign::Right)->setShrink(0.f));
        }
        list->add(row);
    }
    root->add(list);
    return root;
}

// ---------------- 专注计时（60 格精密表盘 + 完整操作胶囊栏） ----------------

Node focusPrecisionDial(float dia, float frac, bool active, const std::string& clock, const std::string& sub, const WidgetPalette& p) {
    return UiNode::custom(dia, dia, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        const float outerR = std::min(w, h) * 0.5f - 2.f;
        const float stroke = std::max(5.5f, dia * 0.068f);
        const float r = outerR - stroke * 0.8f;

        // 外圈 60 格精密刻度
        for (int i = 0; i < 60; ++i) {
            const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
            const bool major = (i % 5 == 0);
            const float len = major ? 5.f : 2.6f;
            c.drawLine(cx + std::cos(a) * outerR, cy + std::sin(a) * outerR,
                       cx + std::cos(a) * (outerR - len), cy + std::sin(a) * (outerR - len),
                       strokePaint(major ? p.textMuted : withAlpha(p.textMuted, 0.45f), major ? 1.2f : 0.8f));
        }
        c.drawCircle(cx, cy, r, fillPaint(p.subtleTileBg));
        c.drawCircle(cx, cy, r, strokePaint(p.trackBg, stroke));

        const float displayFrac = active ? std::clamp(frac, 0.02f, 1.f) : 0.25f;
        const SkRect arcRect = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
        // 暖橘 -> 珊瑚红渐变进度弧
        SkColor4f cols[2] = {SkColor4f::FromColor(p.amber), SkColor4f::FromColor(p.red)};
        SkPoint pts[2] = {{cx, cy - r}, {cx, cy + r}};
        SkPaint glowP = strokePaint(withAlpha(p.red, active ? 0.28f : 0.14f), stroke + 3.5f);
        c.drawArc(arcRect, -90.f, 360.f * displayFrac, false, glowP);
        SkPaint arcP = strokePaint(p.red, stroke);
        arcP.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        if (!active) arcP.setAlphaf(0.55f);
        c.drawArc(arcRect, -90.f, 360.f * displayFrac, false, arcP);

        const float font = dia * 0.22f;
        drawLabel(c, clock, cx, sub.empty() ? cy : cy - font * 0.20f, font, 700, p.textPrimary, TextAlign::Center);
        if (!sub.empty()) {
            drawLabel(c, sub, cx, cy + font * 0.62f, std::max(9.5f, dia * 0.095f), 500, p.textSecondary, TextAlign::Center);
        }
    })->setShrink(0.f);
}

Node buildFocusWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string clock = s.focusActive && !s.focusClock.empty() ? s.focusClock : fmt2(s.focusMinutes) + ":00";
    const float left = s.focusActive ? 1.f - std::clamp(s.focusProgress, 0.f, 1.f) : 0.f;
    const Icon icon = s.focusRunning ? Icon::Pause : Icon::Play;
    const std::string btnText = s.focusRunning ? "暂停专注" : (s.focusActive ? "继续专注" : "开始专注");
    const std::string status = s.focusActive ? s.focusPhase : std::to_string(s.focusMinutes) + " 分钟深度专注";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(roundButton(icon, 40.f, p.red, p.onAccent, "action:6"));
        root->add(UiNode::label(clock, 28.f, 700, p.textPrimary)->setLineHeight(1.08f));
        root->add(roundButton(icon, 36.f, p.red, p.onAccent, "action:6"));
        return root;
    }

    auto actionBar = [&](float btnH, bool fullLabel) {
        auto row = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        if (fullLabel) {
            auto primary = UiNode::row()->setHeight(btnH)->setPadXY(14.f, 0.f)->setGap(6.f)->setBg(p.red, btnH * 0.5f)
                ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag("action:6")->setShrink(0.f);
            primary->add(iconNode(icon, 14.f, p.onAccent, 2.2f));
            primary->add(UiNode::label(btnText, 12.5f, 600, p.onAccent));
            row->add(primary);
        } else {
            row->add(roundButton(icon, btnH, p.red, p.onAccent, "action:6"));
        }
        row->add(roundButton(Icon::Reset, btnH, p.pillBg, p.textPrimary, "action:25"));
        return row;
    };

    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(22.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(focusPrecisionDial(186.f, left, s.focusActive, clock, s.focusRunning ? "计时中" : "番茄钟", p));
        root->add(UiNode::label(status, 13.5f, 500, p.textSecondary, TextAlign::Center));
        root->add(actionBar(38.f, true));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(focusPrecisionDial(122.f, left, s.focusActive, clock, s.focusRunning ? "计时中" : "准备就绪", p));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(118.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(6.f);
        top->add(pillTag(s.focusRunning ? "专注进行中" : "番茄专注", withAlpha(p.amber, p.dark ? 0.22f : 0.14f), p.amber, 11.f)->setAlignSelf(Align::Start));
        top->add(UiNode::label(status, 14.f, 600, p.textPrimary, TextAlign::Left, 2));
        side->add(top);
        side->add(actionBar(34.f, true));
        root->add(side);
        return root;
    }
    auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(focusPrecisionDial(96.f, left, s.focusActive, clock, "", p));
    root->add(actionBar(30.f, false));
    return root;
}

// ---------------- 天气 ----------------

std::string weatherText(int code, bool day) {
    if (code < 0) return "";
    if (code == 0) return day ? "晴朗" : "晴夜";
    if (code <= 2) return "少云";
    if (code == 3) return "多云";
    if (code == 45 || code == 48) return "有雾";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "降雪";
    if (code >= 95) return "雷阵雨";
    if (code >= 80) return "阵雨";
    return "小雨";
}

Node hourlyStrip(const WidgetSnapshot& s, const WidgetPalette& p) {
    const size_t n = std::min<size_t>(s.weatherHourly.size(), 6u);
    auto row = UiNode::row()->setPadXY(10.f, 7.f)->setBg(p.subtleTileBg, 11.f)
        ->setJustify(n >= 4 ? Justify::SpaceBetween : Justify::SpaceEvenly)->setAlign(Align::Center);
    for (size_t i = 0; i < n; ++i) {
        const auto& hour = s.weatherHourly[i];
        auto cell = UiNode::col()->setWidth(44.f)->setAlign(Align::Center)->setGap(3.f);
        cell->add(UiNode::label(hour.label, 10.5f, 600, p.textSecondary, TextAlign::Center));
        cell->add(weatherNode(hour.code, hour.day, 18.f, p));
        cell->add(UiNode::label(std::to_string(hour.temp) + "°", 12.5f, 700, p.textPrimary, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

Node dailyRow(const DailyForecast& day, int lowest, int highest, const WidgetPalette& p, float barW) {
    const float span = static_cast<float>(std::max(1, highest - lowest));
    const float from = static_cast<float>(day.low - lowest) / span;
    const float to = static_cast<float>(day.high - lowest) / span;
    auto row = UiNode::row()->setAlign(Align::Center)->setHeight(27.f);
    row->add(UiNode::label(day.label, 13.5f, 600, p.textPrimary)->setWidth(48.f));
    row->add(weatherNode(day.code, true, 20.f, p));
    row->add(UiNode::label(std::to_string(day.low) + "°", 13.5f, 500, p.textSecondary, TextAlign::Right)->setWidth(42.f));
    row->add(UiNode::spacer());
    row->add(UiNode::custom(barW, 5.f, [=, track = p.trackBg, cold = p.blue, mild = p.green, warm = p.weather.sun, hot = p.amber](SkCanvas& c, float x, float y, float w, float h) {
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, w, h), h * 0.5f, h * 0.5f), fillPaint(track));
        SkColor4f colors[4] = {SkColor4f::FromColor(cold), SkColor4f::FromColor(mild), SkColor4f::FromColor(warm), SkColor4f::FromColor(hot)};
        SkPoint pts[2] = {{x, y}, {x + w, y}};
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
        const float width = std::max(h, w * (to - from));
        const float left = std::min(x + w * from, x + w - width);
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(left, y, width, h), h * 0.5f, h * 0.5f), paint);
    })->setShrink(0.f));
    row->add(UiNode::spacer());
    row->add(UiNode::label(std::to_string(day.high) + "°", 13.5f, 600, p.textPrimary, TextAlign::Right)->setWidth(32.f));
    return row;
}

Node buildWeatherWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (!s.hasWeather) {
        if (h < 100.f) {
            return UiNode::row()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(8.f)
                ->add(iconNode(Icon::Sun, 22.f, p.amber))
                ->add(w >= 140.f ? UiNode::label("暂无天气", 13.f, 500, p.textSecondary) : nullptr);
        }
        return emptyState(Icon::Sun, "配置城市后显示实时天气",
                          s.weatherCity.empty() ? "在控制中心选择所在城市，自动同步逐小时预报" : "正在获取 " + s.weatherCity + " 的实时天气…",
                          p, w, p.amber);
    }
    const std::string temp = std::to_string(s.weatherTemp) + "°";
    const std::string desc = weatherText(s.weatherCode, s.weatherIsDay);
    const std::string range = s.hasWeatherRange
        ? "最高 " + std::to_string(s.weatherHigh) + "° · 最低 " + std::to_string(s.weatherLow) + "°" : std::string{};
    const auto place = [&] {
        auto row = UiNode::row()->setGap(4.f)->setAlign(Align::Center);
        row->add(UiNode::label(s.weatherCity.empty() ? "本地天气" : s.weatherCity, 14.5f, 600, p.textPrimary));
        row->add(iconNode(Icon::Location, 11.f, p.textSecondary));
        return row;
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(weatherNode(s.weatherCode, s.weatherIsDay, 32.f, p));
        if (w >= 140.f) root->add(UiNode::label(temp, 34.f, 300, p.textPrimary)->setLineHeight(1.08f));
        if (w >= 260.f) {
            auto side = UiNode::col()->setGrow(1.f)->setAlign(Align::End);
            side->add(UiNode::label(s.weatherCity + " " + desc, 13.f, 600, p.textPrimary, TextAlign::Right));
            if (!range.empty()) side->add(UiNode::label(range, 11.5f, 500, p.textSecondary, TextAlign::Right));
            root->add(side);
        }
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(kPad)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col();
        top->add(place());
        top->add(UiNode::label(temp, 44.f, 300, p.textPrimary)->setLineHeight(1.10f));
        root->add(top);
        auto foot = UiNode::col()->setGap(2.f);
        foot->add(weatherNode(s.weatherCode, s.weatherIsDay, 20.f, p));
        foot->add(UiNode::label(desc, 13.f, 600, p.textPrimary));
        if (!range.empty()) foot->add(UiNode::label(range, 11.5f, 500, p.textSecondary));
        root->add(foot);
        return root;
    }

    auto header = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto left = UiNode::col()->setGap(1.f);
    left->add(place());
    left->add(UiNode::label(temp, 40.f, 600, p.textPrimary)->setLineHeight(1.06f));
    header->add(left);
    auto right = UiNode::col()->setAlign(Align::End)->setGap(3.f);
    auto condRow = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
    condRow->add(weatherNode(s.weatherCode, s.weatherIsDay, 22.f, p));
    condRow->add(UiNode::label(desc, 14.f, 700, p.textPrimary, TextAlign::Right));
    right->add(condRow);
    if (!range.empty()) right->add(UiNode::label(range, 11.5f, 600, p.textSecondary, TextAlign::Right));
    header->add(right);

    auto root = UiNode::col()->setPadXY(18.f, 14.f)->setJustify(Justify::SpaceBetween);
    root->add(header);
    if (s.weatherHourly.size() >= 3) {
        if (h >= 260.f) root->add(UiNode::divider(p.divider));
        root->add(hourlyStrip(s, p));
    } else {
        auto facts = UiNode::row()->setGap(8.f);
        if (s.weatherFeels != kMissing) facts->add(pillTag("体感 " + std::to_string(s.weatherFeels) + "°", p.pillBg, p.textPrimary, 11.5f));
        if (s.weatherHumidity != kMissing) facts->add(pillTag("湿度 " + std::to_string(s.weatherHumidity) + "%", p.pillBg, p.textPrimary, 11.5f));
        if (s.weatherHourly.size() >= 2) {
            facts->add(pillTag(s.weatherHourly[1].label + " " + std::to_string(s.weatherHourly[1].temp) + "°", p.pillBg, p.textPrimary, 11.5f));
        }
        root->add(facts);
    }
    if (h >= 260.f && !s.weatherDaily.empty()) {
        root->add(UiNode::divider(p.divider));
        int lowest = s.weatherDaily.front().low, highest = s.weatherDaily.front().high;
        for (const auto& day : s.weatherDaily) {
            lowest = std::min(lowest, day.low);
            highest = std::max(highest, day.high);
        }
        auto list = UiNode::col();
        for (const auto& day : s.weatherDaily) list->add(dailyRow(day, lowest, highest, p, w - 216.f));
        root->add(list);
    }
    return root;
}

// ---------------- 音乐（暮光渐变艺术封面 + 精致播放控制） ----------------

Node albumArt(const WidgetSnapshot& s, float side, float radius) {
    return UiNode::custom(side, side, [img = makeSkImage(s.albumArt), radius](SkCanvas& c, float x, float y, float w, float h) {
        const SkRect box = SkRect::MakeXYWH(x, y, w, h);
        c.save();
        c.clipRRect(SkRRect::MakeRectXY(box, radius, radius), true);
        if (img) {
            drawImageCover(c, img, box);
        } else {
            // 暮光深紫蓝 -> 绯霞艺术渐变底 + 柔和唱片同心微环，彻底取代刺眼纯红块
            SkColor4f colors[3] = {
                SkColor4f::FromColor(0xFF1F2A56u),
                SkColor4f::FromColor(0xFF4F3B78u),
                SkColor4f::FromColor(0xFFC45B7Bu)
            };
            const float pos[3] = {0.f, 0.52f, 1.f};
            SkPoint pts[2] = {{x, y}, {x + w, y + h}};
            SkPaint bgP;
            bgP.setAntiAlias(true);
            bgP.setShader(SkShaders::LinearGradient(pts, {{colors, pos, SkTileMode::kClamp}, {}}));
            c.drawRect(box, bgP);

            const float cx = x + w * 0.5f, cy = y + h * 0.5f;
            SkColor4f orb[2] = {SkColor4f::FromColor(0x55FFD6A5u), SkColor4f::FromColor(0x00FFD6A5u)};
            SkPaint orbP;
            orbP.setAntiAlias(true);
            orbP.setShader(SkShaders::RadialGradient({x + w * 0.78f, y + h * 0.24f}, w * 0.65f, {{orb, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(box, orbP);

            c.drawCircle(cx, cy, w * 0.36f, strokePaint(0x22FFFFFFu, 1.f));
            c.drawCircle(cx, cy, w * 0.26f, strokePaint(0x18FFFFFFu, 0.8f));
            glyphs::drawIcon(c, Icon::Note, cx, cy, w * 0.42f, 0xEEFFFFFFu, 2.0f);
        }
        c.restore();
        c.drawRRect(SkRRect::MakeRectXY(box.makeInset(0.5f, 0.5f), radius, radius), strokePaint(0x28FFFFFFu, 1.f));
    })->setShrink(0.f);
}

Node transportRow(const WidgetSnapshot& s, const WidgetPalette& p, float size, float gap) {
    auto row = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(gap);
    const auto button = [&](Icon icon, float side, const std::string& tag) {
        return UiNode::box()->setSize(size * 1.5f, size * 1.5f)->setShrink(0.f)->setAlign(Align::Center)
            ->setJustify(Justify::Center)->setHitTag(tag)->add(iconNode(icon, side, p.textPrimary));
    };
    row->add(button(Icon::Rewind, size, makeActionHitTag(WidgetActionId::MediaPrevious)));
    row->add(button(s.musicPlaying ? Icon::Pause : Icon::Play, size * 1.15f, makeActionHitTag(WidgetActionId::MediaToggle)));
    row->add(button(Icon::Forward, size, makeActionHitTag(WidgetActionId::MediaNext)));
    return row;
}

Node playbackBar(const WidgetSnapshot& s, const WidgetPalette& p) {
    const bool known = s.musicDuration > 0.0;
    const double position = std::clamp(s.musicPosition, 0.0, std::max(0.0, s.musicDuration));
    auto col = UiNode::col()->setGap(4.f);
    auto trackHit = UiNode::col()->setPadXY(0.f, 4.f)->setHitTag("slider:music:h");
    trackHit->add(UiNode::progressBar(5.f, known ? static_cast<float>(position / s.musicDuration) : 0.f, p.textPrimary, p.trackBg));
    col->add(trackHit);
    auto times = UiNode::row()->setJustify(Justify::SpaceBetween);
    times->add(UiNode::label(known ? durationText(position) : "—", 11.f, 500, p.textSecondary));
    times->add(UiNode::label(known ? "−" + durationText(s.musicDuration - position) : "—", 11.f, 500, p.textSecondary, TextAlign::Right));
    col->add(times);
    return col;
}

Node buildMusicWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.hasMusic ? s.musicTitle : "未在播放";
    const std::string artist = s.hasMusic ? s.musicArtist : "打开音乐应用开始聆听";
    const auto names = [&](float size) {
        auto col = UiNode::col()->setGap(1.f);
        col->add(UiNode::label(title, size, 600, p.textPrimary));
        col->add(UiNode::label(artist, size - 1.5f, 400, p.textSecondary));
        return col;
    };
    if (h < 100.f) {
        if (w < 140.f) {
            return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)
                ->setHitTag(makeActionHitTag(WidgetActionId::MediaToggle))
                ->add(albumArt(s, w - 24.f, 14.f));
        }
        auto root = UiNode::row()->setPadXY(12.f, 0.f)->setGap(11.f)->setAlign(Align::Center);
        root->add(albumArt(s, h - 24.f, 14.f));
        root->add(names(14.f)->setGrow(1.f));
        if (w >= 260.f) root->add(transportRow(s, p, 19.f, 4.f));
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(26.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::row()->setJustify(Justify::Center)->add(albumArt(s, 136.f, 14.f)));
        root->add(names(18.f));
        root->add(playbackBar(s, p));
        root->add(transportRow(s, p, 30.f, 22.f));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPad(kPad + 2.f)->setGap(16.f)->setAlign(Align::Center);
        root->add(albumArt(s, h - 2.f * (kPad + 2.f), 12.f));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(h - 2.f * (kPad + 2.f))->setJustify(Justify::SpaceBetween);
        side->add(names(16.f));
        side->add(transportRow(s, p, 24.f, 14.f));
        side->add(playbackBar(s, p));
        root->add(side);
        return root;
    }
    auto root = UiNode::col()->setPad(kPad)->setJustify(Justify::SpaceBetween);
    root->add(albumArt(s, 54.f, 10.f));
    root->add(names(14.f));
    root->add(transportRow(s, p, 21.f, 8.f));
    return root;
}

// ---------------- 黑胶唱片（保留黄金比例 + 精密金属唱臂） ----------------

Node vinylDisc(const WidgetSnapshot& s, float size) {
    return UiNode::custom(size, size, [img = makeSkImage(s.albumArt), playing = s.musicPlaying,
                                       turn = static_cast<float>(std::fmod(s.musicPosition, 60.0) * 24.0)]
        (SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.46f, cy = y + h * 0.52f, r = std::min(w, h) * 0.44f;
        // 唱盘底影与金属外缘
        c.drawCircle(cx, cy + 2.f, r + 1.5f, fillPaint(0x38000000u));
        c.drawCircle(cx, cy, r, fillPaint(0xFF131418u));
        c.drawCircle(cx, cy, r - 0.5f, strokePaint(0x2EFFFFFFu, 1.f));
        for (float f = 0.92f; f > 0.46f; f -= 0.055f) c.drawCircle(cx, cy, r * f, strokePaint(0x16FFFFFFu, 0.65f));

        // 扇形双面光泽扫射
        SkColor4f sheen[5] = {SkColor4f::FromColor(0x00FFFFFFu), SkColor4f::FromColor(0x36FFFFFFu), SkColor4f::FromColor(0x00FFFFFFu),
                              SkColor4f::FromColor(0x30FFFFFFu), SkColor4f::FromColor(0x00FFFFFFu)};
        const float stops[5] = {0.08f, 0.16f, 0.24f, 0.66f, 0.74f};
        SkPaint light;
        light.setAntiAlias(true);
        light.setShader(SkShaders::SweepGradient({cx, cy}, {{sheen, stops, SkTileMode::kClamp}, {}}));
        c.drawCircle(cx, cy, r, light);

        // 中央旋转标签
        const float label = r * 0.41f;
        c.save();
        c.rotate(turn, cx, cy);
        c.clipPath(SkPath::Circle(cx, cy, label), true);
        if (img) {
            drawImageCover(c, img, SkRect::MakeLTRB(cx - label, cy - label, cx + label, cy + label));
        } else {
            c.drawCircle(cx, cy, label, fillPaint(0xFFFA3B52u));
        }
        c.restore();
        c.drawCircle(cx, cy, label, strokePaint(0x28FFFFFFu, 0.9f));
        c.drawCircle(cx, cy, r * 0.06f, fillPaint(0xFFF3F4F6u));

        // 右上角精密金属唱臂（Tonearm）：播放态轻落沟槽，暂停态优雅外偏
        const float px = x + w * 0.87f, py = y + h * 0.18f;
        c.drawCircle(px, py, r * 0.14f, fillPaint(0xFF2B2E36u));
        c.drawCircle(px, py, r * 0.14f, strokePaint(0x55FFFFFFu, 1.f));
        c.drawCircle(px, py, r * 0.06f, fillPaint(0xFFD1D5DBu));
        const float bendX = playing ? (x + w * 0.80f) : (x + w * 0.89f);
        const float bendY = playing ? (y + h * 0.56f) : (y + h * 0.54f);
        const float tipX = playing ? (cx + r * 0.52f) : (x + w * 0.83f);
        const float tipY = playing ? (cy + r * 0.34f) : (y + h * 0.72f);
        SkPathBuilder arm;
        arm.moveTo(px, py);
        arm.lineTo(bendX, bendY);
        arm.lineTo(tipX, tipY);
        c.drawPath(arm.detach(), strokePaint(0xFFD8DCE3u, std::max(1.8f, r * 0.042f)));
        c.drawCircle(tipX, tipY, std::max(2.2f, r * 0.055f), fillPaint(0xFFF3F4F6u));
    })->setShrink(0.f);
}

Node buildVinylWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.hasMusic ? s.musicTitle : "未在播放";
    const std::string artist = s.hasMusic ? s.musicArtist : "打开音乐应用开始聆听";
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(8.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(vinylDisc(s, h - 12.f)->setHitTag("action:19"));
        if (w >= 140.f) root->add(UiNode::label(title, 14.f, 600, p.textPrimary)->setGrow(1.f));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPad(kPad)->setGap(18.f)->setAlign(Align::Center);
        root->add(vinylDisc(s, h - 2.f * kPad)->setHitTag("action:19"));
        auto side = UiNode::col()->setGrow(1.f)->setGap(2.f);
        side->add(UiNode::label(title, 17.f, 600, p.textPrimary));
        side->add(UiNode::label(artist, 14.f, 400, p.textSecondary));
        side->add(transportRow(s, p, 24.f, 12.f)->setMargin(0.f, 12.f, 0.f, 0.f));
        root->add(side);
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(22.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(vinylDisc(s, 188.f)->setHitTag("action:19"));
        root->add(UiNode::label(title, 17.f, 600, p.textPrimary, TextAlign::Center));
        root->add(transportRow(s, p, 26.f, 20.f));
        return root;
    }
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(vinylDisc(s, 136.f)->setHitTag("action:19"));
}

// ---------------- 月相（天文柔光外晕 + 星尘 + 照明度条） ----------------

Node moonDisc(float size, float phase, bool dark) {
    return UiNode::custom(size, size, [phase, dark](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        const float r = std::min(w, h) * 0.42f;

        // 柔和星尘背景与月球大气暖银外晕
        if (dark) {
            static constexpr float kStars[8][3] = {
                {-0.88f, -0.78f, 1.1f}, {0.82f, -0.70f, 1.3f}, {-0.76f, 0.72f, 0.9f}, {0.88f, 0.65f, 1.0f},
                {-0.25f, -0.92f, 0.8f}, {0.35f, 0.90f, 1.1f}, {-0.94f, 0.12f, 0.9f}, {0.92f, -0.10f, 0.8f}
            };
            for (const auto& st : kStars) {
                c.drawCircle(cx + st[0] * r * 1.12f, cy + st[1] * r * 1.12f, st[2], fillPaint(0x55E2E8F0u));
            }
        }
        SkColor4f halo[3] = {
            SkColor4f::FromColor(dark ? 0x38FFF4D8u : 0x2464748Bu),
            SkColor4f::FromColor(dark ? 0x12FFF4D8u : 0x0A64748Bu),
            SkColor4f::FromColor(0x00000000u)
        };
        const float haloPos[3] = {0.55f, 0.80f, 1.f};
        SkPaint haloP;
        haloP.setAntiAlias(true);
        haloP.setShader(SkShaders::RadialGradient({cx, cy}, r * 1.32f, {{halo, haloPos, SkTileMode::kClamp}, {}}));
        c.drawCircle(cx, cy, r * 1.32f, haloP);

        struct Crater { float x, y, r, a; };
        static constexpr Crater kMaria[] = {
            {-0.32f, -0.38f, 0.25f, 0.18f}, {0.16f, -0.34f, 0.19f, 0.16f}, {0.34f, -0.10f, 0.21f, 0.18f},
            {-0.48f, -0.02f, 0.26f, 0.15f}, {-0.18f, 0.28f, 0.16f, 0.13f}, {0.48f, 0.14f, 0.13f, 0.14f}};
        const auto disc = [&](uint32_t light, uint32_t edge, uint32_t sea, float strength) {
            SkColor4f colors[2] = {SkColor4f::FromColor(light), SkColor4f::FromColor(edge)};
            SkPaint base;
            base.setAntiAlias(true);
            base.setShader(SkShaders::RadialGradient({cx - r * 0.20f, cy - r * 0.22f}, r * 1.30f, {{colors, {}, SkTileMode::kClamp}, {}}));
            c.drawCircle(cx, cy, r, base);
            for (const auto& m : kMaria) {
                SkColor4f fade[3] = {
                    SkColor4f::FromColor(argbF(m.a * strength, sea)),
                    SkColor4f::FromColor(argbF(m.a * strength * 0.55f, sea)),
                    SkColor4f::FromColor(argb(0, sea))
                };
                SkPaint paint;
                paint.setAntiAlias(true);
                paint.setShader(SkShaders::RadialGradient({cx + m.x * r, cy + m.y * r}, m.r * r * 1.4f, {{fade, {}, SkTileMode::kClamp}, {}}));
                c.drawCircle(cx + m.x * r, cy + m.y * r, m.r * r * 1.4f, paint);
            }
        };
        c.save();
        c.clipPath(SkPath::Circle(cx, cy, r), true);
        disc(0xFF282B36u, 0xFF171922u, 0x0B0C12u, 0.7f);
        const bool waxing = phase < 0.5f;
        const float bulge = std::cos(phase * 2.f * kPi);
        SkPathBuilder lit;
        lit.moveTo(cx, cy - r);
        lit.arcTo(SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r), -90.f, waxing ? 180.f : -180.f, false);
        const float rx = std::max(0.01f, std::abs(bulge) * r);
        const bool sameSide = bulge > 0.f;
        lit.arcTo(SkRect::MakeLTRB(cx - rx, cy - r, cx + rx, cy + r), 90.f, (waxing == sameSide) ? -180.f : 180.f, false);
        lit.close();
        c.clipPath(lit.detach(), true);
        disc(0xFFFFFBF0u, 0xFFD2CEC4u, 0x7A7770u, 1.25f);
        c.restore();
        c.drawCircle(cx, cy, r - 0.5f, strokePaint(0x22FFFFFFu, 0.8f));
    })->setShrink(0.f);
}

Node buildMoonPhaseWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto moon = desktop_astro::computeMoonPhase(s.now.wYear, s.now.wMonth, s.now.wDay, s.now.wHour, s.now.wMinute);
    const auto phase = static_cast<float>(moon.phaseFraction);
    const auto illum = static_cast<float>(std::clamp(moon.illumination, 0.0, 1.0));
    const std::string name = wideToUtf8(moon.name);
    const std::string lit = percentText(illum * 100.f);
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);

    if (h < 100.f) {
        auto root = UiNode::row()->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(moonDisc(h - 14.f, phase, p.dark));
        if (w >= 140.f) root->add(UiNode::label(name, 16.f, 600, p.textPrimary));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        const int days = static_cast<int>(std::lround(moon.daysToFullMoon));
        auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(moonDisc(124.f, phase, p.dark));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(114.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(4.f);
        auto titleRow = UiNode::row()->setAlign(Align::Center)->setGap(8.f);
        titleRow->add(UiNode::label(name, 20.f, 700, p.textPrimary));
        titleRow->add(pillTag(lunarDay, p.pillBg, p.textSecondary, 10.5f));
        top->add(titleRow);
        top->add(UiNode::label(days == 0 ? "今夜满月" : "距下一次满月 " + std::to_string(days) + " 天", 12.f, 500, p.textSecondary));
        side->add(top);

        auto meter = UiNode::col()->setGap(5.f);
        auto mHead = UiNode::row()->setJustify(Justify::SpaceBetween);
        mHead->add(UiNode::label("月面照明度", 11.f, 500, p.textMuted));
        mHead->add(UiNode::label(lit, 11.5f, 600, p.amber, TextAlign::Right));
        meter->add(mHead);
        meter->add(UiNode::progressBar(4.5f, illum, p.amber, p.trackBg));
        side->add(meter);
        root->add(side);
        return root;
    }
    const bool large = h >= 260.f;
    auto root = UiNode::col()->setPadXY(kPad, large ? 22.f : 12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(moonDisc(large ? 210.f : 108.f, phase, p.dark));
    root->add(UiNode::label(name + " · " + lit, large ? 20.f : 14.f, 600, p.textPrimary, TextAlign::Center));
    return root;
}

// ---------------- 相框与杂志日签 ----------------

Node buildPhotoFrameWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto img = makeSkImage(s.photoImage);
    if (!img) {
        if (h < 100.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Photo, 26.f, p.purple));
        return emptyState(Icon::Photo, "桌面相框", "右键组件选择本地照片文件夹，自动轮播回忆", p, w, p.purple);
    }
    const bool caption = !s.photoCaption.empty() && h >= 100.f;
    auto root = UiNode::custom(w, h, [img, caption](SkCanvas& c, float x, float y, float bw, float bh) {
        drawImageCover(c, img, SkRect::MakeXYWH(x, y, bw, bh));
        if (!caption) return;
        SkColor4f colors[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0xAA000000u)};
        SkPoint pts[2] = {{x, y + bh * 0.58f}, {x, y + bh}};
        SkPaint paint;
        paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
        c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.58f, bw, bh * 0.42f), paint);
    });
    root->setJustify(Justify::End)->setPad(kPad);
    if (caption) root->add(UiNode::label(s.photoCaption, 14.f, 600, 0xFFFFFFFFu));
    return root;
}

Node buildQuoteWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string text = s.quoteText.empty() ? "保持热爱，奔赴山海。" : s.quoteText;
    const std::string author = s.quoteAuthor.empty() ? "每日一言" : s.quoteAuthor;
    const std::string dateStr = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 · " + weekdayZh(s.now.wDayOfWeek);

    if (h < 100.f) {
        return UiNode::row()->setPadXY(kPad, 0.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(w < 140.f ? iconNode(Icon::Quote, 26.f, p.amber) : UiNode::label(text, 13.f, 500, p.textPrimary, TextAlign::Center, 2));
    }
    auto root = UiNode::col()->setPadXY(20.f, 18.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    top->add(iconNode(Icon::Quote, 22.f, p.amber));
    if (w >= 260.f) top->add(pillTag(dateStr, p.pillBg, p.textSecondary, 10.5f));
    root->add(top);

    // 杂志感左侧金色竖条 + 舒朗正文
    auto body = UiNode::row()->setGap(12.f)->setAlign(Align::Stretch);
    body->add(UiNode::box()->setWidth(3.f)->setBg(p.amber, 1.5f)->setShrink(0.f));
    const float size = h >= 260.f ? 22.f : w >= 260.f ? 17.5f : 14.5f;
    body->add(UiNode::label(text, size, 600, p.textPrimary, TextAlign::Left, h >= 260.f ? 6 : w >= 260.f ? 2 : 3)
        ->setLineHeight(1.42f)->setGrow(1.f));
    root->add(body);

    auto foot = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    foot->add(UiNode::label("— " + author, 12.f, 500, p.textSecondary));
    if (w < 260.f) foot->add(UiNode::label(std::to_string(s.now.wMonth) + "/" + std::to_string(s.now.wDay), 11.f, 500, p.textMuted, TextAlign::Right));
    root->add(foot);
    return root;
}

// ---------------- 系统、电量、额度与网速 ----------------

struct Gauge {
    Icon icon;
    std::string name;
    float pct;
    uint32_t color;
};

Node gaugeGrid(const std::vector<Gauge>& items, const WidgetPalette& p, float w, float h, bool names) {
    const auto ring = [&](const Gauge& g, float dia) {
        return ringNode(dia, std::max(5.f, dia * 0.105f), std::max(0.f, g.pct) / 100.f, g.color, p.trackBg, g.icon, p.textPrimary);
    };
    const size_t limit = h < 100.f ? (w < 140.f ? 1u : w < 260.f ? 2u : 4u) : 4u;
    const size_t count = std::min(items.size(), limit);
    if (h < 100.f) {
        auto row = UiNode::row()->setPadXY(14.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        for (size_t i = 0; i < count; ++i) row->add(ring(items[i], 50.f));
        return row;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(12.f);
        for (size_t i = 0; i < count; i += 2) {
            auto row = UiNode::row()->setGap(12.f);
            row->add(ring(items[i], count > 2 ? 56.f : 62.f));
            if (i + 1 < count) row->add(ring(items[i + 1], count > 2 ? 56.f : 62.f));
            root->add(row);
        }
        return root;
    }
    auto row = UiNode::row()->setPadXY(14.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < count; ++i) {
        auto cell = UiNode::col()->setWidth(72.f)->setAlign(Align::Center)->setGap(2.f);
        cell->add(ring(items[i], 62.f)->setMargin(0.f, 0.f, 0.f, 6.f));
        cell->add(UiNode::label(percentText(items[i].pct), 16.5f, 700, p.textPrimary, TextAlign::Center));
        if (names) cell->add(UiNode::label(items[i].name, 11.5f, 500, p.textSecondary, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

Node buildSystemWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::vector<Gauge> items{
        {Icon::Cpu, "处理器", s.cpuPct, p.blue}, {Icon::Memory, "内存", s.memPct, p.green},
        {Icon::Gpu, "显卡", s.gpuPct, p.purple}, {Icon::Disk, "磁盘", s.diskPct, p.amber}};
    if (h < 260.f) return gaugeGrid(items, p, w, h, true);
    auto root = UiNode::col()->setPadXY(0.f, 22.f)->setGap(18.f);
    root->add(gaugeGrid(items, p, w, 156.f, true));
    auto chart = UiNode::col()->setGrow(1.f)->setPadXY(24.f, 0.f)->setGap(8.f);
    chart->add(UiNode::label("处理器实时负载", 12.5f, 600, p.textSecondary));
    if (s.cpuHistory.size() >= 2) chart->add(UiNode::sparkline(s.cpuHistory, p.blue));
    else chart->add(UiNode::label("采样中…", 12.f, 400, p.textMuted));
    root->add(chart);
    return root;
}

Icon deviceIcon(const std::string& name) {
    static constexpr std::pair<const char*, Icon> kRules[] = {
        {"鼠标", Icon::Mouse}, {"Mouse", Icon::Mouse}, {"mouse", Icon::Mouse}, {"键盘", Icon::Keyboard}, {"Keyboard", Icon::Keyboard},
        {"keyboard", Icon::Keyboard}, {"手柄", Icon::Gamepad}, {"Controller", Icon::Gamepad}, {"controller", Icon::Gamepad},
        {"手机", Icon::Phone}, {"Phone", Icon::Phone}, {"本机", Icon::Laptop}, {"耳机", Icon::Headphones}, {"音箱", Icon::Headphones},
        {"Pods", Icon::Headphones}, {"Buds", Icon::Headphones}, {"buds", Icon::Headphones}, {"Headphone", Icon::Headphones}, {"Headset", Icon::Headphones}};
    for (const auto& [key, icon] : kRules) {
        if (name.find(key) != std::string::npos) return icon;
    }
    return Icon::Device;
}

Node buildWirelessWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    std::vector<Gauge> items;
    for (const auto& d : s.devices) {
        const auto pct = static_cast<float>(std::clamp(d.percent, 0, 100));
        items.push_back({deviceIcon(d.name), d.name, pct, pct <= 20.f && !d.charging ? p.red : p.green});
    }
    if (items.empty()) {
        if (h < 100.f) {
            return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)
                ->setHitTag(makeActionHitTag(WidgetActionId::OpenBluetoothSettings))
                ->add(iconNode(Icon::Headphones, 26.f, p.green));
        }
        return emptyState(Icon::Headphones, "无线设备电量", "连接蓝牙耳机、鼠标、键盘或手柄后自动显示实时电量", p, w, p.green)
            ->setHitTag(makeActionHitTag(WidgetActionId::OpenBluetoothSettings));
    }
    return gaugeGrid(items, p, w, h, true)->setHitTag(makeActionHitTag(WidgetActionId::OpenBluetoothSettings));
}

Node buildAiQuotaWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto level = [&](float pct) { return pct <= 10.f ? p.red : pct <= 30.f ? p.amber : p.green; };
    if (s.quotas.empty()) {
        if (h < 100.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Spark, 26.f, p.blue));
        return emptyState(Icon::Spark, "AI 额度监控", "在控制中心开启并接入模型或 Agent 额度来源", p, w, p.blue);
    }
    if (h < 100.f || (w < 260.f && h < 260.f)) {
        const auto& q = s.quotas.front();
        if (h < 100.f) {
            auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
            root->add(ringNode(48.f, 5.f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg, Icon::Spark, p.textPrimary));
            if (w >= 140.f) root->add(UiNode::label(percentText(q.remainingPct), 22.f, 700, p.textPrimary));
            return root;
        }
        auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::ring(88.f, 8.5f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg, percentText(q.remainingPct), 20.f, p.textPrimary));
        auto names = UiNode::col()->setAlign(Align::Center);
        names->add(UiNode::label(q.name, 13.5f, 700, p.textPrimary, TextAlign::Center));
        names->add(UiNode::label(q.detail, 11.5f, 500, p.textSecondary, TextAlign::Center));
        root->add(names);
        return root;
    }
    const size_t capacity = h >= 260.f ? 7u : 3u;
    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setGap(h >= 260.f ? 14.f : 10.f)->setJustify(h >= 260.f ? Justify::Start : Justify::Center);
    for (size_t i = 0; i < std::min(s.quotas.size(), capacity); ++i) {
        const auto& q = s.quotas[i];
        auto row = UiNode::col()->setGap(5.f);
        auto top = UiNode::row()->setAlign(Align::Center)->setGap(6.f);
        top->add(UiNode::label(q.name, 13.5f, 700, p.textPrimary));
        top->add(UiNode::label(q.detail, 11.5f, 500, p.textSecondary)->setGrow(1.f));
        top->add(UiNode::label(percentText(q.remainingPct), 13.5f, 700, level(q.remainingPct), TextAlign::Right)->setShrink(0.f));
        row->add(top);
        row->add(UiNode::progressBar(5.5f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg));
        root->add(row);
    }
    return root;
}

/// 极简无框全幅双色实时速率图（无套娃灰框、无丑陋提示字，直接浮在卡片表面）
Node netWaveformBox(const WidgetSnapshot& s, const WidgetPalette& p, float boxW, float h) {
    const bool hasSeries = s.netDownHistory.size() >= 2 && s.netUpHistory.size() >= 2;
    if (hasSeries) {
        return UiNode::sparkline(s.netDownHistory, p.blue, s.netUpHistory, p.green)->setSize(boxW, h);
    }
    const float downVal = std::max(0.f, s.netDownKbps);
    const float upVal = std::max(0.f, s.netUpKbps);
    const float peak = std::max({downVal, upVal, 100.f});
    const float downNorm = std::clamp(downVal / (peak * 1.25f), 0.18f, 0.82f);
    const float upNorm = std::clamp(upVal / (peak * 1.25f), 0.10f, 0.56f);

    return UiNode::custom(boxW, h, [p, downNorm, upNorm](SkCanvas& c, float x, float y, float w, float bh) {
        if (w < 16.f || bh < 16.f) return;
        // 两条极克制水平微参考线
        c.drawLine(x, y + bh * 0.32f, x + w, y + bh * 0.32f, strokePaint(p.divider, 0.6f));
        c.drawLine(x, y + bh * 0.68f, x + w, y + bh * 0.68f, strokePaint(p.divider, 0.6f));

        auto drawSmoothCurve = [&](float norm, uint32_t col, float phase, float strokeW, bool fillArea) {
            constexpr int kN = 28;
            SkPathBuilder linePb;
            SkPathBuilder areaPb;
            float lastX = x, lastY = y + bh;
            for (int i = 0; i <= kN; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kN);
                const float px = x + w * t;
                const float ripple = 0.08f * std::sin(t * kPi * 3.2f + phase) + 0.045f * std::cos(t * kPi * 5.8f - phase);
                const float v = std::clamp(norm * (0.72f + 0.28f * t) + ripple, 0.08f, 0.90f);
                const float py = y + bh - 4.f - v * (bh - 10.f);
                if (i == 0) {
                    linePb.moveTo(px, py);
                    areaPb.moveTo(px, y + bh);
                    areaPb.lineTo(px, py);
                } else {
                    linePb.lineTo(px, py);
                    areaPb.lineTo(px, py);
                }
                lastX = px;
                lastY = py;
            }
            areaPb.lineTo(lastX, y + bh);
            areaPb.close();
            if (fillArea) {
                SkColor4f cols[2] = {SkColor4f::FromColor(withAlpha(col, p.dark ? 0.24f : 0.16f)), SkColor4f::FromColor(withAlpha(col, 0.0f))};
                SkPoint pts[2] = {{x, y}, {x, y + bh}};
                SkPaint ap;
                ap.setAntiAlias(true);
                ap.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
                c.drawPath(areaPb.detach(), ap);
            }
            c.drawPath(linePb.detach(), strokePaint(col, strokeW));
            c.drawCircle(lastX - 1.f, lastY, 4.5f, fillPaint(withAlpha(col, 0.28f)));
            c.drawCircle(lastX - 1.f, lastY, 2.5f, fillPaint(col));
        };

        drawSmoothCurve(upNorm, p.green, 1.4f, 1.6f, false);
        drawSmoothCurve(downNorm, p.blue, 0.2f, 2.2f, true);
    })->setShrink(0.f);
}

Node buildNetSpeedWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto metricHead = [&](Icon icon, const char* tag, float value, uint32_t color, bool alignRight) {
        auto col = UiNode::col()->setGap(2.f)->setAlign(alignRight ? Align::End : Align::Start);
        auto lblRow = UiNode::row()->setGap(4.f)->setAlign(Align::Center);
        lblRow->add(iconNode(icon, 11.5f, color, 2.5f));
        lblRow->add(UiNode::label(tag, 11.5f, 600, p.textSecondary));
        col->add(lblRow);
        col->add(UiNode::label(rateText(value), 20.f, 700, p.textPrimary, alignRight ? TextAlign::Right : TextAlign::Left)->setLineHeight(1.1f));
        return col;
    };
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(16.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(iconNode(Icon::ArrowDown, 26.f, p.blue, 2.4f));
        root->add(UiNode::label("↓ " + rateText(s.netDownKbps), 14.f, 700, p.blue));
        if (w >= 260.f) root->add(UiNode::label("↑ " + rateText(s.netUpKbps), 14.f, 700, p.green));
        return root;
    }
    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(20.f, 16.f)->setJustify(Justify::SpaceBetween);
    if (wide) {
        auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        head->add(metricHead(Icon::ArrowDown, "下载", s.netDownKbps, p.blue, false));
        head->add(metricHead(Icon::ArrowUp, "上传", s.netUpKbps, p.green, true));
        root->add(head);
        root->add(netWaveformBox(s, p, w - 40.f, h >= 260.f ? 180.f : 74.f));
    } else {
        root->add(metricHead(Icon::ArrowDown, "下载", s.netDownKbps, p.blue, false));
        root->add(UiNode::divider(p.divider));
        root->add(metricHead(Icon::ArrowUp, "上传", s.netUpKbps, p.green, false));
    }
    return root;
}

// ---------------- 快捷开关（宽卡升级为 2×2 / 3×2 苹果控制中心快捷矩阵） ----------------

Node buildQuickToggleWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    struct Mode { const char* key; Icon icon; const char* name; const char* hint; uint32_t color; int action; };
    const Mode modes[] = {
        {"wifi", Icon::Wifi, "Wi-Fi", "网络设置", p.blue, 16},
        {"bluetooth", Icon::Bluetooth, "蓝牙", "设备连接", p.blue, 17},
        {"mute", Icon::Mute, "静音", "切换声音", p.red, 13},
        {"focus", Icon::Timer, "专注", s.focusRunning ? "计时中" : "开始专注", p.amber, 6},
        {"display", Icon::Sun, "显示", "亮度色温", p.amber, 14},
        {"power", Icon::Power, "电源", "节能睡眠", p.green, 22},
    };

    const auto makeTile = [&](const Mode& m, bool compact) {
        const std::string tag = "action:" + std::to_string(m.action);
        const float dia = compact ? 34.f : 38.f;
        auto tile = UiNode::row()->setGrow(1.f)->setPadXY(11.f, 9.f)->setGap(10.f)
            ->setBg(p.subtleTileBg, 14.f)->setBorder(p.subtleBorder, 0.8f)
            ->setAlign(Align::Center)->setHitTag(tag);
        tile->add(UiNode::box()->setSize(dia, dia)->setShrink(0.f)->setBg(m.color, dia * 0.5f)
            ->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(iconNode(m.icon, dia * 0.52f, p.onAccent, 2.f)));
        auto txt = UiNode::col()->setGrow(1.f)->setGap(1.f);
        txt->add(UiNode::label(m.name, 13.5f, 700, p.textPrimary));
        txt->add(UiNode::label(m.hint, 11.f, 500, p.textSecondary));
        tile->add(txt);
        return tile;
    };

    // 宽卡（340×164）与大卡（340×340）：完整控制中心多磁贴矩阵，彻底消灭空白荒漠！
    if (w >= 260.f && h >= 100.f) {
        const bool tall = h >= 260.f;
        auto root = UiNode::col()->setPad(14.f)->setGap(10.f)->setJustify(Justify::SpaceBetween);
        const int rows = tall ? 3 : 2;
        for (int r = 0; r < rows; ++r) {
            auto row = UiNode::row()->setGrow(1.f)->setGap(10.f);
            row->add(makeTile(modes[r * 2], !tall));
            row->add(makeTile(modes[r * 2 + 1], !tall));
            root->add(row);
        }
        return root;
    }

    const Mode* mode = &modes[0];
    for (const auto& m : modes) if (s.toggleKind == m.key) mode = &m;
    const std::string tag = "action:" + std::to_string(mode->action);
    const float dia = h < 100.f ? 44.f : 48.f;
    auto badge = UiNode::box()->setSize(dia, dia)->setShrink(0.f)->setBg(mode->color, dia * 0.5f)
        ->setAlign(Align::Center)->setJustify(Justify::Center)
        ->add(iconNode(mode->icon, dia * 0.52f, p.onAccent, 2.f));
    if (w < 140.f && h < 100.f) return UiNode::col()->setHitTag(tag)->setAlign(Align::Center)->setJustify(Justify::Center)->add(badge);
    auto text = UiNode::col()->setGap(2.f);
    text->add(UiNode::label(mode->name, 15.5f, 700, p.textPrimary));
    text->add(UiNode::label(mode->hint, 12.f, 500, p.textSecondary));
    if (h < 100.f) return UiNode::row()->setHitTag(tag)->setPadXY(14.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->add(badge)->add(text->setGrow(1.f));

    auto root = UiNode::col()->setHitTag(tag)->setPad(16.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::row()->setAlign(Align::Start)->setJustify(Justify::SpaceBetween);
    top->add(badge);
    top->add(pillTag("快捷", p.pillBg, p.textSecondary, 10.5f));
    root->add(top);
    root->add(text);
    return root;
}

#include "skia_widgets_extended.inl"
#include "skia_widgets_macos.inl"

using Builder = Node (*)(const WidgetSnapshot&, const WidgetPalette&, float, float);

constexpr std::pair<std::wstring_view, Builder> kMacOSBuilders[] = {
    // 核心 16 款主力小组件
    {L"clock", macos_theme::buildClock},
    {L"calendar", macos_theme::buildCalendar},
    {L"todos", macos_theme::buildTodos},
    {L"focus", macos_theme::buildFocus},
    {L"weather", macos_theme::buildWeather},
    {L"lunarCalendar", macos_theme::buildLunarCalendar},
    {L"music", macos_theme::buildMusic},
    {L"vinylRecord", macos_theme::buildVinylRecord},
    {L"moonPhase", macos_theme::buildMoonPhase},
    {L"photoFrame", macos_theme::buildPhotoFrame},
    {L"quote", macos_theme::buildQuote},
    {L"system", macos_theme::buildSystem},
    {L"aiQuota", macos_theme::buildAiQuota},
    {L"wireless", macos_theme::buildWireless},
    {L"netSpeed", macos_theme::buildNetSpeed},
    {L"quickToggle", macos_theme::buildQuickToggle},
    // 扩展全量小组件（实现 54/54 + hydration 别名 100% 全覆盖）
    {L"analogClock", macos_theme::buildMinimalDialClock},
    {L"squareClock", macos_theme::buildSquareClock},
    {L"glassClock", macos_theme::buildLiquidGlassClock},
    {L"worldClock", macos_theme::buildWorldClock},
    {L"yearProgress", macos_theme::buildYearProgress},
    {L"uptime", macos_theme::buildUptime},
    {L"note", macos_theme::buildNote},
    {L"anniversary", macos_theme::buildAnniversary},
    {L"countdown", macos_theme::buildCountdown},
    {L"schedule", macos_theme::buildSchedule},
    {L"today", macos_theme::buildTodayUpNext},
    {L"miniCalendar", macos_theme::buildDateCard},
    {L"pomodoro", macos_theme::buildFocus},
    {L"focusStats", macos_theme::buildScreenTime},
    {L"screenTime", macos_theme::buildScreenTime},
    {L"activityRings", macos_theme::buildActivityRings},
    {L"habitTracker", macos_theme::buildHabitTracker},
    {L"waterGoal", macos_theme::buildWaterGoal},
    {L"hydration", macos_theme::buildWaterGoal},
    {L"whiteNoise", macos_theme::buildWhiteNoise},
    {L"daylight", macos_theme::buildDaylight},
    {L"weatherForecast", macos_theme::buildWeather},
    {L"battery", macos_theme::buildWireless},
    {L"storage", macos_theme::buildStorage},
    {L"systemPro", macos_theme::buildSystemPro},
    {L"cpuTemp", macos_theme::buildCpuTemp},
    {L"diskSpeed", macos_theme::buildDiskSpeed},
    {L"netQuality", macos_theme::buildNetQuality},
    {L"quickDock", macos_theme::buildQuickDock},
    {L"shortcuts", macos_theme::buildShortcuts},
    {L"launcher", macos_theme::buildLauncher},
    {L"appFolder", macos_theme::buildAppFolder},
    {L"volumeSlider", macos_theme::buildVolumeSlider},
    {L"clipboard", macos_theme::buildClipboard},
    {L"dropzone", macos_theme::buildDropzone},
    {L"polaroidMemories", macos_theme::buildPolaroidMemories},
    {L"aiAgentBoard", macos_theme::buildAiAgentBoard},
    {L"flipClock", macos_theme::buildCityDigitalClock},
    {L"declarative", macos_theme::buildDeclarative},
};

constexpr std::pair<std::wstring_view, Builder> kBuilders[] = {
    // 核心 16 款主力小组件
    {L"clock", buildClockWidget}, {L"calendar", buildCalendarWidget}, {L"todos", buildTodosWidget}, {L"focus", buildFocusWidget},
    {L"weather", buildWeatherWidget}, {L"lunarCalendar", buildLunarCalendarWidget}, {L"music", buildMusicWidget},
    {L"vinylRecord", buildVinylWidget}, {L"moonPhase", buildMoonPhaseWidget}, {L"photoFrame", buildPhotoFrameWidget},
    {L"quote", buildQuoteWidget}, {L"system", buildSystemWidget}, {L"aiQuota", buildAiQuotaWidget},
    {L"wireless", buildWirelessWidget}, {L"netSpeed", buildNetSpeedWidget}, {L"quickToggle", buildQuickToggleWidget},
    // 扩展 35 款全量原创 Skia+Yoga 小组件（实现 51/51 全覆盖）
    {L"analogClock", buildAnalogClockWidget}, {L"squareClock", buildSquareClockWidget}, {L"glassClock", macos_theme::buildLiquidGlassClock},
    {L"worldClock", buildWorldClockWidget}, {L"yearProgress", buildYearProgressWidget}, {L"uptime", buildUptimeWidget},
    {L"note", buildNoteWidget}, {L"anniversary", buildAnniversaryWidget}, {L"countdown", buildCountdownWidget},
    {L"schedule", buildScheduleWidget}, {L"today", buildTodayWidget}, {L"miniCalendar", buildMiniCalendarWidget},
    {L"pomodoro", buildPomodoroWidget}, {L"focusStats", buildFocusStatsWidget}, {L"screenTime", buildScreenTimeWidget},
    {L"activityRings", buildActivityRingsWidget}, {L"habitTracker", buildHabitTrackerWidget},
    {L"waterGoal", buildWaterWidget}, {L"hydration", buildWaterWidget},
    {L"whiteNoise", buildWhiteNoiseWidget}, {L"daylight", buildDaylightWidget}, {L"weatherForecast", buildWeatherForecastWidget},
    {L"battery", buildBatteryWidget}, {L"storage", buildStorageWidget}, {L"systemPro", buildSystemProWidget},
    {L"cpuTemp", buildCpuTempWidget}, {L"diskSpeed", buildDiskSpeedWidget}, {L"netQuality", buildNetQualityWidget},
    {L"quickDock", buildQuickDockWidget}, {L"shortcuts", buildShortcutsWidget}, {L"launcher", buildLauncherWidget},
    {L"appFolder", buildAppFolderWidget}, {L"volumeSlider", buildVolumeSliderWidget},
    {L"clipboard", buildClipboardWidget}, {L"dropzone", buildDropzoneWidget},
    {L"polaroidMemories", buildPolaroidMemoriesWidget}, {L"aiAgentBoard", buildAiAgentBoardWidget},
    {L"flipClock", buildFlipClockWidget}, {L"declarative", buildDeclarativeWidget},
};

constexpr bool allDefaultBuildersHaveMacOSVariant() noexcept {
    for (const auto& [name, _] : kBuilders) {
        bool found = false;
        for (const auto& [mName, mFn] : kMacOSBuilders) {
            if (mName == name && mFn != nullptr) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}
static_assert(allDefaultBuildersHaveMacOSVariant(),
              "Every widget kind in kBuilders must have an explicit macOS theme builder in kMacOSBuilders");

Builder findBuilder(std::wstring_view kind, bool macosTheme = false) noexcept {
    if (macosTheme) {
        for (const auto& [name, builder] : kMacOSBuilders) {
            if (name == kind) return builder;
        }
    }
    for (const auto& [name, builder] : kBuilders) {
        if (name == kind) return builder;
    }
    return nullptr;
}

} // namespace

bool isSkiaWidgetKind(std::wstring_view kind) noexcept {
    return findBuilder(kind) != nullptr;
}

bool renderSkiaWidget(
    float dipW,
    float dipH,
    float dpiScale,
    const WidgetSnapshot& snap,
    std::vector<uint8_t>& outBgra,
    uint32_t& outPxW,
    uint32_t& outPxH,
    std::vector<skia_ui::HitBox>* outHits) {
    const bool macosTheme = (snap.glassParams.widgetTheme == desktop_glass::WidgetTheme::MacOS);
    const Builder build = findBuilder(snap.kind, macosTheme);
    if (!build) return false;
    ShellStyle shell;
    const WidgetPalette palette = makePalette(snap, shell);
    const auto matKind = desktop_glass::parseMaterialKind(snap.material, snap.systemDark);
    if (snap.kind == L"glassClock" &&
        desktop_glass::materialNeedsBackdrop(matKind) &&
        !snap.systemHighContrast &&
        snap.clockFace != "rim" && snap.clockFace != "digitalRim") {
        // 无底框 3D 液态玻璃雕塑数字时钟直接悬浮于壁纸之上，跳过卡片外壳绘制
        shell.frameless = true;
    }
    shell.cornerRadius = desktop_glass::cornerRadiusForPreset(
        snap.glassParams.cornerPreset, dipW, dipH, snap.glassParams.widgetTheme);
    shell.cursorHighlight = snap.cursorHighlight;
    shell.stackSize = snap.stackSize;
    shell.stackIndex = snap.stackIndex;
    return renderWidgetTreeToBgra(dipW, dipH, dpiScale, shell, build(snap, palette, dipW, dipH), outBgra, outPxW, outPxH, outHits);
}

} // namespace island::skia_widgets
