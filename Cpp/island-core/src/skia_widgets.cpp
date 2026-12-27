#include "skia_widgets.h"
#include "desktop_widget_lunar.h"

#pragma warning(push, 0)
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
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
#include <ctime>
#include <string>

namespace island::skia_widgets {
namespace {

using namespace island::skia_ui;

constexpr float kPi = 3.14159265358979323846f;

/// 苹果级语义视觉令牌（随深浅与 5 档材质自适应，保证 >= 4.5:1 对比度）
struct WidgetPalette {
    bool dark = true;
    uint32_t textPrimary = 0xFFF5F5F7u;
    uint32_t textSecondary = 0xA8EBEBF5u;
    uint32_t textMuted = 0x6EEBEBF5u;
    uint32_t divider = 0x1AFFFFFFu;
    uint32_t pillBg = 0x1EFFFFFFu;
    uint32_t trackBg = 0x22FFFFFFu;
    uint32_t red = 0xFFFF453Au;
    uint32_t blue = 0xFF0A84FFu;
    uint32_t green = 0xFF30D158u;
    uint32_t amber = 0xFFFF9F0Au;
    uint32_t purple = 0xFFBF5AF2u;
    uint32_t cyan = 0xFF64D2FFu;
    uint32_t pink = 0xFFFF375Fu;
    uint32_t gold = 0xFFE5B869u;
};

WidgetPalette makePalette(const WidgetSnapshot& snap, ShellStyle& outShell) {
    const auto mat = desktop_glass::parseMaterialKind(snap.material, snap.systemDark);
    outShell.material = mat;
    outShell.glassParams = snap.glassParams;
    outShell.monet = snap.monet;
    outShell.backdrop = snap.backdrop;
    outShell.opacity = std::clamp(snap.opacity, 0.1f, 1.f);
    outShell.frameless = false;

    bool dark = true;
    if (mat == desktop_glass::WidgetMaterialKind::SolidLight) {
        dark = false;
        outShell.solidBgTop = 0xFFFFFFFFu;
        outShell.solidBgBot = 0xFFF6F6F9u;
    } else if (mat == desktop_glass::WidgetMaterialKind::SolidDark) {
        dark = true;
        outShell.solidBgTop = 0xFF1C1C1Fu;
        outShell.solidBgBot = 0xFF151518u;
    } else if (mat == desktop_glass::WidgetMaterialKind::ColorCard) {
        const auto dyn = desktop_glass::computeDynamicCardPalette(snap.kind, snap.weatherCode, snap.weatherIsDay);
        dark = !dyn.preferDarkText;
        outShell.solidBgTop = argb(0xFF, dyn.topRgb);
        outShell.solidBgBot = argb(0xFF, dyn.bottomRgb);
    } else {
        // LiquidGlass / MonetFrost：深色系统默认深空高级玻璃；浅色壁纸且非深色系统则切换浅色磨砂
        dark = snap.systemDark || !snap.monet.preferDarkText;
        if (snap.kind == L"moonPhase" || snap.kind == L"vinylRecord") dark = true;
    }
    outShell.darkSurface = dark;

    WidgetPalette p;
    p.dark = dark;
    if (dark) {
        p.textPrimary = 0xFFF5F5F7u;
        p.textSecondary = 0xB3EBEBF5u;
        p.textMuted = 0x78EBEBF5u;
        p.divider = 0x1EFFFFFFu;
        p.pillBg = 0x1FFFFFFFu;
        p.trackBg = 0x26FFFFFFu;
        p.red = 0xFFFF453Au;
        p.blue = 0xFF0A84FFu;
        p.green = 0xFF30D158u;
        p.amber = 0xFFFF9F0Au;
        p.purple = 0xFFBF5AF2u;
        p.cyan = 0xFF64D2FFu;
        p.pink = 0xFFFF375Fu;
        p.gold = 0xFFE5B869u;
    } else {
        p.textPrimary = 0xFF1C1C1Eu;
        p.textSecondary = 0xA81C1C1Eu;
        p.textMuted = 0x6E1C1C1Eu;
        p.divider = 0x16000000u;
        p.pillBg = 0x10000000u;
        p.trackBg = 0x18000000u;
        p.red = 0xFFFF3B30u;
        p.blue = 0xFF007AFFu;
        p.green = 0xFF34C759u;
        p.amber = 0xFFFF9500u;
        p.purple = 0xFFAF52DEu;
        p.cyan = 0xFF32ADE6u;
        p.pink = 0xFFFF2D55u;
        p.gold = 0xFFB87A14u;
    }
    return p;
}

std::string fmt2(int v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d", v);
    return buf;
}

std::string weekdayZh(int wday) {
    static constexpr const char* kDays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    return kDays[std::clamp(wday, 0, 6)];
}

std::string greetingZh(int hour) {
    if (hour < 6) return "夜深了";
    if (hour < 11) return "早安";
    if (hour < 14) return "午安";
    if (hour < 18) return "下午好";
    return "晚上好";
}

int daysInMonth(int year, int month) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int m = std::clamp(month, 1, 12);
    if (m == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) return 29;
    return kDays[m - 1];
}

int firstWeekdayOfMonth(int year, int month) noexcept {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = 1;
    std::mktime(&tm);
    return std::clamp(tm.tm_wday, 0, 6);
}

std::string formatRate(float kbps) {
    char buf[32]{};
    if (kbps >= 1024.f) {
        std::snprintf(buf, sizeof(buf), "%.1f MB/s", kbps / 1024.f);
    } else if (kbps >= 100.f) {
        std::snprintf(buf, sizeof(buf), "%.0f KB/s", kbps);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f KB/s", std::max(0.f, kbps));
    }
    return buf;
}

sk_sp<SkImage> makeSkImage(const desktop_glass::BgraImage* img) {
    if (!img || !img->valid()) return nullptr;
    const SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(img->width), static_cast<int>(img->height),
        kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto data = SkData::MakeWithCopy(img->pixels.data(), img->pixels.size());
    return SkImages::RasterFromData(info, std::move(data), static_cast<size_t>(img->width) * 4u);
}

// ---------------- 1. 时钟 (clock) ----------------
std::shared_ptr<UiNode> buildClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string hm = fmt2(s.now.wHour) + ":" + fmt2(s.now.wMinute);
    const std::string dateStr = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 " + weekdayZh(s.now.wDayOfWeek);
    const float dayFrac = std::clamp((s.now.wHour * 3600.f + s.now.wMinute * 60.f + s.now.wSecond) / 86400.f, 0.f, 1.f);
    const int dayPct = static_cast<int>(std::round(dayFrac * 100.f));

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(22.f, 18.f)->setGap(18.f)->setAlign(Align::Center);
        auto left = UiNode::col()->setGrow(1.1f)->setJustify(Justify::Center)->setGap(6.f);
        auto topRow = UiNode::row()->setAlign(Align::Center)->setGap(6.f);
        topRow->add(UiNode::box()->setSize(7.f, 7.f)->setBg(p.red, 3.5f));
        topRow->add(UiNode::label(dateStr, 12.f, 600, p.textSecondary));
        left->add(topRow);
        left->add(UiNode::label(hm, 50.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.06f));
        left->add(UiNode::label(greetingZh(s.now.wHour) + " · 今日已过 " + std::to_string(dayPct) + "%", 11.5f, 500, p.textMuted));
        root->add(left);

        root->add(UiNode::divider(p.divider, true)->setHeight(h - 44.f));

