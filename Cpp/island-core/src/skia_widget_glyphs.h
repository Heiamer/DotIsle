#pragma once

#include "yoga_skia_ui.h"

#pragma warning(push, 0)
#include "include/core/SkCanvas.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/utils/SkParsePath.h"
#pragma warning(pop)

#include <array>
#include <cmath>
#include <cstdint>

/// 桌面小组件的矢量图标，统一在 24×24 网格内绘制。
namespace island::skia_widgets::glyphs {

enum class Icon : uint8_t {
    Laptop, Headphones, Mouse, Keyboard, Gamepad, Phone, Device,
    Cpu, Memory, Gpu, Disk,
    Wifi, Bluetooth, Mute, Timer, Sun, Power,
    Check, Location, Spark, Moon, Note, Calendar, Photo, Quote,
    Play, Pause, Rewind, Forward, Reset, ArrowDown, ArrowUp,
    Close, Plus, List, Settings, Heart, HeartFilled, Speaker, Skip, Lap,
    Drop, Folder, Globe, Bolt, Clipboard, Waveform, Thermometer, Clock,
    LayoutSplit, LayoutLyrics, LayoutPlayer,
    Repeat, RepeatOne, Shuffle, Lock, Unlock, ExternalLink,
    Count,
};

struct Shape {
    const char* stroke;
    const char* fill;
};

inline const Shape& shapeOf(Icon icon) {
    static constexpr std::array<Shape, static_cast<size_t>(Icon::Count)> kShapes{{
        {"M5 6.2h14v9.3H5z M2.8 18.2h18.4", nullptr},
        {"M4.6 14.5V12a7.4 7.4 0 0 1 14.8 0v2.5", "M3.4 13.6h3.8v6.2H5.6a2.2 2.2 0 0 1-2.2-2.2z M20.6 13.6h-3.8v6.2h1.6a2.2 2.2 0 0 0 2.2-2.2z"},
        {"M12 3.4a5 5 0 0 1 5 5v7.2a5 5 0 0 1-10 0V8.4a5 5 0 0 1 5-5z M12 7v3", nullptr},
        {"M4.6 6.8h14.8a1.8 1.8 0 0 1 1.8 1.8v6.8a1.8 1.8 0 0 1-1.8 1.8H4.6a1.8 1.8 0 0 1-1.8-1.8V8.6a1.8 1.8 0 0 1 1.8-1.8z M6.6 10.3h.1 M10.2 10.3h.1 M13.8 10.3h.1 M17.4 10.3h.1 M8 13.8h8", nullptr},
        {"M8 7.5h8a5 5 0 0 1 4.9 4.1l.7 3.7a2.4 2.4 0 0 1-4.3 1.8L15.6 15H8.4l-1.7 2.1a2.4 2.4 0 0 1-4.3-1.8l.7-3.7A5 5 0 0 1 8 7.5z M8 9.8v3 M6.5 11.3h3 M15.8 11.3h.1", nullptr},
        {"M8.4 3h7.2A1.9 1.9 0 0 1 17.5 4.9v14.2a1.9 1.9 0 0 1-1.9 1.9H8.4a1.9 1.9 0 0 1-1.9-1.9V4.9A1.9 1.9 0 0 1 8.4 3z M11 18h2", nullptr},
        {"M7 7.5l10 9-5 4.5V3l5 4.5-10 9", nullptr},
        {"M7.2 7.2h9.6v9.6H7.2z M9.5 4v3 M14.5 4v3 M9.5 17v3 M14.5 17v3 M4 9.5h3 M4 14.5h3 M17 9.5h3 M17 14.5h3", "M9.8 9.8h4.4v4.4H9.8z"},
        {"M3.6 8h16.8v7.6H3.6z M6.6 15.8v2.6 M10.2 15.8v2.6 M13.8 15.8v2.6 M17.4 15.8v2.6", "M6.4 10.4h2.4v2.8H6.4z M10.8 10.4h2.4v2.8h-2.4z M15.2 10.4h2.4v2.8h-2.4z"},
        {"M3.8 5h16.4v10.8H3.8z M12 16v3.2 M8.4 19.4h7.2", nullptr},
        {"M4 13.2L6.4 6h11.2L20 13.2v4.6H4z M4 13.2h16 M16.8 15.6h.1 M7 15.6h5", nullptr},
        {"M3.4 9.4a12.4 12.4 0 0 1 17.2 0 M6.4 12.8a8 8 0 0 1 11.2 0 M9.4 16a3.8 3.8 0 0 1 5.2 0", "M12 17.4a1.4 1.4 0 1 1 0 2.8 1.4 1.4 0 0 1 0-2.8z"},
        {"M7 7.5l10 9-5 4.5V3l5 4.5-10 9", nullptr},
        {"M15.6 9.6l5 4.8 M20.6 9.6l-5 4.8", "M3.4 9.4h3.4L12 5v14l-5.2-4.4H3.4z"},
        {"M12 6.2a7 7 0 1 1 0 14 7 7 0 0 1 0-14z M12 13.2V9.4 M9.6 3.4h4.8", nullptr},
        {"M12 2.8v2 M12 19.2v2 M2.8 12h2 M19.2 12h2 M5.5 5.5l1.4 1.4 M17.1 17.1l1.4 1.4 M18.5 5.5l-1.4 1.4 M6.9 17.1l-1.4 1.4", "M12 7.6a4.4 4.4 0 1 1 0 8.8 4.4 4.4 0 0 1 0-8.8z"},
        {"M12 3.6v7.6 M7.4 6.6a7.2 7.2 0 1 0 9.2 0", nullptr},
        {"M5.6 12.6l4.2 4.2 8.6-9.4", nullptr},
        {nullptr, "M20.6 3.4L3.6 10.6l7.4 2.4 2.4 7.4z"},
        {nullptr, "M12 2.8c.9 5 3.3 7.6 8.8 9.2-5.5 1.6-7.9 4.2-8.8 9.2-.9-5-3.3-7.6-8.8-9.2 5.5-1.6 7.9-4.2 8.8-9.2z"},
        {nullptr, "M19.8 14.6A8.4 8.4 0 0 1 9.4 4.2a8.4 8.4 0 1 0 10.4 10.4z"},
        {"M9.4 17.4V5.6l9.4-1.8v11.8", "M6.9 14.8a2.6 2.6 0 1 1 0 5.2 2.6 2.6 0 0 1 0-5.2z M16.3 13a2.6 2.6 0 1 1 0 5.2 2.6 2.6 0 0 1 0-5.2z"},
        {"M5.6 5.4h12.8a1.8 1.8 0 0 1 1.8 1.8v11a1.8 1.8 0 0 1-1.8 1.8H5.6a1.8 1.8 0 0 1-1.8-1.8v-11a1.8 1.8 0 0 1 1.8-1.8z M3.8 10h16.4 M8 3.4v3.4 M16 3.4v3.4", nullptr},
        {"M4 5.4h16v13.2H4z M4.4 16.4l4.6-4.6 4 4 2.6-2.4 4 3.6", "M15.6 8a1.5 1.5 0 1 1 0 3 1.5 1.5 0 0 1 0-3z"},
        {nullptr, "M4 13.2C4 9 6 6.4 9.8 5.4l.6 1.6c-2 .8-3 2.1-3.1 3.8h2.9v7H4z M13.8 13.2c0-4.2 2-6.8 5.8-7.8l.6 1.6c-2 .8-3 2.1-3.1 3.8H20v7h-6.2z"},
        {nullptr, "M7 4.6c0-.9 1-1.5 1.8-1l11 7.3c.8.5.8 1.7 0 2.2l-11 7.3c-.8.5-1.8-.1-1.8-1z"},
        {nullptr, "M7.4 4h2.4a1 1 0 0 1 1 1v14a1 1 0 0 1-1 1H7.4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1z M14.2 4h2.4a1 1 0 0 1 1 1v14a1 1 0 0 1-1 1h-2.4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1z"},
        {nullptr, "M11.6 6.6v10.8c0 .7-.8 1.1-1.3.7l-8-5.4a.9.9 0 0 1 0-1.4l8-5.4c.5-.4 1.3 0 1.3.7z M21.8 6.6v10.8c0 .7-.8 1.1-1.3.7l-8-5.4a.9.9 0 0 1 0-1.4l8-5.4c.5-.4 1.3 0 1.3.7z"},
        {nullptr, "M12.4 6.6v10.8c0 .7.8 1.1 1.3.7l8-5.4a.9.9 0 0 0 0-1.4l-8-5.4c-.5-.4-1.3 0-1.3.7z M2.2 6.6v10.8c0 .7.8 1.1 1.3.7l8-5.4a.9.9 0 0 0 0-1.4l-8-5.4c-.5-.4-1.3 0-1.3.7z"},
        {"M5.2 12a6.8 6.8 0 1 0 2.2-5 M7.8 3.4L7.2 7.2l3.8.6", nullptr},
        {"M12 5v13.4 M6.6 13.2l5.4 5.4 5.4-5.4", nullptr},
        {"M12 19V5.6 M6.6 10.8L12 5.4l5.4 5.4", nullptr},
        {"M6.5 6.5l11 11 M17.5 6.5l-11 11", nullptr},
        {"M12 5v14 M5 12h14", nullptr},
        {"M9 6.5h11 M9 12h11 M9 17.5h11 M4.4 6.5h.1 M4.4 12h.1 M4.4 17.5h.1", nullptr},
        {"M4 7.5h7 M17 7.5h3 M4 16.5h3 M13 16.5h7 M14 5a2.5 2.5 0 1 1 0 5 2.5 2.5 0 0 1 0-5z M10 14a2.5 2.5 0 1 1 0 5 2.5 2.5 0 0 1 0-5z", nullptr},
        {"M12 20C5.6 15.6 3 12.4 3 9a4.7 4.7 0 0 1 9-2 4.7 4.7 0 0 1 9 2c0 3.4-2.6 6.6-9 11z", nullptr},
        {nullptr, "M12 20.6C5.2 16 2.4 12.7 2.4 9A5.2 5.2 0 0 1 12 5.9 5.2 5.2 0 0 1 21.6 9c0 3.7-2.8 7-9.6 11.6z"},
        {"M15.6 9.2a4 4 0 0 1 0 5.6 M18.4 6.4a8 8 0 0 1 0 11.2", "M3.4 9.4h3.4L12 5v14l-5.2-4.4H3.4z"},
        {"M18.6 5v14", "M5 5.6c0-.9 1-1.4 1.7-.9l9 6.4c.6.4.6 1.4 0 1.8l-9 6.4c-.7.5-1.7 0-1.7-.9z"},
        {"M6 20.5V4.5 M6 5.2h11.5l-2.6 4 2.6 4H6", nullptr},
        {"M12 3.2C8.4 8.2 6 11.4 6 14.6a6 6 0 0 0 12 0c0-3.2-2.4-6.4-6-11.4z", nullptr},
        {"M3.6 7.2a1.8 1.8 0 0 1 1.8-1.8h4.2l2 2.2h7a1.8 1.8 0 0 1 1.8 1.8v8a1.8 1.8 0 0 1-1.8 1.8H5.4a1.8 1.8 0 0 1-1.8-1.8z", nullptr},
        {"M12 3a9 9 0 1 0 0 18 9 9 0 1 0 0-18z M3.5 12h17 M12 3c2.8 2.6 4 5.8 4 9s-1.2 6.4-4 9c-2.8-2.6-4-5.8-4-9s1.2-6.4 4-9z", nullptr},
        {nullptr, "M13.2 2.6L5.4 13.4h5.8L10.4 21.4l8.2-11h-5.8z"},
        {"M9 4.5h6a1.4 1.4 0 0 1 1.4 1.4v1.1H7.6V5.9A1.4 1.4 0 0 1 9 4.5z M6.2 6.8H5.4A1.6 1.6 0 0 0 3.8 8.4v10.8a1.6 1.6 0 0 0 1.6 1.6h13.2a1.6 1.6 0 0 0 1.6-1.6V8.4a1.6 1.6 0 0 0-1.6-1.6h-.8 M8.5 12h7 M8.5 15.8h4.8", nullptr},
        {"M4 12v.1 M7.2 8.4v7.2 M10.4 5.4v13.2 M13.6 7.8v8.4 M16.8 9.6v4.8 M20 12v.1", nullptr},
        {"M14 14.8V5.6a2 2 0 1 0-4 0v9.2a3.6 3.6 0 1 0 4 0z", "M12 16a1.6 1.6 0 1 1 0 3.2 1.6 1.6 0 0 1 0-3.2z"},
        {"M12 3.4a8.6 8.6 0 1 0 0 17.2 8.6 8.6 0 1 0 0-17.2z M12 7.5V12l3.4 2.2", nullptr},
        // LayoutSplit：双栏并列图标（圆角框 + 中央竖线 + 右侧歌词细线）
        {"M4.5 5.8A2.3 2.3 0 0 1 6.8 3.5h10.4a2.3 2.3 0 0 1 2.3 2.3v12.4a2.3 2.3 0 0 1-2.3 2.3H6.8a2.3 2.3 0 0 1-2.3-2.3z M12 4.2v15.6 M14.8 9.2h2.4 M14.8 12.6h2.4 M14.8 16h1.6", nullptr},
        // LayoutLyrics：纯歌词图标（三道长短错落的居中柔润歌词行）
        {"M6 6.8h12 M4.2 12h15.6 M7.2 17.2h9.6", nullptr},
        // LayoutPlayer：纯播放器图标（圆角外框 + 居中播放三角 + 底部进度细条）
        {"M4.5 5.5A2.2 2.2 0 0 1 6.7 3.3h10.6a2.2 2.2 0 0 1 2.2 2.2v13a2.2 2.2 0 0 1-2.2 2.2H6.7a2.2 2.2 0 0 1-2.2-2.2z M7.6 17h8.8", "M10.2 8.2v5.8l4.9-2.9z"},
        // Repeat：列表循环
        {"M17 2.8l3.2 3.2-3.2 3.2 M4 11V9a3 3 0 0 1 3-3h13 M7 21.2L3.8 18 7 14.8 M20 13v2a3 3 0 0 1-3 3H4", nullptr},
        // RepeatOne：单曲循环
        {"M17 2.8l3.2 3.2-3.2 3.2 M4 11V9a3 3 0 0 1 3-3h13 M7 21.2L3.8 18 7 14.8 M20 13v2a3 3 0 0 1-3 3H4 M12 9.2v5.6 M10.6 10.6l1.4-1.4", nullptr},
        // Shuffle：随机播放
        {"M16.5 4H20v3.5 M4 18l5.5-5.5 M14.5 7.5L20 4 M16.5 20H20v-3.5 M4 6l16 14", nullptr},
        // Lock：锁定会话
        {"M6 10.5h12a1.8 1.8 0 0 1 1.8 1.8v6.9A1.8 1.8 0 0 1 18 21H6a1.8 1.8 0 0 1-1.8-1.8v-6.9A1.8 1.8 0 0 1 6 10.5z M8.2 10.5V7.8a3.8 3.8 0 0 1 7.6 0v2.7", nullptr},
        // Unlock：未锁定会话
        {"M6 10.5h12a1.8 1.8 0 0 1 1.8 1.8v6.9A1.8 1.8 0 0 1 18 21H6a1.8 1.8 0 0 1-1.8-1.8v-6.9A1.8 1.8 0 0 1 6 10.5z M8.2 10.5V7.8a3.8 3.8 0 0 1 7.2-1.6", nullptr},
        // ExternalLink：激活来源应用
        {"M14 4.5h5.5V10 M10.5 13.5L19.5 4.5 M18 13.5v4.5a1.5 1.5 0 0 1-1.5 1.5h-10A1.5 1.5 0 0 1 5 18V8a1.5 1.5 0 0 1 1.5-1.5H11", nullptr},
    }};
    return kShapes[static_cast<size_t>(icon)];
}

/// 以 (cx, cy) 为中心绘制图标。
inline void drawIcon(SkCanvas& canvas, Icon icon, float cx, float cy, float size, uint32_t color, float weight = 1.8f) {
    const Shape& shape = shapeOf(icon);
    canvas.save();
    canvas.translate(cx - size * 0.5f, cy - size * 0.5f);
    canvas.scale(size / 24.f, size / 24.f);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(color);
    if (shape.fill) {
        if (const auto path = SkParsePath::FromSVGString(shape.fill)) canvas.drawPath(*path, paint);
    }
    if (shape.stroke) {
        paint.setStyle(SkPaint::kStroke_Style);
        paint.setStrokeWidth(weight);
        paint.setStrokeCap(SkPaint::kRound_Cap);
        paint.setStrokeJoin(SkPaint::kRound_Join);
        if (const auto path = SkParsePath::FromSVGString(shape.stroke)) canvas.drawPath(*path, paint);
    }
    canvas.restore();
}

struct WeatherInk {
    uint32_t sun = 0xFFFFCC00u;
    uint32_t moon = 0xFFFFE08Au;
    uint32_t cloud = 0xFFFFFFFFu;
    uint32_t rain = 0xFF32ADE6u;
};

/// 按天气代码绘制图标：晴、少云、阴、雾、雨、雪、雷暴，昼夜分开。
inline void drawWeather(SkCanvas& canvas, int code, bool day, float cx, float cy, float size, const WeatherInk& ink) {
    canvas.save();
    canvas.translate(cx - size * 0.5f, cy - size * 0.5f);
    canvas.scale(size / 24.f, size / 24.f);
    SkPaint fill;
    fill.setAntiAlias(true);
    SkPaint line;
    line.setAntiAlias(true);
    line.setStyle(SkPaint::kStroke_Style);
    line.setStrokeCap(SkPaint::kRound_Cap);

    const auto orb = [&](float x, float y, float r, bool rays) {
        if (!day) {
            SkPathBuilder moon;
            moon.moveTo(x + r * 0.95f, y + r * 0.35f);
            moon.cubicTo(x - r * 0.1f, y + r * 0.7f, x - r * 0.7f, y - r * 0.2f, x - r * 0.3f, y - r);
            moon.cubicTo(x - r * 1.5f, y - r * 0.5f, x - r * 1.3f, y + r * 1.1f, x - r * 0.05f, y + r * 1.05f);
            moon.cubicTo(x + r * 0.45f, y + r * 1.02f, x + r * 0.8f, y + r * 0.75f, x + r * 0.95f, y + r * 0.35f);
            moon.close();
            fill.setColor(ink.moon);
            canvas.drawPath(moon.detach(), fill);
            return;
        }
        fill.setColor(ink.sun);
        canvas.drawCircle(x, y, r, fill);
        if (!rays) return;
        line.setColor(ink.sun);
        line.setStrokeWidth(r * 0.38f);
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * 0.78539816f;
            canvas.drawLine(x + std::cos(a) * r * 1.55f, y + std::sin(a) * r * 1.55f,
                            x + std::cos(a) * r * 2.0f, y + std::sin(a) * r * 2.0f, line);
        }
    };
    const auto cloud = [&](float dx, float dy, float k) {
        SkPathBuilder path;
        path.addCircle(dx + 8.f * k, dy + 9.6f * k, 4.2f * k);
        path.addCircle(dx + 13.2f * k, dy + 7.6f * k, 5.4f * k);
        path.addCircle(dx + 18.f * k, dy + 10.4f * k, 3.6f * k);
        path.addRRect(SkRRect::MakeRectXY(SkRect::MakeLTRB(dx + 3.8f * k, dy + 8.6f * k, dx + 21.6f * k, dy + 14.f * k), 2.7f * k, 2.7f * k));
        fill.setColor(ink.cloud);
        canvas.drawPath(path.detach(), fill);
    };

