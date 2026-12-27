#include "skia_widgets.h"
#include "desktop_widget_lunar.h"
#include "skia_widget_glyphs.h"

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
using glyphs::Icon;
using Node = std::shared_ptr<UiNode>;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kPad = 18.f;

struct WidgetPalette {
    bool dark = true;
    uint32_t textPrimary = 0u;
    uint32_t textSecondary = 0u;
    uint32_t textMuted = 0u;
    uint32_t divider = 0u;
    uint32_t pillBg = 0u;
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
    desktop_glass::detail::hslToRgb(h, std::clamp(s, 0.30f, 0.62f), dark ? 0.74f : 0.33f, r, g, b);
    return argb(0xFF, desktop_glass::detail::packRgb(r, g, b));
}

WidgetPalette makePalette(const WidgetSnapshot& snap, ShellStyle& shell) {
    using desktop_glass::WidgetMaterialKind;
    const auto material = desktop_glass::parseMaterialKind(snap.material, snap.systemDark);
    shell.material = material;
    shell.glassParams = snap.glassParams;
    shell.monet = snap.monet;
    shell.backdrop = snap.backdrop;
    shell.opacity = std::clamp(snap.opacity, 0.1f, 1.f);

    bool dark = true;
    switch (material) {
    case WidgetMaterialKind::SolidLight:
        dark = false;
        shell.solidBgTop = 0xFFFFFFFFu;
        shell.solidBgBot = 0xFFF7F7F9u;
        break;
    case WidgetMaterialKind::SolidDark:
        shell.solidBgTop = 0xFF2A2A2Du;
        shell.solidBgBot = 0xFF1C1C1Eu;
        break;
    case WidgetMaterialKind::ColorCard: {
        const auto card = desktop_glass::computeDynamicCardPalette(snap.kind, snap.weatherCode, snap.weatherIsDay);
        dark = !card.preferDarkText;
        shell.solidBgTop = argb(0xFF, card.topRgb);
        shell.solidBgBot = argb(0xFF, card.bottomRgb);
        break;
    }
    default:
        // 玻璃浮在壁纸上，前景深浅跟随壁纸而不是系统主题
        dark = !snap.monet.preferDarkText;
        break;
    }
    shell.darkSurface = dark;

    WidgetPalette p;
    p.dark = dark;
    const uint32_t ink = dark ? 0xFFFFFFu : 0x1C1C1Eu;
    p.textPrimary = argb(0xFF, ink);
    p.textSecondary = argbF(dark ? 0.72f : 0.66f, ink);
    p.textMuted = argbF(dark ? 0.52f : 0.50f, ink);
    p.divider = argbF(dark ? 0.18f : 0.14f, ink);
    p.pillBg = argbF(dark ? 0.16f : 0.09f, ink);
    p.trackBg = argbF(dark ? 0.24f : 0.16f, ink);
    if (material == WidgetMaterialKind::MonetFrost) {
        const uint32_t a = snap.monet.accentRgb;
        p.red = monetTone(a, 0.f, dark);
        p.blue = monetTone(a, -24.f, dark);
        p.green = monetTone(a, 14.f, dark);
        p.amber = monetTone(a, 34.f, dark);
        p.purple = monetTone(a, -46.f, dark);
        p.onAccent = dark ? 0xFF1C1C1Eu : 0xFFFFFFFFu;
        p.weather = {p.amber, p.amber, p.textPrimary, p.blue};
    } else {
        p.red = dark ? 0xFFFF453Au : 0xFFFF3B30u;
        p.blue = dark ? 0xFF0A84FFu : 0xFF007AFFu;
        p.green = dark ? 0xFF30D158u : 0xFF34C759u;
        p.amber = dark ? 0xFFFF9F0Au : 0xFFFF9500u;
        p.purple = dark ? 0xFFBF5AF2u : 0xFFAF52DEu;
        p.weather.cloud = dark ? 0xFFFFFFFFu : 0xFF6E7681u;
        p.weather.sun = dark ? 0xFFFFD60Au : 0xFFFFB800u;
        p.weather.moon = dark ? 0xFFFFE08Au : 0xFF8E7CC3u;
    }
    return p;
}

// ---------------- 通用部件 ----------------

std::string fmt2(int v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d", v);
    return buf;
}

std::string clockText(const SYSTEMTIME& t) {
    return std::to_string(t.wHour) + ":" + fmt2(t.wMinute);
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

sk_sp<SkImage> makeSkImage(const desktop_glass::BgraImage* img) {
    if (!img || !img->valid()) return nullptr;
    const SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(img->width), static_cast<int>(img->height),
        kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto data = SkData::MakeWithCopy(img->pixels.data(), img->pixels.size());
    return SkImages::RasterFromData(info, std::move(data), static_cast<size_t>(img->width) * 4u);
}

/// 等比铺满并居中裁切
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

Node iconNode(Icon icon, float size, uint32_t color, float weight = 1.8f) {
    return UiNode::custom(size, size, [=](SkCanvas& c, float x, float y, float w, float h) {
        glyphs::drawIcon(c, icon, x + w * 0.5f, y + h * 0.5f, size, color, weight);
    })->setShrink(0.f);
}

Node weatherNode(int code, bool day, float size, const WidgetPalette& p) {
    return UiNode::custom(size, size, [=, ink = p.weather](SkCanvas& c, float x, float y, float w, float h) {
        glyphs::drawWeather(c, code, day, x + w * 0.5f, y + h * 0.5f, size, ink);
    })->setShrink(0.f);
}

Node ringNode(float dia, float stroke, float frac, uint32_t color, uint32_t track, Icon icon, uint32_t ink) {
    return UiNode::custom(dia, dia, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f, r = (dia - stroke) * 0.5f;
        c.drawCircle(cx, cy, r, strokePaint(track, stroke));
        if (frac > 0.004f) {
            c.drawArc(SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r), -90.f, 360.f * std::min(frac, 1.f), false,
                      strokePaint(color, stroke));
        }
        glyphs::drawIcon(c, icon, cx, cy, dia * 0.42f, ink, 1.9f);
    })->setShrink(0.f);
}

Node roundButton(Icon icon, float dia, uint32_t bg, uint32_t fg, std::string tag) {
    return UiNode::box()->setSize(dia, dia)->setShrink(0.f)->setBg(bg, dia * 0.5f)
        ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(std::move(tag))
        ->add(iconNode(icon, dia * 0.5f, fg, 2.2f));
}