        auto right = UiNode::col()->setWidth(104.f)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(8.f);
        right->add(UiNode::ring(76.f, 7.f, dayFrac, p.red, p.trackBg, std::to_string(dayPct) + "%", 15.f, p.textPrimary));
        right->add(UiNode::label("今日进度", 11.5f, 500, p.textSecondary, TextAlign::Center));
        root->add(right);
        return root;
    }

    auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    head->add(UiNode::label(dateStr, 11.5f, 600, p.textSecondary));
    head->add(UiNode::box()->setSize(6.f, 6.f)->setBg(p.red, 3.f));
    root->add(head);

    root->add(UiNode::label(hm, 42.f, 700, p.textPrimary, TextAlign::Center, 1, true)->setLineHeight(1.08f));

    auto foot = UiNode::col()->setGap(5.f);
    auto meta = UiNode::row()->setJustify(Justify::SpaceBetween);
    meta->add(UiNode::label("今日进度", 10.5f, 500, p.textMuted));
    meta->add(UiNode::label(std::to_string(dayPct) + "%", 10.5f, 600, p.textSecondary, TextAlign::Right, 1, true));
    foot->add(meta);
    foot->add(UiNode::progressBar(5.f, dayFrac, p.red, p.trackBg));
    root->add(foot);
    return root;
}

// ---------------- 2. 日历 (calendar) ----------------
std::shared_ptr<UiNode> buildMiniMonthGrid(int year, int month, int today, const WidgetPalette& p, float cellW, float cellH) {
    auto grid = UiNode::col()->setGap(2.f)->setGrow(1.f);
    static constexpr const char* kHeads[7] = {"日", "一", "二", "三", "四", "五", "六"};
    auto hdr = UiNode::row()->setJustify(Justify::SpaceBetween);
    for (int i = 0; i < 7; ++i) {
        const uint32_t col = (i == 0 || i == 6) ? p.red : p.textMuted;
        hdr->add(UiNode::label(kHeads[i], 9.5f, 600, col, TextAlign::Center)->setWidth(cellW));
    }
    grid->add(hdr);

    const int firstW = firstWeekdayOfMonth(year, month);
    const int totalD = daysInMonth(year, month);
    int day = 1;
    for (int r = 0; r < 6 && day <= totalD; ++r) {
        auto row = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        for (int c = 0; c < 7; ++c) {
            if ((r == 0 && c < firstW) || day > totalD) {
                row->add(UiNode::box()->setSize(cellW, cellH));
            } else {
                const bool isToday = (day == today);
                auto cell = UiNode::box()->setSize(cellW, cellH)->setJustify(Justify::Center)->setAlign(Align::Center);
                if (isToday) {
                    cell->setBg(p.red, cellH * 0.5f);
                    cell->add(UiNode::label(std::to_string(day), 10.f, 700, 0xFFFFFFFFu, TextAlign::Center, 1, true));
                } else {
                    const uint32_t col = (c == 0 || c == 6) ? p.textMuted : p.textPrimary;
                    cell->add(UiNode::label(std::to_string(day), 10.f, 500, col, TextAlign::Center, 1, true));
                }
                row->add(cell);
                ++day;
            }
        }
        grid->add(row);
    }
    return grid;
}

std::shared_ptr<UiNode> buildCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string monWeek = std::to_string(s.now.wMonth) + "月 · " + weekdayZh(s.now.wDayOfWeek);
    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(16.f);
        auto left = UiNode::col()->setWidth(116.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(2.f);
        top->add(UiNode::label(monWeek, 12.f, 700, p.red));
        top->add(UiNode::label(std::to_string(s.now.wDay), 44.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.04f));
        left->add(top);

        auto evCol = UiNode::col()->setGap(4.f);
        if (s.todos.empty()) {
            evCol->add(UiNode::label("今日暂无待办", 11.f, 500, p.textMuted));
        } else {
            const size_t lim = std::min<size_t>(s.todos.size(), h >= 260.f ? 4u : 2u);
            for (size_t i = 0; i < lim; ++i) {
                auto er = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
                er->add(UiNode::box()->setSize(2.5f, 11.f)->setBg(i == 0 ? p.blue : p.amber, 1.25f));
                er->add(UiNode::label(s.todos[i].title, 10.5f, 500, p.textSecondary)->setGrow(1.f));
                evCol->add(er);
            }
        }
        left->add(evCol);
        root->add(left);

        root->add(UiNode::divider(p.divider, true)->setHeight(h - 32.f));
        root->add(buildMiniMonthGrid(s.now.wYear, s.now.wMonth, s.now.wDay, p, 22.f, h >= 260.f ? 28.f : 17.5f));
        return root;
    }

    auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(2.f);
    top->add(UiNode::label(monWeek, 12.f, 700, p.red));
    top->add(UiNode::label(std::to_string(s.now.wDay), 46.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.04f));
    root->add(top);

    if (s.todos.empty()) {
        root->add(UiNode::label("今日暂无待办", 11.5f, 500, p.textMuted));
    } else {
        auto ev = UiNode::row()->setGap(6.f)->setAlign(Align::Center)->setBg(p.pillBg, 8.f)->setPadXY(8.f, 5.f);
        ev->add(UiNode::box()->setSize(3.f, 12.f)->setBg(p.blue, 1.5f));
        ev->add(UiNode::label(s.todos.front().title, 11.f, 500, p.textPrimary)->setGrow(1.f));
        root->add(ev);
    }
    return root;
}

// ---------------- 3. 待办 (todos) ----------------
std::shared_ptr<UiNode> buildTodosWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setGap(8.f);
    auto header = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto titleRow = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    titleRow->add(UiNode::box()->setSize(8.f, 8.f)->setBg(p.green, 4.f));
    titleRow->add(UiNode::label("今日待办", 13.f, 700, p.textPrimary));
    header->add(titleRow);
    header->add(UiNode::box()->setBg(p.pillBg, 9.f)->setPadXY(8.f, 2.5f)
        ->add(UiNode::label(std::to_string(s.todos.size()) + " 项", 10.5f, 600, p.textSecondary, TextAlign::Center, 1, true)));
    root->add(header);
    root->add(UiNode::divider(p.divider));

    if (s.todos.empty()) {
        auto empty = UiNode::col()->setGrow(1.f)->setJustify(Justify::Center)->setAlign(Align::Center)->setGap(8.f);
        auto checkBadge = UiNode::custom(30.f, 30.f, [green = p.green](SkCanvas& c, float x, float y, float bw, float bh) {
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(argbF(0.20f, green));
            c.drawCircle(x + bw * 0.5f, y + bh * 0.5f, bw * 0.5f, bg);
            SkPaint ck;
            ck.setAntiAlias(true);
            ck.setStyle(SkPaint::kStroke_Style);
            ck.setStrokeWidth(2.4f);
            ck.setStrokeCap(SkPaint::kRound_Cap);
            ck.setStrokeJoin(SkPaint::kRound_Join);
            ck.setColor(green);
            SkPathBuilder pb;
            pb.moveTo(x + bw * 0.30f, y + bh * 0.52f);
            pb.lineTo(x + bw * 0.45f, y + bh * 0.66f);
            pb.lineTo(x + bw * 0.72f, y + bh * 0.36f);
            c.drawPath(pb.detach(), ck);
        });
        empty->add(checkBadge);
        empty->add(UiNode::label("今日待办已全部完成", 12.f, 500, p.textSecondary, TextAlign::Center));
        root->add(empty);
        return root;
    }

    const size_t maxRows = (h >= 260.f) ? 7u : 3u;
    const size_t count = std::min(s.todos.size(), maxRows);
    auto list = UiNode::col()->setGap(5.f)->setGrow(1.f);
    for (size_t i = 0; i < count; ++i) {
        const auto& item = s.todos[i];
        auto row = UiNode::row()->setAlign(Align::Center)->setGap(9.f)->setPadXY(6.f, 4.f)->setBg(i == 0 ? p.pillBg : 0u, 8.f);
        if (!item.id.empty()) row->setHitTag("todo:" + item.id);
        row->add(UiNode::box()->setSize(14.f, 14.f)->setRadius(7.f)->setBorder(i == 0 ? p.blue : p.textMuted, 1.5f));
        row->add(UiNode::label(item.title, 12.5f, 500, p.textPrimary)->setGrow(1.f));
        if (!item.timeText.empty() && w >= 240.f) {
            row->add(UiNode::label(item.timeText, 11.f, 500, p.textMuted, TextAlign::Right, 1, true));
        }
        list->add(row);
    }
    root->add(list);
    return root;
}