    const bool fog = code == 45 || code == 48;
    const bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    const bool storm = code >= 95;
    const bool rain = !snow && !storm && code >= 51;
    if (code <= 0) {
        orb(12.f, 12.f, 5.2f, true);
    } else if (code <= 2) {
        orb(16.2f, 8.4f, 3.7f, true);
        cloud(-1.f, 5.4f, 0.96f);
    } else if (!fog && !rain && !snow && !storm) {
        cloud(-0.6f, 2.6f, 1.f);
    } else {
        cloud(-0.6f, 0.4f, 1.f);
        line.setStrokeWidth(1.6f);
        if (fog) {
            line.setColor(ink.cloud);
            canvas.drawLine(5.f, 17.6f, 19.f, 17.6f, line);
            canvas.drawLine(7.4f, 21.f, 16.6f, 21.f, line);
        } else if (snow) {
            fill.setColor(ink.rain);
            for (const auto& [x, y] : {std::pair{7.6f, 18.f}, {12.4f, 20.6f}, {17.2f, 18.f}}) canvas.drawCircle(x, y, 1.3f, fill);
        } else {
            line.setColor(ink.rain);
            canvas.drawLine(7.8f, 17.4f, 6.4f, 21.2f, line);
            canvas.drawLine(17.4f, 17.4f, 16.f, 21.2f, line);
            if (storm) {
                SkPathBuilder bolt;
                bolt.moveTo(13.2f, 14.6f);
                bolt.lineTo(9.8f, 19.6f);
                bolt.lineTo(12.2f, 19.6f);
                bolt.lineTo(11.2f, 23.4f);
                bolt.lineTo(14.8f, 18.2f);
                bolt.lineTo(12.4f, 18.2f);
                bolt.close();
                fill.setColor(ink.sun);
                canvas.drawPath(bolt.detach(), fill);
            } else {
                canvas.drawLine(12.6f, 17.4f, 11.2f, 21.2f, line);
            }
        }
    }
    canvas.restore();
}

} // namespace island::skia_widgets::glyphs