/// 没有数据时的统一占位
Node emptyState(Icon icon, const std::string& title, const std::string& hint, const WidgetPalette& p, float w) {
    auto root = UiNode::col()->setPad(kPad)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(6.f);
    root->add(iconNode(icon, 30.f, p.textSecondary, 1.6f)->setMargin(0.f, 0.f, 0.f, 4.f));
    root->add(UiNode::label(title, 14.f, 600, p.textPrimary, TextAlign::Center));
    if (w >= 260.f && !hint.empty()) root->add(UiNode::label(hint, 12.f, 400, p.textSecondary, TextAlign::Center));
    return root;
}

// ---------------- 时钟 ----------------

/// 圆角方形表盘在给定角度上的半径
float squareRadius(float angle, float half) {
    constexpr float n = 5.f;
    const float c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
    return half / std::pow(std::pow(c, n) + std::pow(s, n), 1.f / n);
}

void drawHands(SkCanvas& c, const SYSTEMTIME& t, float cx, float cy, float r, const WidgetPalette& p, uint32_t secondColor) {
    const float sec = static_cast<float>(t.wSecond);
    const float minute = t.wMinute + sec / 60.f;
    const float hour = t.wHour % 12 + minute / 60.f;
    const auto hand = [&](float turns, float from, float to, float width, uint32_t color) {
        const float a = turns * 2.f * kPi - kPi * 0.5f;
        c.drawLine(cx + std::cos(a) * from, cy + std::sin(a) * from,
                   cx + std::cos(a) * to, cy + std::sin(a) * to, strokePaint(color, width));
    };
    // 指针根部收细，末端加粗
    hand(hour / 12.f, 0.f, r * 0.20f, r * 0.045f, p.textPrimary);
    hand(hour / 12.f, r * 0.20f, r * 0.52f, r * 0.095f, p.textPrimary);
    hand(minute / 60.f, 0.f, r * 0.20f, r * 0.045f, p.textPrimary);
    hand(minute / 60.f, r * 0.20f, r * 0.84f, r * 0.095f, p.textPrimary);
    c.drawCircle(cx, cy, r * 0.070f, fillPaint(p.textPrimary));
    hand(sec / 60.f, -r * 0.16f, r * 0.90f, std::max(1.2f, r * 0.022f), secondColor);
    c.drawCircle(cx, cy, r * 0.048f, fillPaint(secondColor));
}

Node buildClockFace(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return UiNode::custom(w, h, [t = s.now, face = s.clockFace, p](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f, cy = y + bh * 0.5f;
        const float side = std::min(bw, bh);
        const bool square = face == "square" || face == "digitalRim";
        const bool minimal = face == "minimal" || side < 100.f;
        const float r = side * 0.5f - (square ? side * 0.075f : side * 0.105f);
        const int step = minimal ? 5 : 1;
        for (int i = 0; i < 60; i += step) {
            const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
            const bool major = i % 5 == 0;
            const float outer = square ? squareRadius(a, r) : r;
            const float length = minimal ? r * 0.24f : face == "digitalRim" ? r * 0.10f : major ? r * 0.14f : r * 0.085f;
            const float width = minimal ? r * 0.062f : major && face != "digitalRim" ? r * 0.036f : r * 0.022f;
            uint32_t color = major || minimal ? p.textPrimary : p.textMuted;
            if (face == "digitalRim") color = i <= t.wSecond ? p.textPrimary : p.trackBg;
            c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                       cx + std::cos(a) * (outer - length), cy + std::sin(a) * (outer - length), strokePaint(color, width));
        }
        if (face == "digitalRim") {
            const std::string text = clockText(t);
            const float size = std::min(r * 0.86f, r * 1.46f / measureLabel(text, 1.f, 700));
            drawLabel(c, text, cx, cy, size, 700, p.textPrimary, TextAlign::Center);
            return;
        }
        if (!minimal) {
            const int every = square ? 3 : 1;
            for (int n = every; n <= 12; n += every) {
                const float a = static_cast<float>(n) * kPi / 6.f - kPi * 0.5f;
                const float ring = square ? r * 0.68f : r * 0.725f;
                drawLabel(c, std::to_string(n), cx + std::cos(a) * ring, cy + std::sin(a) * ring,
                          square ? r * 0.27f : r * 0.175f, 600, p.textPrimary, TextAlign::Center);
            }
        }
        drawHands(c, t, cx, cy, r, p, square ? p.textPrimary : p.red);
    });
}

Node buildClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string date = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 " + weekdayZh(s.now.wDayOfWeek);
    const std::string time = clockText(s.now);
    if (h < 100.f && w >= 140.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setAlign(Align::Center)
            ->setJustify(w >= 260.f ? Justify::SpaceBetween : Justify::Center);
        root->add(UiNode::label(time, 38.f, 600, p.textPrimary)->setLineHeight(1.1f));
        if (w >= 260.f) root->add(UiNode::label(date, 15.f, 500, p.textSecondary, TextAlign::Right));
        return root;
    }
    if (w < 260.f || h >= 260.f) return buildClockFace(s, p, w, h);

    auto root = UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center);
    root->add(UiNode::label(date, 17.f, 500, p.textSecondary, TextAlign::Center)->setMargin(0.f, 0.f, 0.f, 2.f));
    const float size = std::min(94.f, (w - 72.f) / measureLabel(time, 1.f, 700));
    root->add(UiNode::custom(w - 40.f, size * 0.86f, [=, ink = p.textPrimary](SkCanvas& c, float x, float y, float bw, float bh) {
        drawLabel(c, time, x + bw * 0.5f, y + bh * 0.5f, size, 700, ink, TextAlign::Center);
    }));
    return root;
}

// ---------------- 日历 ----------------

int daysInMonth(int year, int month) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : kDays[std::clamp(month, 1, 12) - 1];
}