// ---------------- 4. 专注计时 (focus) ----------------
std::shared_ptr<UiNode> buildFocusWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    const int rem = std::max(0, s.focusRemainingSec);
    const int tot = std::max(1, s.focusTotalSec);
    const float frac = std::clamp(1.f - static_cast<float>(rem) / static_cast<float>(tot), 0.f, 1.f);
    const std::string clockStr = fmt2(rem / 60) + ":" + fmt2(rem % 60);
    const uint32_t accent = s.focusRunning ? p.amber : p.blue;

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(22.f, 18.f)->setGap(20.f)->setAlign(Align::Center);
        root->add(UiNode::ring(108.f, 8.f, s.focusRunning ? std::max(0.04f, frac) : 1.f, accent, p.trackBg, clockStr, 22.f, p.textPrimary));

        auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::Center)->setGap(8.f);
        right->add(UiNode::label("专注计时", 15.f, 700, p.textPrimary));
        right->add(UiNode::label(s.focusPhase, 11.5f, 500, p.textSecondary));
        auto btns = UiNode::row()->setGap(8.f);
        btns->add(UiNode::box()->setBg(accent, 14.f)->setPadXY(18.f, 6.f)->setHitTag("focus:toggle")
            ->add(UiNode::label(s.focusRunning ? "暂停" : "开始专注", 12.f, 600, 0xFFFFFFFFu, TextAlign::Center)));
        btns->add(UiNode::box()->setBg(p.pillBg, 14.f)->setPadXY(12.f, 6.f)->setHitTag("focus:reset")
            ->add(UiNode::label("重置", 12.f, 500, p.textSecondary, TextAlign::Center)));
        right->add(btns);
        root->add(right);
        return root;
    }

    auto root = UiNode::col()->setPad(14.f)->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    root->add(UiNode::ring(98.f, 7.f, s.focusRunning ? std::max(0.04f, frac) : 1.f, accent, p.trackBg, clockStr, 20.f, p.textPrimary));
    root->add(UiNode::box()->setBg(accent, 12.f)->setPadXY(18.f, 4.5f)->setHitTag("focus:toggle")
        ->add(UiNode::label(s.focusRunning ? "暂停" : "开始", 11.5f, 600, 0xFFFFFFFFu, TextAlign::Center)));
    return root;
}

// ---------------- 5. 天气 (weather) ----------------
std::shared_ptr<UiNode> makeWeatherGlyph(int code, bool isDay, float size, uint32_t sunCol, uint32_t cloudCol) {
    return UiNode::custom(size, size, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        const bool rainy = code >= 51;
        const bool cloudy = code >= 2;
        if (!cloudy || code == 2) {
            SkPaint sp;
            sp.setAntiAlias(true);
            sp.setColor(isDay ? sunCol : 0xFFE5E7FFu);
            const float sx = cloudy ? cx + w * 0.14f : cx;
            const float sy = cloudy ? cy - h * 0.12f : cy;
            const float sr = w * (cloudy ? 0.22f : 0.28f);
            c.drawCircle(sx, sy, sr, sp);
            if (isDay && !cloudy) {
                sp.setStyle(SkPaint::kStroke_Style);
                sp.setStrokeWidth(2.f);
                sp.setStrokeCap(SkPaint::kRound_Cap);
                for (int i = 0; i < 8; ++i) {
                    const float a = static_cast<float>(i) * (kPi * 0.25f);
                    c.drawLine(sx + std::cos(a) * (sr + 3.f), sy + std::sin(a) * (sr + 3.f),
                               sx + std::cos(a) * (sr + 6.5f), sy + std::sin(a) * (sr + 6.5f), sp);
                }
            }
        }
        if (cloudy) {
            SkPaint cp;
            cp.setAntiAlias(true);
            cp.setColor(cloudCol);
            c.drawCircle(cx - w * 0.14f, cy + h * 0.08f, w * 0.22f, cp);
            c.drawCircle(cx + w * 0.08f, cy + h * 0.02f, w * 0.25f, cp);
            c.drawCircle(cx + w * 0.24f, cy + h * 0.12f, w * 0.16f, cp);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx - w * 0.34f, cy + h * 0.08f, w * 0.68f, h * 0.22f), h * 0.11f, h * 0.11f), cp);
        }
        if (rainy) {
            SkPaint rp;
            rp.setAntiAlias(true);
            rp.setStrokeWidth(2.f);
            rp.setStrokeCap(SkPaint::kRound_Cap);
            rp.setColor(0xFF64D2FFu);
            for (int i = -1; i <= 1; ++i) {
                const float rx = cx + i * w * 0.18f;
                c.drawLine(rx, cy + h * 0.34f, rx - 2.f, cy + h * 0.46f, rp);
            }
        }
    });
}

std::shared_ptr<UiNode> buildWeatherWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto leftTop = UiNode::col()->setGap(2.f);
    leftTop->add(UiNode::label(s.weatherCity, 13.f, 700, p.textPrimary));
    leftTop->add(UiNode::label(std::to_string(s.weatherTemp) + "°", 42.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.04f));
    top->add(leftTop);

    auto rightTop = UiNode::col()->setAlign(Align::End)->setGap(4.f);
    rightTop->add(makeWeatherGlyph(s.weatherCode, s.weatherIsDay, 34.f, p.amber, p.dark ? 0xE6FFFFFFu : 0xFF6B7280u));
    rightTop->add(UiNode::label(s.weatherDesc, 12.f, 600, p.textSecondary, TextAlign::Right));
    top->add(rightTop);
    root->add(top);

    auto foot = UiNode::col()->setGap(6.f);
    // 苹果天气渐变高低温条
    auto rangeBar = UiNode::custom(w >= 260.f ? 304.f : 128.f, 5.f, [](SkCanvas& c, float x, float y, float bw, float bh) {
        SkColor4f cols[3] = {SkColor4f::FromColor(0xFF64D2FFu), SkColor4f::FromColor(0xFFFFD60Au), SkColor4f::FromColor(0xFFFF9F0Au)};
        SkPoint pts[2] = {{x, y}, {x + bw, y}};
        SkPaint gp;
        gp.setAntiAlias(true);
        gp.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), bh * 0.5f, bh * 0.5f), gp);
    })->setWidthPct(100.f);
    foot->add(rangeBar);

    auto stats = UiNode::row()->setJustify(Justify::SpaceBetween);
    stats->add(UiNode::label("最高 " + std::to_string(s.weatherHigh) + "°  最低 " + std::to_string(s.weatherLow) + "°", 11.f, 500, p.textSecondary, TextAlign::Left, 1, true));
    if (w >= 260.f) {
        stats->add(UiNode::label("体感 " + std::to_string(s.weatherFeels) + "° · 湿度 " + std::to_string(s.weatherHumidity) + "%", 11.f, 500, p.textMuted, TextAlign::Right, 1, true));
    }
    foot->add(stats);
    root->add(foot);
    return root;
}

// ---------------- 6. 公农历月历 (lunarCalendar) ----------------
std::shared_ptr<UiNode> buildLunarCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);
    const std::string lunarFull = wideToUtf8(lunar.gzYear + L"年(" + lunar.zodiac + L") " + lunar.monthName + lunar.dayName);
    const std::string term = wideToUtf8(lunar.shortLabel);

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(16.f);
        auto left = UiNode::col()->setWidth(116.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(4.f);
        auto badge = UiNode::box()->setBg(argbF(0.18f, p.red), 6.f)->setPadXY(7.f, 2.f)->setAlignSelf(Align::Start);
        badge->add(UiNode::label(term.empty() ? "农历" : term, 10.5f, 700, p.red));
        top->add(badge);
        top->add(UiNode::label(std::to_string(s.now.wDay), 44.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.04f));
        top->add(UiNode::label(lunarDay, 13.f, 600, p.gold));
        left->add(top);
        left->add(UiNode::label(lunarFull, 10.5f, 500, p.textMuted, TextAlign::Left, 2));
        root->add(left);

        root->add(UiNode::divider(p.divider, true)->setHeight(h - 32.f));
        root->add(buildMiniMonthGrid(s.now.wYear, s.now.wMonth, s.now.wDay, p, 22.f, h >= 260.f ? 28.f : 17.5f));
        return root;
    }

    auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    top->add(UiNode::label(std::to_string(s.now.wMonth) + "月 " + weekdayZh(s.now.wDayOfWeek), 11.5f, 600, p.red));
    if (!term.empty()) {
        top->add(UiNode::box()->setBg(argbF(0.18f, p.red), 5.f)->setPadXY(5.f, 1.5f)->add(UiNode::label(term, 10.f, 700, p.red)));
    }
    root->add(top);
    root->add(UiNode::label(std::to_string(s.now.wDay), 44.f, 700, p.textPrimary, TextAlign::Left, 1, true)->setLineHeight(1.04f));
    root->add(UiNode::label(lunarFull, 11.f, 500, p.gold, TextAlign::Left, 2));
    return root;
}

// ---------------- 7. 音乐 (music) ----------------
std::shared_ptr<UiNode> makeAlbumArtNode(const WidgetSnapshot& s, float side, float radius) {
    sk_sp<SkImage> img = makeSkImage(s.albumArt);
    return UiNode::custom(side, side, [img, radius](SkCanvas& c, float x, float y, float w, float h) {
        const SkRRect rr = SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, w, h), radius, radius);
        c.save();
        c.clipRRect(rr, true);
        if (img) {
            SkPaint ip;
            c.drawImageRect(img, SkRect::MakeXYWH(x, y, w, h), SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), &ip);
        } else {
            // 高级深空唱片极光默认封面
            SkColor4f cols[3] = {
                SkColor4f::FromColor(0xFF28345Eu),
                SkColor4f::FromColor(0xFF1A1E34u),
                SkColor4f::FromColor(0xFF331D38u),
            };
            SkPoint pts[2] = {{x, y}, {x + w, y + h}};
            SkPaint gp;
            gp.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y, w, h), gp);
            SkPaint glow;
            glow.setAntiAlias(true);
            SkColor4f gCols[2] = {SkColor4f::FromColor(0x48FF5C8Du), SkColor4f::FromColor(0x00FF5C8Du)};
            glow.setShader(SkShaders::RadialGradient({x + w * 0.78f, y + h * 0.24f}, w * 0.62f, {{gCols, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y, w, h), glow);
            SkPaint ring;
            ring.setAntiAlias(true);
            ring.setStyle(SkPaint::kStroke_Style);
            ring.setStrokeWidth(1.f);
            ring.setColor(0x22FFFFFFu);
            c.drawCircle(x + w * 0.5f, y + h * 0.5f, w * 0.34f, ring);
            SkPaint np;
            np.setAntiAlias(true);
            np.setColor(0xD8FFFFFFu);
            c.drawCircle(x + w * 0.43f, y + h * 0.61f, w * 0.095f, np);
            np.setStyle(SkPaint::kStroke_Style);
            np.setStrokeWidth(2.4f);
            np.setStrokeCap(SkPaint::kRound_Cap);
            c.drawLine(x + w * 0.51f, y + h * 0.59f, x + w * 0.51f, y + h * 0.30f, np);
            c.drawLine(x + w * 0.51f, y + h * 0.30f, x + w * 0.66f, y + h * 0.35f, np);
        }
        c.restore();
        SkPaint bp;
        bp.setAntiAlias(true);
        bp.setStyle(SkPaint::kStroke_Style);
        bp.setStrokeWidth(1.f);
        bp.setColor(0x2EFFFFFFu);
        c.drawRRect(rr, bp);
    });
}

std::shared_ptr<UiNode> makeEqBars(bool playing, uint32_t color) {
    return UiNode::custom(24.f, 16.f, [playing, color](SkCanvas& c, float x, float y, float /*w*/, float h) {
        static constexpr float kRatios[4] = {0.48f, 0.92f, 0.64f, 0.38f};
        SkPaint p;
        p.setAntiAlias(true);
        p.setColor(color);
        for (int i = 0; i < 4; ++i) {
            const float bh = std::max(3.f, h * (playing ? kRatios[i] : 0.28f));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x + i * 5.5f, y + (h - bh) * 0.5f, 3.f, bh), 1.5f, 1.5f), p);
        }
    });
}

std::shared_ptr<UiNode> buildMusicWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    const std::string title = s.hasMusic && !s.musicTitle.empty() ? s.musicTitle : "等待音乐播放";
    const std::string artist = s.hasMusic && !s.musicArtist.empty() ? s.musicArtist : "打开播放器自动同步";

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 18.f)->setGap(16.f)->setAlign(Align::Center);
        root->add(makeAlbumArtNode(s, 108.f, 16.f));

        auto right = UiNode::col()->setGrow(1.f)->setHeight(112.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(3.f);
        auto tRow = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center)->setGap(6.f);
        tRow->add(UiNode::label(title, 15.f, 700, p.textPrimary)->setGrow(1.f));
        tRow->add(makeEqBars(s.musicPlaying, p.pink));
        top->add(tRow);
        top->add(UiNode::label(artist, 12.f, 500, p.textSecondary));
        if (!s.musicLyric.empty()) {
            top->add(UiNode::label(s.musicLyric, 11.f, 500, p.gold));
        }
        right->add(top);

        right->add(UiNode::progressBar(4.f, s.hasMusic ? s.musicProgress : 0.f, p.pink, p.trackBg));

        // 精简播控图标行
        auto ctrls = UiNode::custom(160.f, 28.f, [playing = s.musicPlaying, ink = p.textPrimary](SkCanvas& c, float x, float y, float bw, float bh) {
            const float cy = y + bh * 0.5f;
            const float cx = x + bw * 0.5f;
            SkPaint pt;
            pt.setAntiAlias(true);
            pt.setColor(ink);
            // 上一首
            {
                const float px = cx - 44.f;
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(px - 7.f, cy - 6.f, 2.2f, 12.f), 1.f, 1.f), pt);
                SkPathBuilder pb;
                pb.moveTo(px + 5.f, cy - 6.f); pb.lineTo(px - 4.f, cy); pb.lineTo(px + 5.f, cy + 6.f); pb.close();
                c.drawPath(pb.detach(), pt);
            }
            // 播放/暂停
            if (playing) {
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx - 5.5f, cy - 8.f, 3.8f, 16.f), 1.6f, 1.6f), pt);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx + 1.7f, cy - 8.f, 3.8f, 16.f), 1.6f, 1.6f), pt);
            } else {
                SkPathBuilder pb;
                pb.moveTo(cx - 5.f, cy - 8.f); pb.lineTo(cx + 8.f, cy); pb.lineTo(cx - 5.f, cy + 8.f); pb.close();
                c.drawPath(pb.detach(), pt);
            }
            // 下一首
            {
                const float nx = cx + 44.f;
                SkPathBuilder pb;
                pb.moveTo(nx - 5.f, cy - 6.f); pb.lineTo(nx + 4.f, cy); pb.lineTo(nx - 5.f, cy + 6.f); pb.close();
                c.drawPath(pb.detach(), pt);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(nx + 4.8f, cy - 6.f, 2.2f, 12.f), 1.f, 1.f), pt);
            }
        })->setWidthPct(100.f);
        right->add(ctrls);
        root->add(right);
        return root;
    }

    auto root = UiNode::col()->setPad(15.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    top->add(makeAlbumArtNode(s, 54.f, 12.f));
    top->add(makeEqBars(s.musicPlaying, p.pink));
    root->add(top);

    auto meta = UiNode::col()->setGap(2.f);
    meta->add(UiNode::label(title, 13.5f, 700, p.textPrimary));
    meta->add(UiNode::label(artist, 11.f, 500, p.textSecondary));
    root->add(meta);

    root->add(UiNode::progressBar(4.f, s.hasMusic ? s.musicProgress : 0.f, p.pink, p.trackBg));
    return root;
}