/// 月历网格；withLunar 时在日期下方标注农历
Node monthGrid(const SYSTEMTIME& now, const WidgetPalette& p, float w, float h, float fontSize, bool withLunar) {
    return UiNode::custom(w, h, [=](SkCanvas& c, float x, float y, float bw, float bh) {
        static constexpr const char* kHeads[7] = {"日", "一", "二", "三", "四", "五", "六"};
        const int first = ((now.wDayOfWeek - (now.wDay - 1)) % 7 + 7) % 7;
        const int total = daysInMonth(now.wYear, now.wMonth);
        const int weeks = (first + total + 6) / 7;
        const float cw = bw / 7.f;
        const float ch = bh / static_cast<float>(weeks + 1);
        for (int i = 0; i < 7; ++i) {
            drawLabel(c, kHeads[i], x + cw * (static_cast<float>(i) + 0.5f), y + ch * 0.5f, fontSize * 0.88f, 500, p.textSecondary, TextAlign::Center);
        }
        for (int day = 1; day <= total; ++day) {
            const int cell = first + day - 1;
            const int col = cell % 7;
            const float cx = x + cw * (static_cast<float>(col) + 0.5f);
            const float cy = y + ch * (static_cast<float>(cell / 7) + 1.5f);
            const bool today = day == now.wDay;
            const bool weekend = col == 0 || col == 6;
            if (today) c.drawCircle(cx, cy, std::min(ch * 0.5f, fontSize * (withLunar ? 1.32f : 0.95f)), fillPaint(p.red));
            const uint32_t ink = today ? p.onAccent : weekend ? p.textMuted : p.textPrimary;
            drawLabel(c, std::to_string(day), cx, withLunar ? cy - fontSize * 0.36f : cy, fontSize, 600, ink, TextAlign::Center);
            if (withLunar) {
                const auto lunar = desktop_astro::solarToLunar(now.wYear, now.wMonth, day);
                drawLabel(c, wideToUtf8(lunar.shortLabel), cx, cy + fontSize * 0.62f, fontSize * 0.62f, 400,
                          today ? p.onAccent : p.textMuted, TextAlign::Center);
            }
        }
    })->setShrink(0.f);
}

/// 「周四 12月」+ 大号日期 + 竖排农历
Node dateBlock(const WidgetSnapshot& s, const WidgetPalette& p, float headSize, float daySize) {
    auto block = UiNode::col()->setAlign(Align::Center)->setGap(daySize * 0.10f)->setShrink(0.f);
    auto head = UiNode::row()->setGap(headSize * 0.22f);
    head->add(UiNode::label(weekdayZh(s.now.wDayOfWeek), headSize, 600, p.red));
    head->add(UiNode::label(std::to_string(s.now.wMonth) + "月", headSize, 600, p.textSecondary));
    block->add(head);

    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::wstring column = lunar.monthName + lunar.dayName;
    const std::string day = std::to_string(s.now.wDay);
    const float dayW = measureLabel(day, daySize, 700);
    const float lunarSize = daySize * 0.205f;
    const float gap = daySize * 0.12f;
    block->add(UiNode::custom(dayW + gap + lunarSize, daySize * 0.92f,
        [=, ink = p.textPrimary](SkCanvas& c, float x, float y, float, float bh) {
            const float cy = y + bh * 0.5f;
            drawLabel(c, day, x, cy, daySize, 700, ink);
            const float step = lunarSize * 1.16f;
            float ty = cy - step * (static_cast<float>(column.size()) - 1.f) * 0.5f;
            for (const wchar_t ch : column) {
                drawLabel(c, wideToUtf8(std::wstring_view(&ch, 1)), x + dayW + gap + lunarSize * 0.5f, ty, lunarSize, 500, ink, TextAlign::Center);
                ty += step;
            }
        })->setShrink(0.f));
    return block;
}

Node buildCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(std::to_string(s.now.wDay), 38.f, 700, p.textPrimary)->setLineHeight(1.1f));
        if (w >= 140.f) {
            auto side = UiNode::col()->setGap(1.f);
            side->add(UiNode::label(weekdayZh(s.now.wDayOfWeek), 13.f, 600, p.red));
            side->add(UiNode::label(std::to_string(s.now.wMonth) + "月", 13.f, 600, p.textSecondary));
            root->add(side);
        }
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(26.f, 22.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(dateBlock(s, p, 18.f, 62.f));
        root->add(monthGrid(s.now, p, w - 52.f, h - 154.f, 14.f, false));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(kPad, 14.f)->setAlign(Align::Center)->setGap(12.f);
        root->add(UiNode::col()->setGrow(1.f)->setAlign(Align::Center)->add(dateBlock(s, p, 17.f, 60.f)));
        root->add(monthGrid(s.now, p, 170.f, h - 30.f, 11.f, false));
        return root;
    }
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(dateBlock(s, p, 19.f, 70.f));
}

Node buildLunarCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);
    const std::string year = wideToUtf8(lunar.gzYear + lunar.zodiac + L"年");
    const std::string month = std::to_string(s.now.wMonth) + "月";
    const std::string day = std::to_string(s.now.wDay);

    if (h < 100.f) {
        return UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label(lunarDay, 17.f, 600, p.textPrimary));
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(22.f, 20.f)->setJustify(Justify::SpaceBetween);
        auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        left->add(UiNode::label(month, 24.f, 700, p.red));
        left->add(UiNode::label(std::to_string(s.now.wYear), 15.f, 500, p.textSecondary));
        head->add(left);
        head->add(UiNode::label(year + " " + lunarDay, 14.f, 500, p.textSecondary, TextAlign::Right));
        root->add(head);
        root->add(monthGrid(s.now, p, w - 44.f, h - 84.f, 15.f, true));
        return root;
    }
    auto info = UiNode::col()->setJustify(Justify::Center)->setGap(2.f);
    info->add(UiNode::label(weekdayZh(s.now.wDayOfWeek) + " " + month, 14.f, 600, p.red));
    info->add(UiNode::label(day, 52.f, 700, p.textPrimary)->setLineHeight(1.08f));
    info->add(UiNode::label(lunarDay, 16.f, 600, p.textPrimary));
    info->add(UiNode::label(year, 12.f, 500, p.textSecondary));
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(kPad + 2.f, 14.f)->setAlign(Align::Center)->setGap(12.f);
        root->add(info->setGrow(1.f));
        root->add(monthGrid(s.now, p, 170.f, h - 30.f, 11.f, false));
        return root;
    }
    return info->setPad(kPad);
}