// ---------------- 8. 黑胶唱片 (vinylRecord) ----------------
std::shared_ptr<UiNode> makeVinylDisc(const WidgetSnapshot& s, float size) {
    sk_sp<SkImage> img = makeSkImage(s.albumArt);
    return UiNode::custom(size, size, [img, playing = s.musicPlaying](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.46f, cy = y + h * 0.52f;
        const float r = std::min(w, h) * 0.44f;
        // 黑胶底盘与高光渐变
        SkColor4f dCols[3] = {SkColor4f::FromColor(0xFF191B22u), SkColor4f::FromColor(0xFF0A0B0Eu), SkColor4f::FromColor(0xFF232630u)};
        SkPoint pts[2] = {{cx - r, cy - r}, {cx + r, cy + r}};
        SkPaint dp;
        dp.setAntiAlias(true);
        dp.setShader(SkShaders::LinearGradient(pts, {{dCols, {}, SkTileMode::kClamp}, {}}));
        c.drawCircle(cx, cy, r, dp);

        // 同心沟槽反光细纹
        SkPaint gr;
        gr.setAntiAlias(true);
        gr.setStyle(SkPaint::kStroke_Style);
        gr.setStrokeWidth(0.8f);
        for (float f : {0.88f, 0.76f, 0.64f, 0.52f}) {
            gr.setColor(0x1EFFFFFFu);
            c.drawCircle(cx, cy, r * f, gr);
        }

        // 居中圆形专辑贴标
        const float labelR = r * 0.38f;
        c.save();
        SkPath clip = SkPath::Circle(cx, cy, labelR);
        c.clipPath(clip, true);
        if (img) {
            SkPaint ip;
            c.drawImageRect(img, SkRect::MakeXYWH(cx - labelR, cy - labelR, labelR * 2.f, labelR * 2.f), SkSamplingOptions(SkFilterMode::kLinear), &ip);
        } else {
            SkPaint lp;
            lp.setAntiAlias(true);
            lp.setColor(0xFFE5B869u);
            c.drawCircle(cx, cy, labelR, lp);
        }
        c.restore();

        // 中心金属轴孔
        SkPaint hole;
        hole.setAntiAlias(true);
        hole.setColor(0xFF0D0E12u);
        c.drawCircle(cx, cy, r * 0.09f, hole);

        // 右上金属精密唱臂
        const float pivotX = x + w * 0.88f, pivotY = y + h * 0.16f;
        const float tipX = playing ? cx + r * 0.55f : x + w * 0.84f;
        const float tipY = playing ? cy + r * 0.44f : y + h * 0.64f;
        SkPaint arm;
        arm.setAntiAlias(true);
        arm.setStyle(SkPaint::kStroke_Style);
        arm.setStrokeWidth(2.4f);
        arm.setStrokeCap(SkPaint::kRound_Cap);
        arm.setColor(0xFFD0D4DCu);
        c.drawLine(pivotX, pivotY, tipX, tipY, arm);
        SkPaint piv;
        piv.setAntiAlias(true);
        piv.setColor(0xFFA0A6B4u);
        c.drawCircle(pivotX, pivotY, 4.5f, piv);
    });
}

std::shared_ptr<UiNode> buildVinylWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    const std::string title = s.hasMusic && !s.musicTitle.empty() ? s.musicTitle : "黑胶唱机";
    const std::string artist = s.hasMusic && !s.musicArtist.empty() ? s.musicArtist : "等待播放音乐";

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 14.f)->setGap(16.f)->setAlign(Align::Center);
        root->add(makeVinylDisc(s, 126.f));
        auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::Center)->setGap(6.f);
        right->add(UiNode::label("VINYL HI-FI", 10.f, 700, p.gold));
        right->add(UiNode::label(title, 16.f, 700, p.textPrimary));
        right->add(UiNode::label(artist, 12.f, 500, p.textSecondary));
        right->add(UiNode::progressBar(4.f, s.hasMusic ? s.musicProgress : 0.35f, p.gold, p.trackBg));
        root->add(right);
        return root;
    }

    auto root = UiNode::col()->setPad(12.f)->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    root->add(makeVinylDisc(s, 96.f));
    root->add(UiNode::label(title, 12.f, 600, p.textPrimary, TextAlign::Center));
    return root;
}

// ---------------- 9. 实时月相 (moonPhase) ----------------
std::shared_ptr<UiNode> buildMoonPhaseWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    // 简化天文朔望月周期计算（基准新月 2000-01-06 18:14 UTC）
    std::tm tm{};
    tm.tm_year = s.now.wYear - 1900;
    tm.tm_mon = s.now.wMonth - 1;
    tm.tm_mday = s.now.wDay;
    tm.tm_hour = s.now.wHour;
    const double days = std::difftime(std::mktime(&tm), 947182440) / 86400.0;
    constexpr double kSynodic = 29.53058867;
    double age = std::fmod(days, kSynodic);
    if (age < 0) age += kSynodic;
    const float phase = static_cast<float>(age / kSynodic); // 0=新月, 0.5=满月
    const float illum = 0.5f * (1.f - std::cos(phase * 2.f * kPi));
    const int illumPct = static_cast<int>(std::round(illum * 100.f));

    std::string phaseName = "盈凸月";
    if (phase < 0.03f || phase > 0.97f) phaseName = "新月";
    else if (phase < 0.22f) phaseName = "蛾眉月";
    else if (phase < 0.28f) phaseName = "上弦月";
    else if (phase < 0.47f) phaseName = "盈凸月";
    else if (phase < 0.53f) phaseName = "满月";
    else if (phase < 0.72f) phaseName = "亏凸月";
    else if (phase < 0.78f) phaseName = "下弦月";
    else phaseName = "残月";

    auto moonOrb = UiNode::custom(w >= 260.f ? 96.f : 76.f, w >= 260.f ? 96.f : 76.f, [phase](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f, cy = y + bh * 0.5f, r = std::min(bw, bh) * 0.42f;
        // 柔和月晕
        SkPaint halo;
        halo.setAntiAlias(true);
        halo.setColor(0x1AE5D8B8u);
        c.drawCircle(cx, cy, r * 1.18f, halo);
        // 暗面底球
        SkPaint darkP;
        darkP.setAntiAlias(true);
        darkP.setColor(0xFF202432u);
        c.drawCircle(cx, cy, r, darkP);
        // 亮面精确明暗交界线
        c.save();
        c.clipPath(SkPath::Circle(cx, cy, r), true);
        SkPaint litP;
        litP.setAntiAlias(true);
        SkColor4f mCols[2] = {SkColor4f::FromColor(0xFFF6EFE0u), SkColor4f::FromColor(0xFFD6CBB4u)};
        SkPoint pts[2] = {{cx - r, cy - r}, {cx + r, cy + r}};
        litP.setShader(SkShaders::LinearGradient(pts, {{mCols, {}, SkTileMode::kClamp}, {}}));
        const bool waxing = phase < 0.5f;
        const float k = std::cos(phase * 2.f * kPi);
        // 亮半球
        c.drawRect(SkRect::MakeXYWH(waxing ? cx : cx - r, cy - r, r, r * 2.f), litP);
        // 椭圆补片决定盈亏弧
        const float rx = std::abs(k) * r;
        const bool fillLit = (waxing && k < 0.f) || (!waxing && k < 0.f);
        c.drawOval(SkRect::MakeXYWH(cx - rx, cy - r, rx * 2.f, r * 2.f), fillLit ? litP : darkP);
        // 微弱环形山质感
        SkPaint cr;
        cr.setAntiAlias(true);
        cr.setColor(0x182A2E3Cu);
        c.drawCircle(cx + r * 0.22f, cy - r * 0.18f, r * 0.16f, cr);
        c.drawCircle(cx - r * 0.20f, cy + r * 0.24f, r * 0.12f, cr);
        c.drawCircle(cx + r * 0.10f, cy + r * 0.32f, r * 0.08f, cr);
        c.restore();
    });

    if (w >= 260.f) {
        auto root = UiNode::row()->setPadXY(22.f, 18.f)->setGap(20.f)->setAlign(Align::Center);
        root->add(moonOrb);
        auto right = UiNode::col()->setGrow(1.f)->setGap(5.f);
        right->add(UiNode::label("实时月相", 11.f, 600, p.gold));
        right->add(UiNode::label(phaseName, 22.f, 700, p.textPrimary));
        right->add(UiNode::label("照明度 " + std::to_string(illumPct) + "%  ·  月龄 " + std::to_string(static_cast<int>(std::round(age))) + " 天", 12.f, 500, p.textSecondary, TextAlign::Left, 1, true));
        root->add(right);
        return root;
    }

    auto root = UiNode::col()->setPad(14.f)->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    root->add(moonOrb);
    auto meta = UiNode::col()->setAlign(Align::Center)->setGap(2.f);
    meta->add(UiNode::label(phaseName, 14.f, 700, p.textPrimary, TextAlign::Center));
    meta->add(UiNode::label("照明度 " + std::to_string(illumPct) + "%", 11.f, 500, p.textSecondary, TextAlign::Center, 1, true));
    root->add(meta);
    return root;
}