// ---------------- 待办 ----------------
Node buildTodosWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string count = std::to_string(s.todos.size());
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(count, 34.f, 700, p.amber)->setLineHeight(1.1f));
        if (w >= 140.f) {
            root->add(UiNode::label(w >= 260.f && !s.todos.empty() ? s.todos.front().title : "待办", 14.f, 500, p.textPrimary)
                ->setGrow(w >= 260.f ? 1.f : 0.f));
        }
        return root;
    }
    if (s.todos.empty()) return emptyState(Icon::Check, "全部完成", "今天没有待办事项", p, w);

    auto root = UiNode::col()->setPadXY(kPad, 14.f)->setGap(6.f);
    auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    head->add(UiNode::label("待办", 16.f, 700, p.amber));
    head->add(UiNode::label(count, 22.f, 700, p.textPrimary, TextAlign::Right)->setLineHeight(1.1f));
    root->add(head);

    const float rowH = h >= 260.f ? 34.f : 29.f;
    const auto capacity = static_cast<size_t>(std::max(1.f, (h - 62.f) / rowH));
    auto list = UiNode::col()->setGrow(1.f);
    for (size_t i = 0; i < std::min(s.todos.size(), capacity); ++i) {
        const auto& item = s.todos[i];
        if (i > 0) list->add(UiNode::divider(p.divider)->setWidth(w - 2.f * kPad - 27.f)->setAlignSelf(Align::End)->setHeight(0.5f));
        auto row = UiNode::row()->setHeight(rowH)->setAlign(Align::Center)->setGap(9.f)->setShrink(0.f);
        // 只有圆圈可点，避免拖动组件时误勾选
        auto check = UiNode::box()->setSize(26.f, rowH)->setMargin(-4.f, 0.f, -4.f, 0.f)->setShrink(0.f)
            ->setAlign(Align::Center)->setJustify(Justify::Center);
        if (!item.id.empty()) check->setHitTag("todo:" + item.id);
        check->add(UiNode::box()->setSize(16.f, 16.f)->setRadius(8.f)->setBorder(p.textMuted, 1.4f));
        row->add(check);
        row->add(UiNode::label(item.title, 13.f, 500, p.textPrimary)->setGrow(1.f));
        if (!item.timeText.empty() && w >= 260.f) {
            row->add(UiNode::label(item.timeText, 12.f, 500, p.textSecondary, TextAlign::Right)->setShrink(0.f));
        }
        list->add(row);
    }
    root->add(list);
    return root;
}

// ---------------- 专注计时 ----------------
Node buildFocusWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string clock = s.focusActive && !s.focusClock.empty() ? s.focusClock : fmt2(s.focusMinutes) + ":00";
    const float left = s.focusActive ? 1.f - std::clamp(s.focusProgress, 0.f, 1.f) : 0.f;
    const Icon icon = s.focusRunning ? Icon::Pause : Icon::Play;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(roundButton(icon, 40.f, p.red, p.onAccent, "action:6"));
        root->add(UiNode::label(clock, 28.f, 600, p.textPrimary)->setLineHeight(1.1f));
        root->add(roundButton(icon, 36.f, p.red, p.onAccent, "action:6"));
        return root;
    }
    const auto dial = [&](float dia, float font) {
        return UiNode::ring(dia, dia * 0.075f, left, p.red, p.trackBg, clock, font, p.textPrimary);
    };
    const auto buttons = [&](float dia) {
        auto row = UiNode::row()->setGap(10.f);
        row->add(roundButton(icon, dia, p.red, p.onAccent, "action:6"));
        if (s.focusActive) row->add(roundButton(Icon::Reset, dia, p.pillBg, p.textPrimary, "action:25"));
        return row;
    };
    const std::string status = s.focusActive ? s.focusPhase : std::to_string(s.focusMinutes) + " 分钟一轮";
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(24.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(dial(190.f, 40.f));
        root->add(UiNode::label(status, 14.f, 500, p.textSecondary, TextAlign::Center));
        root->add(buttons(40.f));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(26.f, 18.f)->setGap(22.f)->setAlign(Align::Center);
        root->add(dial(114.f, 25.f));
        auto side = UiNode::col()->setGrow(1.f)->setGap(4.f);
        auto title = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        title->add(iconNode(Icon::Timer, 18.f, p.amber, 2.f));
        title->add(UiNode::label("专注", 16.f, 600, p.textPrimary));
        side->add(title);
        side->add(UiNode::label(status, 13.f, 400, p.textSecondary, TextAlign::Left, 2));
        side->add(buttons(34.f)->setMargin(0.f, 8.f, 0.f, 0.f));
        root->add(side);
        return root;
    }
    auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(dial(94.f, 21.f));
    root->add(buttons(32.f));
    return root;
}

// ---------------- 天气 ----------------
std::string weatherText(int code, bool day) {
    if (code < 0) return "";
    if (code == 0) return day ? "晴" : "晴夜";
    if (code <= 2) return "少云";
    if (code == 3) return "多云";
    if (code == 45 || code == 48) return "有雾";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "有雪";
    if (code >= 95) return "雷雨";
    if (code >= 80) return "阵雨";
    return "有雨";
}