// ---------------- 10. 桌面相框 (photoFrame) ----------------
std::shared_ptr<UiNode> buildPhotoFrameWidget(const WidgetSnapshot& s, const WidgetPalette& /*p*/, float w, float h) {
    sk_sp<SkImage> img = makeSkImage(s.photoImage);
    const std::string caption = !s.photoCaption.empty()
        ? s.photoCaption
        : (fmt2(s.now.wMonth) + "." + fmt2(s.now.wDay) + "  " + fmt2(s.now.wHour) + ":" + fmt2(s.now.wMinute));
    const std::string subTag = img ? "精选相册" : "桌面相框";

    // 使用 Custom 作为底图容器，并通过 Yoga 子节点叠加高清晰摄影水印文字（复用 DirectWrite 字体管线）
    auto root = UiNode::custom(w, h, [img](SkCanvas& c, float x, float y, float bw, float bh) {
        if (img) {
            // Center-crop 等比满帧铺满
            const float iw = static_cast<float>(img->width());
            const float ih = static_cast<float>(img->height());
            const float sc = std::max(bw / std::max(1.f, iw), bh / std::max(1.f, ih));
            const float dw = iw * sc, dh = ih * sc;
            SkPaint ip;
            c.drawImageRect(img, SkRect::MakeXYWH(x + (bw - dw) * 0.5f, y + (bh - dh) * 0.5f, dw, dh),
                            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), &ip);
        } else {
            // 极简摄影暗调极光暮色壁画占位（渐变景深 + 柔和散景光晕）
            SkColor4f cols[3] = {
                SkColor4f::FromColor(0xFF0E1729u),
                SkColor4f::FromColor(0xFF1D2C4Cu),
                SkColor4f::FromColor(0xFF31223Eu),
            };
            SkPoint pts[2] = {{x, y}, {x + bw, y + bh}};
            SkPaint gp;
            gp.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), gp);

            // 暖金径向散景主光晕
            SkPaint glow1;
            glow1.setAntiAlias(true);
            SkColor4f g1[2] = {SkColor4f::FromColor(0x66F2C17Du), SkColor4f::FromColor(0x00F2C17Du)};
            glow1.setShader(SkShaders::RadialGradient({x + bw * 0.74f, y + bh * 0.28f}, std::min(bw, bh) * 0.55f, {{g1, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), glow1);

            // 冰蓝极光柔雾
            SkPaint glow2;
            glow2.setAntiAlias(true);
            SkColor4f g2[2] = {SkColor4f::FromColor(0x4564D2FFu), SkColor4f::FromColor(0x0064D2FFu)};
            glow2.setShader(SkShaders::RadialGradient({x + bw * 0.24f, y + bh * 0.42f}, std::min(bw, bh) * 0.58f, {{g2, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), glow2);

            // 右上角极简取景框角标
            SkPaint cam;
            cam.setAntiAlias(true);
            cam.setStyle(SkPaint::kStroke_Style);
            cam.setStrokeWidth(1.3f);
            cam.setColor(0x66FFFFFFu);
            c.drawCircle(x + bw - 22.f, y + 22.f, 6.5f, cam);
            SkPaint dot;
            dot.setAntiAlias(true);
            dot.setColor(0xA8FFFFFFu);
            c.drawCircle(x + bw - 22.f, y + 22.f, 2.2f, dot);
        }
        // 底部柔和电影暗角遮罩，确保白色摄影水印高对比度可读
        SkColor4f vCols[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0xB805070Cu)};
        SkPoint vPts[2] = {{x, y + bh * 0.48f}, {x, y + bh}};
        SkPaint vp;
        vp.setShader(SkShaders::LinearGradient(vPts, {{vCols, {}, SkTileMode::kClamp}, {}}));
        c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.48f, bw, bh * 0.52f), vp);
    });
    root->setJustify(Justify::End)->setPadXY(14.f, 12.f)->setGap(2.f);
    root->add(UiNode::label(subTag, 10.f, 600, 0xB8E5C48Bu));
    root->add(UiNode::label(caption, 12.5f, 600, 0xF5FFFFFFu, TextAlign::Left, 1, true));
    return root;
}

// ---------------- 11. 杂志日签 (quote) ----------------
std::shared_ptr<UiNode> buildQuoteWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    const std::string text = !s.quoteText.empty() ? s.quoteText : "保持热爱，奔赴山海；把每一刻微小专注都留在桌面上。";
    const std::string author = !s.quoteAuthor.empty() ? s.quoteAuthor : "今日杂志日签";
    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setJustify(Justify::SpaceBetween);
    root->add(UiNode::label("“", 28.f, 700, p.gold)->setSerif(true)->setLineHeight(0.85f));
    root->add(UiNode::label(text, w >= 260.f ? 14.5f : 12.5f, 500, p.textPrimary, TextAlign::Left, 3)->setSerif(true)->setLineHeight(1.36f));
    auto foot = UiNode::col()->setGap(6.f);
    foot->add(UiNode::divider(p.divider));
    auto meta = UiNode::row()->setJustify(Justify::SpaceBetween);
    meta->add(UiNode::label(std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日", 10.5f, 500, p.textMuted));
    meta->add(UiNode::label("— " + author, 10.5f, 600, p.textSecondary, TextAlign::Right));
    foot->add(meta);
    root->add(foot);
    return root;
}

// ---------------- 12. 系统状态 (system) ----------------
std::shared_ptr<UiNode> buildSystemWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label("系统性能", 13.f, 700, p.textPrimary));
    head->add(UiNode::box()->setBg(argbF(0.18f, p.green), 8.f)->setPadXY(7.f, 2.f)
        ->add(UiNode::label("实时", 10.f, 600, p.green)));
    root->add(head);

    auto rings = UiNode::row()->setJustify(Justify::SpaceAround)->setAlign(Align::Center);
    auto addMetric = [&](const char* name, float pct, uint32_t col, float dia) {
        auto c = UiNode::col()->setAlign(Align::Center)->setGap(4.f);
        c->add(UiNode::ring(dia, 5.5f, std::clamp(pct / 100.f, 0.f, 1.f), col, p.trackBg, std::to_string(static_cast<int>(std::round(pct))) + "%", 11.5f, p.textPrimary));
        c->add(UiNode::label(name, 10.5f, 600, p.textSecondary, TextAlign::Center));
        rings->add(c);
    };
    const float dia = w >= 260.f ? 62.f : 52.f;
    addMetric("CPU", s.cpuPct, p.cyan, dia);
    addMetric("内存", s.memPct, p.purple, dia);
    if (w >= 260.f) {
        addMetric("GPU", s.gpuPct, p.amber, dia);
        addMetric("磁盘", s.diskPct, p.green, dia);
    }
    root->add(rings);

    if (w >= 260.f) {
        std::vector<float> hist = s.cpuHistory;
        if (hist.size() < 2) hist = {18.f, 24.f, 21.f, 32.f, 28.f, 36.f, 25.f, s.cpuPct};
        root->add(UiNode::sparkline(std::move(hist), p.cyan)->setHeight(24.f)->setWidthPct(100.f));
    } else {
        root->add(UiNode::label("GPU " + std::to_string(static_cast<int>(std::round(s.gpuPct))) + "%  ·  磁盘 " + std::to_string(static_cast<int>(std::round(s.diskPct))) + "%", 10.5f, 500, p.textMuted, TextAlign::Center, 1, true));
    }
    return root;
}