Node hourlyStrip(const WidgetSnapshot& s, const WidgetPalette& p) {
    auto row = UiNode::row()->setJustify(Justify::SpaceBetween);
    for (size_t i = 0; i < std::min<size_t>(s.weatherHourly.size(), 6u); ++i) {
        const auto& hour = s.weatherHourly[i];
        auto cell = UiNode::col()->setWidth(44.f)->setAlign(Align::Center)->setGap(3.f);
        cell->add(UiNode::label(hour.label, 11.f, 500, p.textSecondary, TextAlign::Center));
        cell->add(weatherNode(hour.code, hour.day, 20.f, p));
        cell->add(UiNode::label(std::to_string(hour.temp) + "°", 13.f, 600, p.textPrimary, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

Node dailyRow(const DailyForecast& day, int lowest, int highest, const WidgetPalette& p, float barW) {
    const float span = static_cast<float>(std::max(1, highest - lowest));
    const float from = static_cast<float>(day.low - lowest) / span;
    const float to = static_cast<float>(day.high - lowest) / span;
    auto row = UiNode::row()->setAlign(Align::Center)->setHeight(27.f);
    row->add(UiNode::label(day.label, 14.f, 600, p.textPrimary)->setWidth(48.f));
    row->add(weatherNode(day.code, true, 20.f, p));
    row->add(UiNode::label(std::to_string(day.low) + "°", 14.f, 500, p.textSecondary, TextAlign::Right)->setWidth(44.f));
    row->add(UiNode::spacer());
    // 整条渐变对应全部日期的温度范围，每行只露出当天的一段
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
    row->add(UiNode::label(std::to_string(day.high) + "°", 14.f, 600, p.textPrimary, TextAlign::Right)->setWidth(32.f));
    return row;
}

Node buildWeatherWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (!s.hasWeather) {
        if (h < 100.f) {
            return UiNode::row()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(8.f)
                ->add(iconNode(Icon::Sun, 22.f, p.textSecondary))
                ->add(w >= 140.f ? UiNode::label("暂无天气", 13.f, 500, p.textSecondary) : nullptr);
        }
        return emptyState(Icon::Sun, "暂无天气", s.weatherCity.empty() ? "在设置中选择城市" : "正在等待天气数据", p, w);
    }
    const std::string temp = std::to_string(s.weatherTemp) + "°";
    const std::string desc = weatherText(s.weatherCode, s.weatherIsDay);
    const std::string range = s.hasWeatherRange
        ? "最高" + std::to_string(s.weatherHigh) + "° 最低" + std::to_string(s.weatherLow) + "°" : std::string{};
    const auto place = [&] {
        auto row = UiNode::row()->setGap(3.f)->setAlign(Align::Center);
        row->add(UiNode::label(s.weatherCity, 15.f, 600, p.textPrimary));
        row->add(iconNode(Icon::Location, 11.f, p.textPrimary));
        return row;
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(weatherNode(s.weatherCode, s.weatherIsDay, 32.f, p));
        if (w >= 140.f) root->add(UiNode::label(temp, 34.f, 300, p.textPrimary)->setLineHeight(1.1f));
        if (w >= 260.f) {
            auto side = UiNode::col()->setGrow(1.f)->setAlign(Align::End);
            side->add(UiNode::label(s.weatherCity + " " + desc, 13.f, 600, p.textPrimary, TextAlign::Right));
            if (!range.empty()) side->add(UiNode::label(range, 12.f, 500, p.textSecondary, TextAlign::Right));
            root->add(side);
        }
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(kPad)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col();
        top->add(place());
        top->add(UiNode::label(temp, 44.f, 300, p.textPrimary)->setLineHeight(1.12f));
        root->add(top);
        auto foot = UiNode::col()->setGap(2.f);
        foot->add(weatherNode(s.weatherCode, s.weatherIsDay, 20.f, p));
        foot->add(UiNode::label(desc, 13.f, 600, p.textPrimary));
        if (!range.empty()) foot->add(UiNode::label(range, 12.f, 500, p.textPrimary));
        root->add(foot);
        return root;
    }

    auto header = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::End);
    auto left = UiNode::col();
    left->add(place());
    left->add(UiNode::label(temp, 44.f, 300, p.textPrimary)->setLineHeight(1.12f));
    header->add(left);
    auto right = UiNode::col()->setAlign(Align::End)->setGap(2.f)->setMargin(0.f, 0.f, 0.f, 5.f);
    right->add(weatherNode(s.weatherCode, s.weatherIsDay, 22.f, p));
    right->add(UiNode::label(desc, 13.f, 600, p.textPrimary, TextAlign::Right));
    if (!range.empty()) right->add(UiNode::label(range, 13.f, 600, p.textPrimary, TextAlign::Right));
    header->add(right);

    auto root = UiNode::col()->setPadXY(kPad + 2.f, 14.f)->setJustify(Justify::SpaceBetween);
    root->add(header);
    if (!s.weatherHourly.empty()) {
        if (h >= 260.f) root->add(UiNode::divider(p.divider));
        root->add(hourlyStrip(s, p));
    } else {
        // 天气源没有逐小时数据时只展示确有读数的项
        auto facts = UiNode::row()->setGap(18.f);
        if (s.weatherFeels != kMissing) facts->add(UiNode::label("体感 " + std::to_string(s.weatherFeels) + "°", 13.f, 500, p.textSecondary));
        if (s.weatherHumidity != kMissing) facts->add(UiNode::label("湿度 " + std::to_string(s.weatherHumidity) + "%", 13.f, 500, p.textSecondary));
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

// ---------------- 音乐 ----------------
Node albumArt(const WidgetSnapshot& s, float side, float radius) {
    return UiNode::custom(side, side, [img = makeSkImage(s.albumArt), radius](SkCanvas& c, float x, float y, float w, float h) {
        const SkRect box = SkRect::MakeXYWH(x, y, w, h);
        c.save();
        c.clipRRect(SkRRect::MakeRectXY(box, radius, radius), true);
        if (img) {
            drawImageCover(c, img, box);
        } else {
            SkColor4f colors[2] = {SkColor4f::FromColor(0xFFFB5C74u), SkColor4f::FromColor(0xFFFA233Bu)};
            SkPoint pts[2] = {{x, y}, {x, y + h}};
            SkPaint paint;
            paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(box, paint);
            glyphs::drawIcon(c, Icon::Note, x + w * 0.5f, y + h * 0.5f, w * 0.5f, 0xFFFFFFFFu);
        }
        c.restore();
    })->setShrink(0.f);
}

Node transportRow(const WidgetSnapshot& s, const WidgetPalette& p, float size, float gap) {
    auto row = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(gap);
    const auto button = [&](Icon icon, float side, const char* tag) {
        return UiNode::box()->setSize(size * 1.5f, size * 1.5f)->setShrink(0.f)->setAlign(Align::Center)
            ->setJustify(Justify::Center)->setHitTag(tag)->add(iconNode(icon, side, p.textPrimary));
    };
    row->add(button(Icon::Rewind, size, "action:18"));
    row->add(button(s.musicPlaying ? Icon::Pause : Icon::Play, size * 1.15f, "action:19"));
    row->add(button(Icon::Forward, size, "action:20"));
    return row;
}

Node playbackBar(const WidgetSnapshot& s, const WidgetPalette& p) {
    const bool known = s.musicDuration > 0.0;
    const double position = std::clamp(s.musicPosition, 0.0, std::max(0.0, s.musicDuration));
    auto col = UiNode::col()->setGap(4.f);
    col->add(UiNode::progressBar(5.f, known ? static_cast<float>(position / s.musicDuration) : 0.f, p.textPrimary, p.trackBg));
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
        if (w < 140.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(albumArt(s, w - 24.f, 14.f));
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

Node vinylDisc(const WidgetSnapshot& s, float size) {
    return UiNode::custom(size, size, [img = makeSkImage(s.albumArt), turn = static_cast<float>(std::fmod(s.musicPosition, 60.0) * 24.0)]
        (SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f, r = std::min(w, h) * 0.5f;
        c.drawCircle(cx, cy, r, fillPaint(0xFF141416u));
        for (float f = 0.94f; f > 0.48f; f -= 0.055f) c.drawCircle(cx, cy, r * f, strokePaint(0x14FFFFFFu, 0.7f));
        // 盘面上两道相对的扇形反光
        SkColor4f sheen[5] = {SkColor4f::FromColor(0x00FFFFFFu), SkColor4f::FromColor(0x38FFFFFFu), SkColor4f::FromColor(0x00FFFFFFu),
                              SkColor4f::FromColor(0x38FFFFFFu), SkColor4f::FromColor(0x00FFFFFFu)};
        const float stops[5] = {0.08f, 0.16f, 0.24f, 0.66f, 0.74f};
        SkPaint light;
        light.setAntiAlias(true);
        light.setShader(SkShaders::SweepGradient({cx, cy}, {{sheen, stops, SkTileMode::kClamp}, {}}));
        c.drawCircle(cx, cy, r, light);
        const float label = r * 0.42f;
        c.save();
        c.rotate(turn, cx, cy);
        c.clipPath(SkPath::Circle(cx, cy, label), true);
        if (img) drawImageCover(c, img, SkRect::MakeLTRB(cx - label, cy - label, cx + label, cy + label));
        else c.drawCircle(cx, cy, label, fillPaint(0xFFFA3B52u));
        c.restore();
        c.drawCircle(cx, cy, r * 0.05f, fillPaint(0xFFF2F2F7u));
    })->setShrink(0.f);
}

Node buildVinylWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.hasMusic ? s.musicTitle : "未在播放";
    const std::string artist = s.hasMusic ? s.musicArtist : "打开音乐应用开始聆听";
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(8.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(vinylDisc(s, h - 16.f)->setHitTag("action:19"));
        if (w >= 140.f) root->add(UiNode::label(title, 14.f, 600, p.textPrimary)->setGrow(1.f));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPad(kPad)->setGap(20.f)->setAlign(Align::Center);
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
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(vinylDisc(s, 134.f)->setHitTag("action:19"));
}

// ---------------- 月相 ----------------
Node moonDisc(float size, float phase) {
    return UiNode::custom(size, size, [phase](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f, r = std::min(w, h) * 0.5f;
        struct Crater { float x, y, r, a; };
        static constexpr Crater kMaria[] = {
            {-0.34f, -0.40f, 0.27f, 0.30f}, {0.16f, -0.36f, 0.20f, 0.30f}, {0.36f, -0.12f, 0.23f, 0.32f}, {0.62f, -0.26f, 0.11f, 0.30f},
            {-0.52f, -0.02f, 0.30f, 0.26f}, {-0.20f, 0.30f, 0.17f, 0.22f}, {0.52f, 0.14f, 0.14f, 0.24f}, {0.02f, -0.02f, 0.12f, 0.16f}};
        static constexpr Crater kRays[] = {
            {-0.10f, 0.70f, 0.065f, 0.55f}, {-0.30f, -0.10f, 0.050f, 0.50f}, {-0.62f, -0.16f, 0.035f, 0.45f}, {0.30f, 0.46f, 0.045f, 0.30f},
            {0.14f, 0.62f, 0.035f, 0.30f}, {0.46f, 0.52f, 0.050f, 0.26f}, {-0.36f, 0.56f, 0.040f, 0.28f}, {0.10f, -0.72f, 0.040f, 0.28f}};
        const auto disc = [&](uint32_t light, uint32_t edge, uint32_t sea, float strength) {
            SkColor4f colors[2] = {SkColor4f::FromColor(light), SkColor4f::FromColor(edge)};
            SkPaint base;
            base.setAntiAlias(true);
            base.setShader(SkShaders::RadialGradient({cx - r * 0.15f, cy - r * 0.15f}, r * 1.25f, {{colors, {}, SkTileMode::kClamp}, {}}));
            c.drawCircle(cx, cy, r, base);
            const auto spot = [&](const Crater& m, uint32_t rgb) {
                SkColor4f fade[3] = {SkColor4f::FromColor(argbF(m.a * strength, rgb)), SkColor4f::FromColor(argbF(m.a * strength * 0.8f, rgb)), SkColor4f::FromColor(argb(0, rgb))};
                SkPaint paint;
                paint.setAntiAlias(true);
                paint.setShader(SkShaders::RadialGradient({cx + m.x * r, cy + m.y * r}, m.r * r * 1.3f, {{fade, {}, SkTileMode::kClamp}, {}}));
                c.drawCircle(cx + m.x * r, cy + m.y * r, m.r * r * 1.3f, paint);
            };
            for (const auto& m : kMaria) spot(m, sea);
            for (const auto& m : kRays) spot(m, 0xFFFFFFu);
        };
        c.save();
        c.clipPath(SkPath::Circle(cx, cy, r), true);
        disc(0xFF3A3B40u, 0xFF242529u, 0x000000u, 0.7f);
        // 亮面由一条半圆弧和一条椭圆明暗界线围成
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
        disc(0xFFF4F1EAu, 0xFFB9B5ACu, 0x4B4A4Cu, 1.6f);
        c.restore();
    })->setShrink(0.f);
}

Node buildMoonPhaseWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto moon = desktop_astro::computeMoonPhase(s.now.wYear, s.now.wMonth, s.now.wDay, s.now.wHour, s.now.wMinute);
    const auto phase = static_cast<float>(moon.phaseFraction);
    const std::string name = wideToUtf8(moon.name);
    const std::string lit = "照明 " + percentText(static_cast<float>(moon.illumination * 100.0));
    if (h < 100.f) {
        auto root = UiNode::row()->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(moonDisc(h - 24.f, phase));
        if (w >= 140.f) root->add(UiNode::label(name, 16.f, 600, p.textPrimary));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        const int days = static_cast<int>(std::lround(moon.daysToFullMoon));
        auto root = UiNode::row()->setPadXY(26.f, kPad)->setGap(26.f)->setAlign(Align::Center);
        root->add(moonDisc(116.f, phase));
        auto side = UiNode::col()->setGrow(1.f)->setGap(3.f);
        side->add(UiNode::label(name, 24.f, 600, p.textPrimary));
        side->add(UiNode::label(lit, 14.f, 500, p.textSecondary));
        side->add(UiNode::label(days == 0 ? "今天满月" : "距满月 " + std::to_string(days) + " 天", 14.f, 500, p.textSecondary));
        root->add(side);
        return root;
    }
    const bool large = h >= 260.f;
    auto root = UiNode::col()->setPadXY(kPad, large ? 26.f : 14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(moonDisc(large ? 216.f : 100.f, phase));
    root->add(UiNode::label(name, large ? 24.f : 17.f, 600, p.textPrimary, TextAlign::Center));
    return root;
}

// ---------------- 相框与日签 ----------------
Node buildPhotoFrameWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto img = makeSkImage(s.photoImage);
    if (!img) {
        if (h < 100.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Photo, 28.f, p.textSecondary));
        return emptyState(Icon::Photo, "选择照片", "右键组件，设置照片文件夹", p, w);
    }
    const bool caption = !s.photoCaption.empty() && h >= 100.f;
    auto root = UiNode::custom(w, h, [img, caption](SkCanvas& c, float x, float y, float bw, float bh) {
        drawImageCover(c, img, SkRect::MakeXYWH(x, y, bw, bh));
        if (!caption) return;
        SkColor4f colors[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0x99000000u)};
        SkPoint pts[2] = {{x, y + bh * 0.6f}, {x, y + bh}};
        SkPaint paint;
        paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
        c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.6f, bw, bh * 0.4f), paint);
    });
    root->setJustify(Justify::End)->setPad(kPad);
    if (caption) root->add(UiNode::label(s.photoCaption, 14.f, 600, 0xFFFFFFFFu));
    return root;
}

Node buildQuoteWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string text = s.quoteText.empty() ? "保持热爱，奔赴山海。" : s.quoteText;
    if (h < 100.f) {
        return UiNode::row()->setPadXY(kPad, 0.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(w < 140.f ? iconNode(Icon::Quote, 28.f, p.textPrimary) : UiNode::label(text, 13.f, 500, p.textPrimary, TextAlign::Center, 2));
    }
    auto root = UiNode::col()->setPad(kPad + 2.f)->setJustify(Justify::SpaceBetween);
    root->add(iconNode(Icon::Quote, w >= 260.f ? 26.f : 22.f, p.amber)->setAlignSelf(Align::Start));
    const float size = h >= 260.f ? 24.f : w >= 260.f ? 18.f : 15.f;
    root->add(UiNode::label(text, size, 600, p.textPrimary, TextAlign::Left, h >= 260.f ? 6 : w >= 260.f ? 2 : 3)->setLineHeight(1.38f));
    root->add(UiNode::label(s.quoteAuthor.empty() ? std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日" : s.quoteAuthor,
                            12.f, 500, p.textSecondary));
    return root;
}

// ---------------- 系统、电量、额度与网速 ----------------
struct Gauge {
    Icon icon;
    std::string name;
    float pct;
    uint32_t color;
};

/// 圆环仪表阵列：中号一行四个，小号二乘二
Node gaugeGrid(const std::vector<Gauge>& items, const WidgetPalette& p, float w, float h, bool names) {
    const auto ring = [&](const Gauge& g, float dia) {
        return ringNode(dia, dia * 0.105f, std::max(0.f, g.pct) / 100.f, g.color, p.trackBg, g.icon, p.textPrimary);
    };
    const size_t limit = h < 100.f ? (w < 140.f ? 1u : w < 260.f ? 2u : 4u) : 4u;
    const size_t count = std::min(items.size(), limit);
    if (h < 100.f) {
        auto row = UiNode::row()->setPadXY(14.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        for (size_t i = 0; i < count; ++i) row->add(ring(items[i], 50.f));
        return row;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(14.f);
        for (size_t i = 0; i < count; i += 2) {
            auto row = UiNode::row()->setGap(14.f);
            row->add(ring(items[i], count > 2 ? 56.f : 60.f));
            if (i + 1 < count) row->add(ring(items[i + 1], count > 2 ? 56.f : 60.f));
            root->add(row);
        }
        return root;
    }
    auto row = UiNode::row()->setPadXY(kPad, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < count; ++i) {
        auto cell = UiNode::col()->setWidth(70.f)->setAlign(Align::Center)->setGap(1.f);
        cell->add(ring(items[i], 60.f)->setMargin(0.f, 0.f, 0.f, 6.f));
        cell->add(UiNode::label(percentText(items[i].pct), 17.f, 600, p.textPrimary, TextAlign::Center));
        if (names) cell->add(UiNode::label(items[i].name, 12.f, 500, p.textSecondary, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

Node buildSystemWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::vector<Gauge> items{
        {Icon::Cpu, "处理器", s.cpuPct, p.blue}, {Icon::Memory, "内存", s.memPct, p.green},
        {Icon::Gpu, "显卡", s.gpuPct, p.purple}, {Icon::Disk, "磁盘", s.diskPct, p.amber}};
    if (h < 260.f) return gaugeGrid(items, p, w, h, true);
    auto root = UiNode::col()->setPadXY(0.f, 24.f)->setGap(20.f);
    root->add(gaugeGrid(items, p, w, 160.f, true));
    auto chart = UiNode::col()->setGrow(1.f)->setPadXY(26.f, 0.f)->setGap(8.f);
    chart->add(UiNode::label("处理器占用", 13.f, 500, p.textSecondary));
    if (s.cpuHistory.size() >= 2) chart->add(UiNode::sparkline(s.cpuHistory, p.blue));
    else chart->add(UiNode::label("正在收集数据", 13.f, 400, p.textMuted));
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
        if (h < 100.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Headphones, 28.f, p.textSecondary));
        return emptyState(Icon::Headphones, "没有设备", "连接蓝牙设备后显示电量", p, w);
    }
    return gaugeGrid(items, p, w, h, true);
}

Node buildAiQuotaWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto level = [&](float pct) { return pct <= 10.f ? p.red : pct <= 30.f ? p.amber : p.green; };
    if (s.quotas.empty()) {
        if (h < 100.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Spark, 28.f, p.textSecondary));
        return emptyState(Icon::Spark, "没有额度数据", "在控制中心添加额度来源", p, w);
    }
    if (h < 100.f || (w < 260.f && h < 260.f)) {
        const auto& q = s.quotas.front();
        if (h < 100.f) {
            auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
            root->add(ringNode(48.f, 5.f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg, Icon::Spark, p.textPrimary));
            if (w >= 140.f) root->add(UiNode::label(percentText(q.remainingPct), 22.f, 600, p.textPrimary));
            return root;
        }
        auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::ring(88.f, 8.5f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg, percentText(q.remainingPct), 20.f, p.textPrimary));
        auto names = UiNode::col()->setAlign(Align::Center);
        names->add(UiNode::label(q.name, 14.f, 600, p.textPrimary, TextAlign::Center));
        names->add(UiNode::label(q.detail, 12.f, 500, p.textSecondary, TextAlign::Center));
        root->add(names);
        return root;
    }
    const size_t capacity = h >= 260.f ? 7u : 3u;
    auto root = UiNode::col()->setPadXY(kPad + 4.f, kPad)->setGap(h >= 260.f ? 16.f : 10.f)->setJustify(h >= 260.f ? Justify::Start : Justify::Center);
    for (size_t i = 0; i < std::min(s.quotas.size(), capacity); ++i) {
        const auto& q = s.quotas[i];
        auto row = UiNode::col()->setGap(5.f);
        auto top = UiNode::row()->setAlign(Align::Center)->setGap(6.f);
        top->add(UiNode::label(q.name, 14.f, 600, p.textPrimary));
        top->add(UiNode::label(q.detail, 12.f, 500, p.textSecondary)->setGrow(1.f));
        top->add(UiNode::label(percentText(q.remainingPct), 14.f, 600, p.textPrimary, TextAlign::Right)->setShrink(0.f));
        row->add(top);
        row->add(UiNode::progressBar(5.f, q.remainingPct / 100.f, level(q.remainingPct), p.trackBg));
        root->add(row);
    }
    return root;
}

Node buildNetSpeedWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto stat = [&](Icon icon, float value, uint32_t color, float size) {
        auto row = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        row->add(iconNode(icon, size * 0.9f, color, 2.6f));
        row->add(UiNode::label(rateText(value), size, 600, p.textPrimary));
        return row;
    };
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(kPad, 0.f)->setGap(16.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(iconNode(Icon::ArrowDown, 28.f, p.blue, 2.4f));
        root->add(stat(Icon::ArrowDown, s.netDownKbps, p.blue, 15.f));
        if (w >= 260.f) root->add(stat(Icon::ArrowUp, s.netUpKbps, p.green, 15.f));
        return root;
    }
    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPad(kPad + 2.f)->setGap(12.f);
    auto stats = wide ? UiNode::row()->setJustify(Justify::SpaceBetween) : UiNode::col()->setGap(4.f);
    stats->add(stat(Icon::ArrowDown, s.netDownKbps, p.blue, wide ? 21.f : 17.f));
    stats->add(stat(Icon::ArrowUp, s.netUpKbps, p.green, wide ? 21.f : 17.f));
    root->add(stats);
    if (s.netDownHistory.size() >= 2 && s.netUpHistory.size() >= 2) root->add(UiNode::sparkline(s.netDownHistory, p.blue, s.netUpHistory, p.green));
    else root->add(UiNode::label("正在收集数据", 13.f, 400, p.textMuted));
    return root;
}