// ---------------- 13. AI 额度监控 (aiQuota) ----------------
std::shared_ptr<UiNode> buildAiQuotaWidget(const WidgetSnapshot& s, const WidgetPalette& p, float /*w*/, float h) {
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setGap(8.f);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label("AI 额度监控", 13.f, 700, p.textPrimary));
    std::vector<QuotaEntry> rows = s.quotas;
    if (rows.empty()) {
        rows = {
            {"Claude", "5h 窗口", 78.f, 0xFFE5B869u},
            {"Codex", "5h 窗口", 64.f, 0xFF30D158u},
            {"Gemini", "日配额", 92.f, 0xFF0A84FFu},
        };
    }
    head->add(UiNode::label(std::to_string(rows.size()) + " 源", 11.f, 600, p.textMuted, TextAlign::Right, 1, true));
    root->add(head);
    root->add(UiNode::divider(p.divider));

    const size_t maxR = h >= 260.f ? 6u : 3u;
    const size_t n = std::min(rows.size(), maxR);
    auto list = UiNode::col()->setGap(9.f)->setGrow(1.f)->setJustify(Justify::Center);
    for (size_t i = 0; i < n; ++i) {
        const auto& q = rows[i];
        auto item = UiNode::col()->setGap(4.f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        auto left = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        left->add(UiNode::box()->setSize(7.f, 7.f)->setBg(argb(0xFF, q.colorRgb), 3.5f));
        left->add(UiNode::label(q.name, 12.f, 600, p.textPrimary));
        top->add(left);
        top->add(UiNode::label(std::to_string(static_cast<int>(std::round(q.remainingPct))) + "%", 11.5f, 700, p.textSecondary, TextAlign::Right, 1, true));
        item->add(top);
        item->add(UiNode::progressBar(4.5f, std::clamp(q.remainingPct / 100.f, 0.f, 1.f), argb(0xFF, q.colorRgb), p.trackBg));
        list->add(item);
    }
    root->add(list);
    return root;
}

// ---------------- 14. 无线设备电量 (wireless) ----------------
std::shared_ptr<UiNode> buildWirelessWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    std::vector<DeviceBatteryEntry> devs = s.devices;
    if (devs.empty()) {
        devs = {{"本机", 86, true}, {"无线耳机", 74, false}, {"无线鼠标", 52, false}, {"无线键盘", 91, false}};
    }
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    root->add(UiNode::label("设备电量", 12.5f, 700, p.textPrimary));

    auto makeCell = [&](const DeviceBatteryEntry& d, float dia) {
        const int pct = std::clamp(d.percent, 0, 100);
        const uint32_t col = d.charging ? p.green : (pct <= 20 ? p.red : (pct <= 45 ? p.amber : p.green));
        auto c = UiNode::col()->setAlign(Align::Center)->setGap(4.f)->setGrow(1.f);
        c->add(UiNode::ring(dia, 5.f, static_cast<float>(pct) / 100.f, col, p.trackBg, std::to_string(pct), 12.5f, p.textPrimary));
        c->add(UiNode::label(d.name, 10.5f, 500, p.textSecondary, TextAlign::Center));
        return c;
    };

    if (w >= 260.f) {
        auto row = UiNode::row()->setJustify(Justify::SpaceAround)->setAlign(Align::Center)->setGrow(1.f);
        for (size_t i = 0; i < std::min<size_t>(devs.size(), 4u); ++i) {
            row->add(makeCell(devs[i], 64.f));
        }
        root->add(row);
    } else {
        auto r1 = UiNode::row()->setJustify(Justify::SpaceAround);
        auto r2 = UiNode::row()->setJustify(Justify::SpaceAround);
        for (size_t i = 0; i < std::min<size_t>(devs.size(), 4u); ++i) {
            (i < 2 ? r1 : r2)->add(makeCell(devs[i], 44.f));
        }
        root->add(r1);
        if (devs.size() > 2) root->add(r2);
    }
    return root;
}

// ---------------- 15. 实时网速 (netSpeed) ----------------
std::shared_ptr<UiNode> buildNetSpeedWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween)->setGap(8.f);
    auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    top->add(UiNode::label("实时网速", 13.f, 700, p.textPrimary));
    top->add(UiNode::label("吞吐监控", 10.5f, 500, p.textMuted));
    root->add(top);

    auto metrics = w >= 260.f ? UiNode::row()->setGap(18.f) : UiNode::col()->setGap(4.f);
    auto mkStat = [&](const char* tag, float val, uint32_t col) {
        auto box = UiNode::col()->setGrow(1.f)->setGap(1.f);
        box->add(UiNode::label(tag, 10.5f, 600, col));
        box->add(UiNode::label(formatRate(val), w >= 260.f ? 20.f : 16.f, 700, p.textPrimary, TextAlign::Left, 1, true));
        return box;
    };
    metrics->add(mkStat("↓ 下载", s.netDownKbps, p.cyan));
    metrics->add(mkStat("↑ 上传", s.netUpKbps, p.amber));
    root->add(metrics);

    std::vector<float> downH = s.netDownHistory;
    std::vector<float> upH = s.netUpHistory;
    if (downH.size() < 2) {
        const float baseD = std::max(240.f, s.netDownKbps);
        downH = {baseD * 0.48f, baseD * 0.66f, baseD * 0.55f, baseD * 0.84f, baseD * 0.72f, baseD * 0.96f, baseD * 0.78f, baseD * 0.88f};
    }
    if (upH.size() < 2) {
        const float baseU = std::max(60.f, std::min(s.netUpKbps > 0.f ? s.netUpKbps : 180.f, std::max(240.f, s.netDownKbps) * 0.42f));
        upH = {baseU * 0.52f, baseU * 0.74f, baseU * 0.60f, baseU * 0.88f, baseU * 0.68f, baseU * 0.92f, baseU * 0.70f, baseU * 0.80f};
    }
    root->add(UiNode::sparkline(std::move(downH), p.cyan, std::move(upH), p.amber)->setHeight(w >= 260.f ? 46.f : 28.f)->setWidthPct(100.f));
    return root;
}