// ---------------- 快捷开关 ----------------
Node buildQuickToggleWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    struct Mode { const char* key; Icon icon; const char* name; const char* hint; uint32_t color; int action; };
    const Mode modes[] = {
        {"wifi", Icon::Wifi, "Wi-Fi", "网络设置", p.blue, 16}, {"bluetooth", Icon::Bluetooth, "蓝牙", "设备连接", p.blue, 17},
        {"mute", Icon::Mute, "静音", "切换系统声音", p.red, 13}, {"focus", Icon::Timer, "专注", s.focusRunning ? "正在计时" : "开始计时", p.amber, 6},
        {"display", Icon::Sun, "显示", "亮度与色温", p.amber, 14}, {"power", Icon::Power, "电源", "睡眠与节能", p.green, 22}};
    const Mode* mode = &modes[0];
    for (const auto& m : modes) if (s.toggleKind == m.key) mode = &m;
    const std::string tag = "action:" + std::to_string(mode->action);
    const float dia = h < 100.f ? 46.f : 52.f;
    auto badge = UiNode::box()->setSize(dia, dia)->setShrink(0.f)->setBg(mode->color, dia * 0.5f)->setAlign(Align::Center)->setJustify(Justify::Center)
        ->add(iconNode(mode->icon, dia * 0.52f, p.onAccent, 2.f));
    if (w < 140.f && h < 100.f) return UiNode::col()->setHitTag(tag)->setAlign(Align::Center)->setJustify(Justify::Center)->add(badge);
    auto text = UiNode::col()->setGap(1.f);
    text->add(UiNode::label(mode->name, 16.f, 600, p.textPrimary));
    text->add(UiNode::label(mode->hint, 12.f, 500, p.textSecondary));
    if (h < 100.f) return UiNode::row()->setHitTag(tag)->setPadXY(15.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->add(badge)->add(text->setGrow(1.f));
    return UiNode::col()->setHitTag(tag)->setPad(kPad)->setJustify(Justify::SpaceBetween)->add(badge)->add(text);
}