// ---------------- 16. 极简微件开关 (quickToggle) ----------------
std::shared_ptr<UiNode> makeToggleGlyph(const std::string& id, bool active, uint32_t fg) {
    return UiNode::custom(24.f, 24.f, [id, active, fg](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        SkPaint st;
        st.setAntiAlias(true);
        st.setStyle(SkPaint::kStroke_Style);
        st.setStrokeWidth(1.8f);
        st.setStrokeCap(SkPaint::kRound_Cap);
        st.setStrokeJoin(SkPaint::kRound_Join);
        st.setColor(fg);

        if (id == "mute" || id == "audio") {
            // 精密扬声器 + 声波弧
            SkPathBuilder pb;
            pb.moveTo(cx - 7.f, cy - 3.f);
            pb.lineTo(cx - 3.5f, cy - 3.f);
            pb.lineTo(cx + 1.f, cy - 7.f);
            pb.lineTo(cx + 1.f, cy + 7.f);
            pb.lineTo(cx - 3.5f, cy + 3.f);
            pb.lineTo(cx - 7.f, cy + 3.f);
            pb.close();
            c.drawPath(pb.detach(), st);
            if (active) {
                c.drawArc(SkRect::MakeXYWH(cx + 0.5f, cy - 4.2f, 6.f, 8.4f), -50.f, 100.f, false, st);
                c.drawArc(SkRect::MakeXYWH(cx + 1.5f, cy - 6.8f, 9.f, 13.6f), -48.f, 96.f, false, st);
            } else {
                c.drawLine(cx + 4.f, cy - 3.f, cx + 8.5f, cy + 3.f, st);
                c.drawLine(cx + 8.5f, cy - 3.f, cx + 4.f, cy + 3.f, st);
            }
        } else if (id == "focus") {
            // 专注计时表盘与指针
            c.drawCircle(cx, cy + 1.f, 7.2f, st);
            c.drawLine(cx - 2.5f, cy - 8.2f, cx + 2.5f, cy - 8.2f, st);
            c.drawLine(cx, cy + 1.f, cx, cy - 3.f, st);
            c.drawLine(cx, cy + 1.f, cx + 3.2f, cy + 2.6f, st);
        } else if (id == "theme") {
            // 深色月牙图标
            SkPathBuilder pb;
            pb.addArc(SkRect::MakeXYWH(cx - 7.5f, cy - 7.5f, 15.f, 15.f), 35.f, 250.f);
            c.drawPath(pb.detach(), st);
            c.drawArc(SkRect::MakeXYWH(cx - 2.5f, cy - 8.5f, 11.f, 11.f), 115.f, 120.f, false, st);
        } else {
            // 全屏隐藏：显示器四角取景框
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx - 8.f, cy - 6.f, 16.f, 11.f), 2.5f, 2.5f), st);
            c.drawLine(cx - 3.5f, cy + 8.f, cx + 3.5f, cy + 8.f, st);
            c.drawLine(cx, cy + 5.f, cx, cy + 8.f, st);
        }
    });
}

std::shared_ptr<UiNode> buildQuickToggleWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float /*h*/) {
    std::vector<QuickToggleEntry> items = s.toggles;
    if (items.empty()) {
        items = {
            {"声音", "mute", true, 0xFF0A84FFu},
            {"专注", "focus", false, 0xFFFF9F0Au},
            {"深色", "theme", true, 0xFFBF5AF2u},
            {"全屏隐藏", "pin", true, 0xFF30D158u},
        };
    }
    auto makeTile = [&](const QuickToggleEntry& item, size_t idx) {
        // 精致苹果控制中心胶囊砖：激活态半透语义渐变 + 微描边，未激活态细腻暗槽
        const uint32_t bgTop = item.active ? argbF(0.32f, item.accentRgb) : (p.dark ? 0x16FFFFFFu : 0x12000000u);
        const uint32_t bgBot = item.active ? argbF(0.18f, item.accentRgb) : (p.dark ? 0x0CFFFFFFu : 0x08000000u);
        const uint32_t border = item.active ? argbF(0.55f, item.accentRgb) : (p.dark ? 0x1EFFFFFFu : 0x1A000000u);
        const uint32_t iconBg = item.active ? argb(0xFF, item.accentRgb) : (p.dark ? 0x22FFFFFFu : 0x1A000000u);
        const uint32_t iconFg = item.active ? 0xFFFFFFFFu : p.textSecondary;
        const uint32_t labelFg = item.active ? p.textPrimary : p.textSecondary;

        auto tile = UiNode::col()->setGrow(1.f)->setJustify(Justify::Center)->setAlign(Align::Center)->setGap(7.f)
            ->setBgGradient(bgTop, bgBot, 16.f)->setBorder(border, 1.f)
            ->setPadXY(6.f, 8.f)->setHitTag("toggle:" + std::to_string(idx));
        auto iconBadge = UiNode::box()->setSize(w >= 260.f ? 38.f : 30.f, w >= 260.f ? 38.f : 30.f)
            ->setBg(iconBg, w >= 260.f ? 19.f : 15.f)->setJustify(Justify::Center)->setAlign(Align::Center);
        iconBadge->add(makeToggleGlyph(item.iconKind, item.active, iconFg));
        tile->add(iconBadge);
        tile->add(UiNode::label(item.label, w >= 260.f ? 11.f : 10.f, 600, labelFg, TextAlign::Center));
        return tile;
    };

    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setGap(10.f)->setJustify(Justify::SpaceBetween);
    if (w >= 260.f) {
        auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        head->add(UiNode::label("快捷控制", 12.f, 700, p.textPrimary));
        int onCnt = 0;
        for (const auto& it : items) if (it.active) ++onCnt;
        head->add(UiNode::label(std::to_string(onCnt) + "/" + std::to_string(items.size()) + " 开启", 10.5f, 600, p.textMuted, TextAlign::Right, 1, true));
        root->add(head);

        auto row = UiNode::row()->setGap(10.f)->setGrow(1.f);
        for (size_t i = 0; i < std::min<size_t>(items.size(), 4u); ++i) {
            row->add(makeTile(items[i], i));
        }
        root->add(row);
    } else {
        auto r1 = UiNode::row()->setGap(8.f)->setGrow(1.f);
        auto r2 = UiNode::row()->setGap(8.f)->setGrow(1.f);
        for (size_t i = 0; i < std::min<size_t>(items.size(), 4u); ++i) {
            (i < 2 ? r1 : r2)->add(makeTile(items[i], i));
        }
        root->add(r1);
        root->add(r2);
    }
    return root;
}

} // namespace

bool isSkiaWidgetKind(std::wstring_view kind) noexcept {
    static constexpr std::wstring_view kSupported[] = {
        L"clock", L"calendar", L"todos", L"focus", L"weather", L"lunarCalendar",
        L"music", L"vinylRecord", L"moonPhase", L"photoFrame", L"quote",
        L"system", L"aiQuota", L"wireless", L"netSpeed", L"quickToggle",
    };
    for (auto k : kSupported) {
        if (kind == k) return true;
    }
    return false;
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
    if (!isSkiaWidgetKind(snap.kind)) return false;

    ShellStyle shell;
    const WidgetPalette pal = makePalette(snap, shell);
    shell.cornerRadius = desktop_glass::cornerRadiusForPreset(snap.glassParams.cornerPreset, dipW, dipH);

    std::shared_ptr<UiNode> root;
    if (snap.kind == L"clock") root = buildClockWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"calendar") root = buildCalendarWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"todos") root = buildTodosWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"focus") root = buildFocusWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"weather") root = buildWeatherWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"lunarCalendar") root = buildLunarCalendarWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"music") root = buildMusicWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"vinylRecord") root = buildVinylWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"moonPhase") root = buildMoonPhaseWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"photoFrame") root = buildPhotoFrameWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"quote") root = buildQuoteWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"system") root = buildSystemWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"aiQuota") root = buildAiQuotaWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"wireless") root = buildWirelessWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"netSpeed") root = buildNetSpeedWidget(snap, pal, dipW, dipH);
    else if (snap.kind == L"quickToggle") root = buildQuickToggleWidget(snap, pal, dipW, dipH);

    if (!root) return false;
    return renderWidgetTreeToBgra(dipW, dipH, dpiScale, shell, root, outBgra, outPxW, outPxH, outHits);
}

} // namespace island::skia_widgets