using Builder = Node (*)(const WidgetSnapshot&, const WidgetPalette&, float, float);

constexpr std::pair<std::wstring_view, Builder> kBuilders[] = {
    {L"clock", buildClockWidget}, {L"calendar", buildCalendarWidget}, {L"todos", buildTodosWidget}, {L"focus", buildFocusWidget},
    {L"weather", buildWeatherWidget}, {L"lunarCalendar", buildLunarCalendarWidget}, {L"music", buildMusicWidget},
    {L"vinylRecord", buildVinylWidget}, {L"moonPhase", buildMoonPhaseWidget}, {L"photoFrame", buildPhotoFrameWidget},
    {L"quote", buildQuoteWidget}, {L"system", buildSystemWidget}, {L"aiQuota", buildAiQuotaWidget},
    {L"wireless", buildWirelessWidget}, {L"netSpeed", buildNetSpeedWidget}, {L"quickToggle", buildQuickToggleWidget},
};

Builder findBuilder(std::wstring_view kind) noexcept {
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
    const Builder build = findBuilder(snap.kind);
    if (!build) return false;
    ShellStyle shell;
    const WidgetPalette palette = makePalette(snap, shell);
    shell.cornerRadius = desktop_glass::cornerRadiusForPreset(snap.glassParams.cornerPreset, dipW, dipH);
    return renderWidgetTreeToBgra(dipW, dipH, dpiScale, shell, build(snap, palette, dipW, dipH), outBgra, outPxW, outPxH, outHits);
}

} // namespace island::skia_widgets
