// 扩展 35 款原创桌面小组件（Skia m151 + Meta Yoga Flexbox）
// 由 skia_widgets.cpp 在 namespace island::skia_widgets 匿名命名空间内直接包含，共享所有主题与原语。

// ---------------- 通用小辅助原语 ----------------

/// 统一区域文本绘制桥接（复用 yoga_skia_ui::drawLabel，支持对齐与多行换行）
void drawTextBlock(SkCanvas& c, const std::string& utf8, float x, float y, float w, float h,
                   float size, int weight, uint32_t color, TextAlign align = TextAlign::Left, int maxLines = 1) {
    if (utf8.empty() || w < 2.f || h < 2.f) return;
    c.save();
    c.clipRect(SkRect::MakeXYWH(x, y, w, h), true);
    const float anchorX = (align == TextAlign::Center) ? (x + w * 0.5f)
                          : (align == TextAlign::Right ? (x + w) : x);
    if (maxLines <= 1) {
        drawLabel(c, utf8, anchorX, y + h * 0.5f, size, weight, color, align);
    } else {
        const float lineStep = size * 1.48f;
        float curY = y + size * 0.65f;
        size_t pos = 0;
        for (int line = 0; line < maxLines && pos < utf8.size(); ++line) {
            auto nl = utf8.find('\n', pos);
            std::string seg = (nl == std::string::npos) ? utf8.substr(pos) : utf8.substr(pos, nl - pos);
            drawLabel(c, seg, anchorX, curY, size, weight, color, align);
            curY += lineStep;
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }
    c.restore();
}

/// 中文时长混排（如 "1 时 45 分" 或 "32 分"）
std::string durationZh(int totalMinutes) {
    if (totalMinutes < 0) return "—";
    if (totalMinutes >= 1440) {
        const int d = totalMinutes / 1440;
        const int h = (totalMinutes % 1440) / 60;
        return std::to_string(d) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitSpDaySp) + std::to_string(h) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpHour);
    }
    if (totalMinutes >= 60) {
        const int h = totalMinutes / 60;
        const int m = totalMinutes % 60;
        return std::to_string(h) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitSpHourSp) + std::to_string(m) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMin);
    }
    return std::to_string(totalMinutes) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMinutes);
}

/// 240° 开口工业仪表弧（供硬件温度、单指标仪表使用）
Node openArcGauge(float dia, float stroke, float frac, uint32_t color, uint32_t track,
                  const std::string& centerText, const std::string& subText, const WidgetPalette& p) {
    return UiNode::custom(dia, dia, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float cx = x + w * 0.5f;
        const float cy = y + h * 0.5f;
        const float r = std::min(w, h) * 0.5f - stroke * 0.65f;
        const SkRect oval = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
        c.drawArc(oval, 150.f, 240.f, false, strokePaint(track, stroke));
        const float clamped = std::clamp(frac, 0.f, 1.f);
        if (clamped > 0.01f) {
            c.drawArc(oval, 150.f, 240.f * clamped, false, strokePaint(color, stroke));
            const float endRad = (150.f + 240.f * clamped) * kPi / 180.f;
            c.drawCircle(cx + std::cos(endRad) * r, cy + std::sin(endRad) * r, stroke * 0.58f, fillPaint(color));
        }
        drawTextBlock(c, centerText, x, cy - dia * 0.16f, w, dia * 0.30f, dia * 0.24f, 700, p.textPrimary, TextAlign::Center, 1);
        if (!subText.empty()) {
            drawTextBlock(c, subText, x, cy + dia * 0.14f, w, dia * 0.20f, std::max(10.f, dia * 0.11f), 600, p.textSecondary, TextAlign::Center, 1);
        }
    })->setShrink(0.f);
}

/// 极简细水平进度条（无外框，直接浮于玻璃面）
Node slimProgressBar(float barW, float barH, float frac, uint32_t color, uint32_t track) {
    return UiNode::custom(barW, barH, [=](SkCanvas& c, float x, float y, float w, float h) {
        const float r = h * 0.5f;
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, w, h), r, r), fillPaint(track));
        const float fw = std::max(h, w * std::clamp(frac, 0.f, 1.f));
        if (frac > 0.005f) {
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, fw, h), r, r), fillPaint(color));
        }
    })->setShrink(0.f);
}

/// 精致手绘虚线圆角矩形（用于文件暂存台）
void drawDashedRoundRect(SkCanvas& c, const SkRect& rect, float radius, uint32_t color, float strokeW) {
    SkPaint pt = strokePaint(color, strokeW);
    const float dash = 6.f;
    const float gap = 5.f;
    const float r = std::min({radius, rect.width() * 0.5f, rect.height() * 0.5f});
    auto drawDashedSeg = [&](float x0, float y0, float x1, float y1) {
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float len = std::hypot(dx, dy);
        if (len < 1.f) return;
        const float ux = dx / len;
        const float uy = dy / len;
        for (float d = 0.f; d < len; d += dash + gap) {
            const float end = std::min(len, d + dash);
            c.drawLine(x0 + ux * d, y0 + uy * d, x0 + ux * end, y0 + uy * end, pt);
        }
    };
    drawDashedSeg(rect.left() + r, rect.top(), rect.right() - r, rect.top());
    drawDashedSeg(rect.right(), rect.top() + r, rect.right(), rect.bottom() - r);
    drawDashedSeg(rect.right() - r, rect.bottom(), rect.left() + r, rect.bottom());
    drawDashedSeg(rect.left(), rect.bottom() - r, rect.left(), rect.top() + r);
    c.drawArc(SkRect::MakeXYWH(rect.left(), rect.top(), r * 2.f, r * 2.f), 180.f, 90.f, false, pt);
    c.drawArc(SkRect::MakeXYWH(rect.right() - r * 2.f, rect.top(), r * 2.f, r * 2.f), 270.f, 90.f, false, pt);
    c.drawArc(SkRect::MakeXYWH(rect.right() - r * 2.f, rect.bottom() - r * 2.f, r * 2.f, r * 2.f), 0.f, 90.f, false, pt);
    c.drawArc(SkRect::MakeXYWH(rect.left(), rect.bottom() - r * 2.f, r * 2.f, r * 2.f), 90.f, 90.f, false, pt);
}

// ==================== 一、时钟与时间类（6 款） ====================

/// 1. 模拟表盘（瑞士精密机械腕表：60 刻度 + 12/3/6/9 标记 + 三针红帽）
Node buildAnalogClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto dialNode = [&](float side) {
        return UiNode::custom(side, side, [now = s.now, p](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float r = std::min(dw, dh) * 0.5f - 2.f;
            c.drawCircle(cx, cy, r, fillPaint(withAlpha(p.dark ? 0xFF000000u : 0xFFFFFFFFu, p.dark ? 0.22f : 0.45f)));
            c.drawCircle(cx, cy, r, strokePaint(p.subtleBorder, 1.f));
            for (int i = 0; i < 60; ++i) {
                const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
                const bool major = (i % 5 == 0);
                const bool cardinal = (i % 15 == 0);
                const float len = cardinal ? 8.5f : (major ? 6.f : 3.f);
                const float r0 = r - 3.f - len;
                const float r1 = r - 3.f;
                c.drawLine(cx + std::cos(a) * r0, cy + std::sin(a) * r0,
                           cx + std::cos(a) * r1, cy + std::sin(a) * r1,
                           strokePaint(major ? p.textPrimary : p.textMuted, cardinal ? 2.1f : (major ? 1.5f : 0.85f)));
            }
            if (r >= 46.f) {
                const float nr = r - 18.f;
                const float fs = std::clamp(r * 0.19f, 9.5f, 13.f);
                drawTextBlock(c, "12", cx - 12.f, cy - nr - fs * 0.5f, 24.f, fs + 2.f, fs, 600, p.textSecondary, TextAlign::Center, 1);
                drawTextBlock(c, "6", cx - 12.f, cy + nr - fs * 0.65f, 24.f, fs + 2.f, fs, 600, p.textSecondary, TextAlign::Center, 1);
                drawTextBlock(c, "3", cx + nr - 12.f, cy - fs * 0.55f, 24.f, fs + 2.f, fs, 600, p.textSecondary, TextAlign::Center, 1);
                drawTextBlock(c, "9", cx - nr - 12.f, cy - fs * 0.55f, 24.f, fs + 2.f, fs, 600, p.textSecondary, TextAlign::Center, 1);
            }
            drawHands(c, now, cx, cy, r - 6.f, p, p.red);
        })->setShrink(0.f);
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(dialNode(std::min(52.f, h - 14.f)));
        if (w >= 140.f) root->add(UiNode::label(clockText(s.now), 22.f, 600, p.textPrimary));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(20.f, 14.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(dialNode(h - 28.f));
        root->add(UiNode::box()->setSize(1.f, h - 42.f)->setBg(p.divider)->setShrink(0.f));
        auto right = UiNode::col()->setGrow(1.f)->setGap(4.f)->setJustify(Justify::Center);
        right->add(UiNode::label(weekdayZh(s.now.wDayOfWeek) + " · " + std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSun),
                                 12.5f, 600, p.red));
        right->add(UiNode::label(clockText(s.now), 38.f, 300, p.textPrimary)->setLineHeight(1.05f));
        right->add(UiNode::label(":" + fmt2(s.now.wSecond) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpSec), 12.f, 500, p.textSecondary));
        root->add(right);
        return root;
    }
    const float side = std::min(w, h) - (h >= 260.f ? 68.f : 26.f);
    auto root = UiNode::col()->setPad(13.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
    root->add(dialNode(side));
    if (h >= 260.f) {
        root->add(UiNode::label(std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitDay2sp) + weekdayZh(s.now.wDayOfWeek),
                                13.5f, 600, p.textSecondary, TextAlign::Center));
    }
    return root;
}

/// 2. 方形刻度表盘（经典方形腕表美学：沿方形边缘精准排布 60 刻度 + 日期小窗）
Node buildSquareClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto sqDial = [&](float side, bool framed) {
        return UiNode::custom(side, side, [now = s.now, p, framed](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float half = std::min(dw, dh) * 0.5f - (framed ? 3.f : 1.f);
            if (framed) {
                const float rr = half * 0.28f;
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeLTRB(cx - half, cy - half, cx + half, cy + half), rr, rr),
                            fillPaint(withAlpha(p.dark ? 0xFF000000u : 0xFFFFFFFFu, p.dark ? 0.24f : 0.48f)));
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeLTRB(cx - half, cy - half, cx + half, cy + half), rr, rr),
                            strokePaint(p.subtleBorder, 1.f));
            }
            for (int i = 0; i < 60; ++i) {
                const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
                const bool major = (i % 5 == 0);
                const float outer = squareRadius(a, half - 4.f);
                const float len = major ? 8.f : 3.6f;
                c.drawLine(cx + std::cos(a) * (outer - len), cy + std::sin(a) * (outer - len),
                           cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                           strokePaint(major ? p.textPrimary : p.textMuted, major ? 1.9f : 0.9f));
            }
            // 6 点方向精致机械日期窗
            if (half >= 44.f) {
                const SkRect win = SkRect::MakeXYWH(cx - 12.f, cy + half * 0.34f, 24.f, 16.f);
                c.drawRRect(SkRRect::MakeRectXY(win, 4.f, 4.f), fillPaint(p.pillBg));
                drawTextBlock(c, std::to_string(now.wDay), win.left(), win.top(), win.width(), win.height(), 10.5f, 700, p.red, TextAlign::Center, 1);
            }
            drawHands(c, now, cx, cy, half * 0.86f, p, p.amber);
        })->setShrink(0.f);
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(sqDial(std::min(52.f, h - 14.f), true));
        if (w >= 140.f) root->add(UiNode::label(clockText(s.now), 22.f, 600, p.textPrimary));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 14.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(sqDial(h - 28.f, true));
        auto right = UiNode::col()->setGrow(1.f)->setGap(4.f)->setJustify(Justify::Center);
        right->add(pillTag(weekdayZh(s.now.wDayOfWeek), withAlpha(p.amber, 0.18f), p.amber, 11.f)->setAlignSelf(Align::Start));
        right->add(UiNode::label(clockText(s.now), 38.f, 300, p.textPrimary)->setLineHeight(1.05f));
        right->add(UiNode::label(std::to_string(s.now.wYear) + " · " + fmt2(s.now.wMonth) + "." + fmt2(s.now.wDay),
                                 12.f, 500, p.textSecondary));
        root->add(right);
        return root;
    }
    // 方形小卡 / 大卡：直接满幅贴边绘制刻度，绝不套娃画第二层方框
    const float side = std::min(w, h) - 16.f;
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(sqDial(side, false));
}

/// 3. 透明玻璃时钟（超大超轻锁屏级通透排版，零多余框线）
Node buildGlassClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(clockText(s.now), w < 140.f ? 22.f : 32.f, 200, p.textPrimary));
        if (w >= 240.f) root->add(UiNode::label(weekdayZh(s.now.wDayOfWeek), 13.f, 500, p.textSecondary));
        return root;
    }
    const bool wide = w >= 260.f;
    const bool tall = h >= 260.f;
    auto root = UiNode::col()->setPadXY(20.f, 16.f)->setJustify(Justify::SpaceBetween)->setAlign(wide ? Align::Center : Align::Start);
    auto top = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
    top->add(UiNode::box()->setSize(6.f, 6.f)->setBg(p.blue, 3.f)->setShrink(0.f));
    top->add(UiNode::label(std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitDay2sp) + weekdayZh(s.now.wDayOfWeek),
                           12.5f, 500, p.textSecondary));
    root->add(top);

    auto timeRow = UiNode::row()->setGap(6.f)->setAlign(Align::End);
    timeRow->add(UiNode::label(clockText(s.now), tall ? 78.f : (wide ? 64.f : 44.f), 200, p.textPrimary)->setLineHeight(0.95f));
    if (wide) {
        timeRow->add(UiNode::label(fmt2(s.now.wSecond), tall ? 24.f : 18.f, 400, p.textMuted)->setLineHeight(1.3f));
    }
    root->add(timeRow);

    const auto lun = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetLunarPrefix) + wideToUtf8(lun.monthName + lun.dayName) + (s.now.wHour < 12 ? island::i18n::trCStr(island::i18n::TextKey::WidgetClockAmSuffix) : island::i18n::trCStr(island::i18n::TextKey::WidgetClockPmSuffix)),
                            11.5f, 500, p.textMuted));
    return root;
}

/// 4. 世界时钟（昼白夜黑双态迷你机械表盘矩阵）
Node buildWorldClockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    std::vector<WorldCityEntry> cities = s.worldCities;
    if (cities.empty()) {
        cities = {
            {island::i18n::trCStr(island::i18n::TextKey::WidgetCityBeijing), s.now.wHour, s.now.wMinute, 0, s.now.wHour >= 6 && s.now.wHour < 18, true},
            {island::i18n::trCStr(island::i18n::TextKey::WidgetCityTokyo), (s.now.wHour + 1) % 24, s.now.wMinute, 1, ((s.now.wHour + 1) % 24) >= 6 && ((s.now.wHour + 1) % 24) < 18, true},
            {island::i18n::trCStr(island::i18n::TextKey::WidgetCityLondon), (s.now.wHour + 16) % 24, s.now.wMinute, -8, ((s.now.wHour + 16) % 24) >= 6 && ((s.now.wHour + 16) % 24) < 18, true},
            {island::i18n::trCStr(island::i18n::TextKey::WidgetCityNewYork), (s.now.wHour + 11) % 24, s.now.wMinute, -13, ((s.now.wHour + 11) % 24) >= 6 && ((s.now.wHour + 11) % 24) < 18, true},
        };
    }

    auto miniDial = [&](const WorldCityEntry& city, float dia) {
        return UiNode::custom(dia, dia, [city, p](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float r = std::min(dw, dh) * 0.5f - 1.f;
            const uint32_t face = city.isDay ? 0xFFF4F6FAu : 0xFF1F2229u;
            const uint32_t hand = city.isDay ? 0xFF1A1D24u : 0xFFF4F6FAu;
            const uint32_t tick = city.isDay ? 0x551A1D24u : 0x55FFFFFFu;
            c.drawCircle(cx, cy, r, fillPaint(face));
            c.drawCircle(cx, cy, r, strokePaint(withAlpha(hand, 0.14f), 0.9f));
            for (int i = 0; i < 12; ++i) {
                const float a = static_cast<float>(i) * kPi / 6.f - kPi * 0.5f;
                const float r0 = r - (i % 3 == 0 ? 5.f : 3.2f);
                c.drawLine(cx + std::cos(a) * r0, cy + std::sin(a) * r0,
                           cx + std::cos(a) * (r - 1.6f), cy + std::sin(a) * (r - 1.6f),
                           strokePaint(i % 3 == 0 ? hand : tick, i % 3 == 0 ? 1.4f : 0.9f));
            }
            const float hA = ((city.hour % 12) + city.minute / 60.f) * kPi / 6.f - kPi * 0.5f;
            const float mA = static_cast<float>(city.minute) * kPi / 30.f - kPi * 0.5f;
            c.drawLine(cx, cy, cx + std::cos(hA) * r * 0.50f, cy + std::sin(hA) * r * 0.50f, strokePaint(hand, 2.2f));
            c.drawLine(cx, cy, cx + std::cos(mA) * r * 0.72f, cy + std::sin(mA) * r * 0.72f, strokePaint(hand, 1.5f));
            c.drawCircle(cx, cy, 2.2f, fillPaint(p.amber));
        })->setShrink(0.f);
    };

    auto diffLabel = [](int diff) -> std::string {
        if (diff == 0) return island::i18n::trCStr(island::i18n::TextKey::WidgetClockLocal);
        return (diff > 0 ? "+" : "") + std::to_string(diff) + "h";
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(miniDial(cities[0], std::min(46.f, h - 16.f)));
        if (w >= 140.f) {
            auto txt = UiNode::col()->setGap(1.f);
            txt->add(UiNode::label(cities[0].name, 12.f, 600, p.textSecondary));
            txt->add(UiNode::label(fmt2(cities[0].hour) + ":" + fmt2(cities[0].minute), 18.f, 700, p.textPrimary));
            root->add(txt);
        }
        return root;
    }

    if (w < 260.f) {
        const auto& c0 = cities[0];
        auto root = UiNode::col()->setPad(14.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center)->setWidth(w - 28.f);
        top->add(UiNode::label(c0.name, 13.5f, 700, p.textPrimary));
        top->add(UiNode::label(diffLabel(c0.diffHours), 11.f, 600, p.textSecondary));
        root->add(top);
        root->add(miniDial(c0, 72.f));
        root->add(UiNode::label(c0.valid ? (fmt2(c0.hour) + ":" + fmt2(c0.minute)) : "—", 16.f, 700, p.textPrimary, TextAlign::Center));
        return root;
    }

    const bool tall = h >= 260.f;
    if (tall) {
        auto root = UiNode::col()->setPad(18.f)->setGap(14.f)->setJustify(Justify::SpaceEvenly);
        for (int r = 0; r < 2; ++r) {
            auto row = UiNode::row()->setGrow(1.f)->setGap(14.f)->setJustify(Justify::SpaceEvenly)->setAlign(Align::Center);
            for (int col = 0; col < 2; ++col) {
                const auto& c0 = cities[static_cast<size_t>(r * 2 + col) % cities.size()];
                auto cell = UiNode::col()->setGrow(1.f)->setGap(5.f)->setAlign(Align::Center)->setJustify(Justify::Center);
                cell->add(miniDial(c0, 74.f));
                cell->add(UiNode::label(c0.name + "  " + diffLabel(c0.diffHours), 12.f, 600, p.textSecondary, TextAlign::Center));
                cell->add(UiNode::label(c0.valid ? (fmt2(c0.hour) + ":" + fmt2(c0.minute)) : "—", 17.f, 700, p.textPrimary, TextAlign::Center));
                row->add(cell);
            }
            root->add(row);
        }
        return root;
    }

    // 宽卡 3 城横排
    auto root = UiNode::row()->setPadXY(16.f, 14.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
    const size_t count = std::min<size_t>(3, cities.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& c0 = cities[i];
        auto cell = UiNode::col()->setGrow(1.f)->setGap(4.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        cell->add(miniDial(c0, 62.f));
        cell->add(UiNode::label(c0.name, 12.5f, 600, p.textPrimary, TextAlign::Center));
        cell->add(UiNode::label((c0.valid ? fmt2(c0.hour) + ":" + fmt2(c0.minute) : "—") + " · " + diffLabel(c0.diffHours),
                                11.f, 500, p.textSecondary, TextAlign::Center));
        root->add(cell);
    }
    return root;
}

/// 5. 年度进度（12 个月竖向渐变胶囊矩阵 + 年度百分比大数字）
Node buildYearProgressWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    int passed = s.now.wDay;
    for (int m = 1; m < s.now.wMonth; ++m) passed += daysInMonth(s.now.wYear, m);
    const int totalDays = ((s.now.wYear % 4 == 0 && s.now.wYear % 100 != 0) || s.now.wYear % 400 == 0) ? 366 : 365;
    passed = std::clamp(passed, 1, totalDays);
    const float pct = static_cast<float>(passed) * 100.f / static_cast<float>(totalDays);
    char pctBuf[16]{};
    std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", pct);

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(pctBuf, 22.f, 700, p.textPrimary));
        if (w >= 180.f) root->add(slimProgressBar(w - 130.f, 7.f, pct / 100.f, p.blue, p.trackBg));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto titleCol = UiNode::col()->setGap(1.f);
    titleCol->add(UiNode::label(std::to_string(s.now.wYear) + island::i18n::trCStr(island::i18n::TextKey::WidgetYearProgressSuffix), 11.5f, 600, p.textSecondary));
    titleCol->add(UiNode::label(pctBuf, wide ? 30.f : 26.f, 700, p.textPrimary)->setLineHeight(1.05f));
    head->add(titleCol);
    if (wide) {
        head->add(pillTag(std::to_string(passed) + " / " + std::to_string(totalDays) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpDay),
                          withAlpha(p.blue, 0.16f), p.blue, 11.f));
    }
    root->add(head);

    const float chartW = w - 36.f;
    const float chartH = h >= 260.f ? 190.f : 72.f;
    root->add(UiNode::custom(chartW, chartH, [now = s.now, p, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        const int cols = wide ? 12 : 6;
        const int rows = wide ? 1 : 2;
        const float slotW = cw / static_cast<float>(cols);
        const float pillW = std::min(14.f, slotW * 0.56f);
        const float labelH = rows == 1 ? 16.f : 0.f;
        const float rowGap = 10.f;
        const float pillH = (ch - labelH - (rows - 1) * rowGap) / static_cast<float>(rows);
        for (int m = 1; m <= 12; ++m) {
            const int col = (m - 1) % cols;
            const int row = (m - 1) / cols;
            const float px = x + slotW * (static_cast<float>(col) + 0.5f) - pillW * 0.5f;
            const float py = y + static_cast<float>(row) * (pillH + rowGap);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(px, py, pillW, pillH), pillW * 0.5f, pillW * 0.5f), fillPaint(p.trackBg));
            float fill = 0.f;
            if (m < now.wMonth) fill = 1.f;
            else if (m == now.wMonth) fill = static_cast<float>(now.wDay) / static_cast<float>(daysInMonth(now.wYear, m));
            if (fill > 0.02f) {
                const float fh = std::max(pillW, pillH * fill);
                const uint32_t colFill = (m == now.wMonth) ? p.amber : p.blue;
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(px, py + pillH - fh, pillW, fh), pillW * 0.5f, pillW * 0.5f),
                            fillPaint(colFill));
            }
            if (rows == 1) {
                drawTextBlock(c, std::to_string(m), px - 5.f, py + pillH + 3.f, pillW + 10.f, 13.f, 10.f,
                              m == now.wMonth ? 700 : 500, m == now.wMonth ? p.amber : p.textMuted, TextAlign::Center, 1);
            }
        }
    })->setShrink(0.f));
    return root;
}

/// 6. 系统运行时长（Status Page 风格：脉冲绿点 + 大号运行时长 + 24 格在线健康条）
Node buildUptimeWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int totalMins = static_cast<int>(s.uptimeSec / 60ULL);
    const std::string dur = durationZh(totalMins);
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(UiNode::box()->setSize(8.f, 8.f)->setBg(p.green, 4.f)->setShrink(0.f));
        root->add(UiNode::label(dur, 16.f, 700, p.textPrimary));
        return root;
    }
    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto leftH = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
    leftH->add(UiNode::box()->setSize(8.f, 8.f)->setBg(p.green, 4.f)->setShrink(0.f));
    leftH->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetUptimeTitle) : s.widgetTitle, 13.5f, 700, p.textPrimary));
    head->add(leftH);
    if (wide) head->add(pillTag(island::i18n::trCStr(island::i18n::TextKey::WidgetUptimeStable), withAlpha(p.green, 0.16f), p.green, 11.f));
    root->add(head);

    root->add(UiNode::label(dur, wide ? 32.f : 23.f, 700, p.textPrimary)->setLineHeight(1.08f));

    const float barW = w - 36.f;
    root->add(UiNode::custom(barW, 20.f, [p, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        const int bars = wide ? 24 : 12;
        const float gap = 4.f;
        const float bw = (cw - gap * static_cast<float>(bars - 1)) / static_cast<float>(bars);
        for (int i = 0; i < bars; ++i) {
            const float bx = x + static_cast<float>(i) * (bw + gap);
            const float alpha = (i == bars - 1) ? 1.f : (0.55f + 0.35f * static_cast<float>(i) / static_cast<float>(bars));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, y + 2.f, bw, ch - 4.f), 2.5f, 2.5f),
                        fillPaint(withAlpha(p.green, alpha)));
        }
    })->setShrink(0.f));
    root->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetUptimeContinuous), 11.5f, 500, p.textMuted));
    return root;
}

// ==================== 二、日程、效率与习惯类（10 款） ====================

/// 7. 便签（极简纸感备忘录：顶部 3.5dp 暖琥珀微带，去除老版大黄块压迫感）
Node buildNoteWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.noteTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetNoteTitle) : s.noteTitle;
    const std::string body = s.noteText;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(UiNode::box()->setSize(3.5f, 26.f)->setBg(p.amber, 2.f)->setShrink(0.f));
        root->add(UiNode::label(body.empty() ? title : body, 13.f, 500, p.textPrimary)->setGrow(1.f));
        return root;
    }
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setGap(10.f);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hLeft = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
    hLeft->add(UiNode::box()->setSize(3.5f, 16.f)->setBg(p.amber, 2.f)->setShrink(0.f));
    hLeft->add(UiNode::label(title, 14.f, 700, p.textPrimary));
    head->add(hLeft);
    head->add(UiNode::label(std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSun), 11.5f, 500, p.textMuted));
    root->add(head);
    root->add(UiNode::divider(p.divider));

    const float contentH = h - 72.f;
    const float contentW = w - 36.f;
    root->add(UiNode::custom(contentW, contentH, [body, p](SkCanvas& c, float x, float y, float cw, float ch) {
        // 每行文字与横格线严格共用 26dp 步进，文字稳稳居中落在格线之间，绝不压线
        const float step = 26.f;
        const int maxLines = std::max(2, static_cast<int>(ch / step));
        for (int line = 1; line <= maxLines; ++line) {
            const float ly = y + static_cast<float>(line) * step;
            if (ly <= y + ch) c.drawLine(x, ly, x + cw, ly, strokePaint(withAlpha(p.divider, 0.65f), 0.75f));
        }
        if (body.empty()) {
            drawTextBlock(c, island::i18n::trCStr(island::i18n::TextKey::WidgetNotePlaceholder2), x, y, cw, step, 13.f, 500, p.textSecondary, TextAlign::Left, 1);
            drawTextBlock(c, island::i18n::trCStr(island::i18n::TextKey::WidgetNoteRcEdit), x, y + step, cw, step, 11.5f, 400, p.textMuted, TextAlign::Left, 1);
        } else {
            size_t pos = 0;
            for (int line = 0; line < maxLines && pos < body.size(); ++line) {
                auto nl = body.find('\n', pos);
                std::string seg = (nl == std::string::npos) ? body.substr(pos) : body.substr(pos, nl - pos);
                drawTextBlock(c, seg, x, y + static_cast<float>(line) * step, cw, step, 13.f, 500, p.textPrimary, TextAlign::Left, 1);
                if (nl == std::string::npos) break;
                pos = nl + 1;
            }
        }
    })->setShrink(0.f));
    return root;
}

/// 8 & 9. 纪念日倒数 / 事件倒计时（干净双栏排版，零灰框套娃）
Node buildDateEventCard(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h, bool anniversary) {
    const uint32_t accent = anniversary ? 0xFFFF4F79u : p.amber;
    const Icon icon = anniversary ? Icon::HeartFilled : Icon::Lap;
    const std::string tagStr = anniversary ? (s.eventDaysDelta < 0 ? island::i18n::trCStr(island::i18n::TextKey::WidgetAnnivTogether) : island::i18n::trCStr(island::i18n::TextKey::WidgetAnnivTitle)) : island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownTitle);
    const std::string title = s.eventTitle.empty() ? (anniversary ? island::i18n::trCStr(island::i18n::TextKey::WidgetAnnivSpecialDay) : island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownMilestone)) : s.eventTitle;
    const int absDays = std::abs(s.eventDaysDelta);
    const std::string numStr = s.hasEventDate ? std::to_string(absDays) : "—";
    const std::string unitStr = !s.hasEventDate ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatusUnset) : (anniversary ? (s.eventDaysDelta < 0 ? island::i18n::trCStr(island::i18n::TextKey::WidgetDateDaysAgo) : island::i18n::trCStr(island::i18n::TextKey::WidgetDateDaysLeft)) : island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownDaysLeftShort));

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        left->add(iconNode(icon, 16.f, accent, 2.f));
        left->add(UiNode::label(title, 13.5f, 600, p.textPrimary));
        root->add(left);
        root->add(UiNode::label(numStr + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpDay), 17.f, 700, accent));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        top->add(UiNode::box()->setSize(24.f, 24.f)->setBg(withAlpha(accent, 0.16f), 12.f)->setShrink(0.f)
                     ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(icon, 12.f, accent, 1.9f)));
        top->add(UiNode::label(title, 13.5f, 700, p.textPrimary)->setGrow(1.f));
        root->add(top);

        auto mid = UiNode::row()->setGap(4.f)->setAlign(Align::End);
        mid->add(UiNode::label(numStr, absDays >= 1000 ? 32.f : 40.f, 700, p.textPrimary)->setLineHeight(0.95f));
        mid->add(UiNode::label(unitStr, 12.5f, 600, accent)->setLineHeight(1.35f));
        root->add(mid);

        root->add(UiNode::label(s.hasEventDate ? s.eventDate : island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownRcSet), 11.5f, 500, p.textSecondary));
        return root;
    }

    // 宽卡 / 大卡：左信息区 + 发丝竖线 + 右大数字焦距区
    auto root = UiNode::row()->setPadXY(20.f, 18.f)->setGap(18.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    auto badge = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
    badge->add(UiNode::box()->setSize(26.f, 26.f)->setBg(withAlpha(accent, 0.16f), 13.f)->setShrink(0.f)
                   ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(icon, 13.f, accent, 1.9f)));
    badge->add(UiNode::label(tagStr, 12.f, 700, accent));
    left->add(badge);
    left->add(UiNode::label(title, 20.f, 700, p.textPrimary, TextAlign::Left, 2)->setLineHeight(1.2f));
    left->add(UiNode::label(s.hasEventDate ? (island::i18n::trStr(island::i18n::TextKey::WidgetCountdownTargetDatePrefix) + s.eventDate) : island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownRcSet), 12.f, 500, p.textSecondary));
    root->add(left);

    root->add(UiNode::box()->setSize(1.f, h - 46.f)->setBg(p.divider)->setShrink(0.f));

    auto right = UiNode::col()->setWidth(96.f)->setShrink(0.f)->setGap(4.f)->setAlign(Align::Center)->setJustify(Justify::Center);
    right->add(UiNode::label(numStr, absDays >= 1000 ? 34.f : 46.f, 700, accent, TextAlign::Center)->setLineHeight(0.95f));
    right->add(UiNode::label(unitStr, 12.f, 600, p.textSecondary, TextAlign::Center));
    root->add(right);
    return root;
}

Node buildAnniversaryWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDateEventCard(s, p, w, h, true);
}

Node buildCountdownWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDateEventCard(s, p, w, h, false);
}

/// 10. 日程倒计时（左侧 3.5dp 苹果红事件竖线 + 右侧拆行倒计时读数）
Node buildScheduleWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.eventTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetDeadlineImportant) : s.eventTitle;
    const std::string leftTxt = s.eventLeftText.empty() ? (s.hasEventDate ? island::i18n::trCStr(island::i18n::TextKey::CommonCalStartingSoon) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatusUnconfigured)) : s.eventLeftText;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        left->add(UiNode::box()->setSize(3.5f, 24.f)->setBg(p.red, 2.f)->setShrink(0.f));
        left->add(UiNode::label(title, 13.5f, 600, p.textPrimary));
        root->add(left);
        root->add(UiNode::label(leftTxt, 13.f, 700, p.red));
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(14.f)->setAlign(Align::Center);
    root->add(UiNode::box()->setSize(4.f, h - 36.f)->setBg(p.red, 2.f)->setShrink(0.f));

    auto mid = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    mid->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetCountdownUpcoming), 11.5f, 700, p.red));
    auto titleBox = UiNode::col()->setGap(4.f);
    titleBox->add(UiNode::label(title, w >= 260.f ? 19.f : 16.f, 700, p.textPrimary, TextAlign::Left, 2)->setLineHeight(1.2f));
    titleBox->add(UiNode::label(s.hasEventDate ? s.eventDate : island::i18n::trCStr(island::i18n::TextKey::WidgetDeadlineRcSet), 11.5f, 500, p.textSecondary));
    mid->add(titleBox);
    if (w < 260.f) {
        mid->add(pillTag(leftTxt, withAlpha(p.red, 0.16f), p.red, 11.5f)->setAlignSelf(Align::Start));
    } else {
        mid->add(pillTag(s.hasEventDate ? island::i18n::trCStr(island::i18n::TextKey::WidgetDeadlineReminderOn) : island::i18n::trCStr(island::i18n::TextKey::WidgetDeadlineUnset), withAlpha(p.red, 0.14f), p.red, 11.f)->setAlignSelf(Align::Start));
    }
    root->add(mid);

    if (w >= 260.f) {
        root->add(UiNode::box()->setSize(1.f, h - 46.f)->setBg(p.divider)->setShrink(0.f));
        std::string topBig = leftTxt;
        std::string botSub = island::i18n::trCStr(island::i18n::TextKey::WidgetDeadlineTimeLeft);
        const std::string dayMark = island::i18n::trCStr(island::i18n::TextKey::WidgetUnitDay);
        const auto dayPos = leftTxt.find(dayMark);
        if (dayPos != std::string::npos) {
            topBig = leftTxt.substr(0, dayPos + dayMark.size());
            size_t rest = dayPos + dayMark.size();
            while (rest < leftTxt.size() && leftTxt[rest] == ' ') ++rest;
            if (rest < leftTxt.size()) botSub = leftTxt.substr(rest);
        } else if (const auto pos = leftTxt.find(' '); pos != std::string::npos) {
            topBig = leftTxt.substr(0, pos);
            botSub = leftTxt.substr(pos + 1);
        }
        auto right = UiNode::col()->setWidth(96.f)->setShrink(0.f)->setGap(4.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        right->add(UiNode::label(topBig, 26.f, 700, p.red, TextAlign::Center)->setLineHeight(1.05f));
        right->add(UiNode::label(botSub, 12.f, 600, p.textSecondary, TextAlign::Center));
        root->add(right);
    }
    return root;
}

/// 11. 今日概览（轻盈 Bento 信息面：大时钟 + 下条待办 + 硬件细条，零套娃盒）
Node buildTodayWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto lun = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string nextTodo = s.todos.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetAgendaClearNoTodo) : s.todos[0].title;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(clockText(s.now), 22.f, 600, p.textPrimary));
        if (w >= 200.f) root->add(UiNode::label(nextTodo, 12.5f, 500, p.textSecondary)->setGrow(1.f));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetTodayTitle) : s.widgetTitle, 13.5f, 700, p.textPrimary));
    if (wide) {
        head->add(UiNode::label(std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitDaySp) +
                                    weekdayZh(s.now.wDayOfWeek) + " · " + wideToUtf8(lun.monthName + lun.dayName),
                                11.5f, 600, p.red));
    }
    root->add(head);

    auto body = UiNode::row()->setGap(16.f)->setAlign(Align::Center)->setGrow(1.f);
    auto left = UiNode::col()->setGrow(1.f)->setGap(6.f)->setJustify(Justify::Center);
    left->add(UiNode::label(clockText(s.now), wide ? 42.f : 34.f, 300, p.textPrimary)->setLineHeight(1.0f));
    auto todoLine = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    todoLine->add(UiNode::box()->setSize(3.f, 13.f)->setBg(s.todos.empty() ? p.blue : p.red, 1.5f)->setShrink(0.f));
    todoLine->add(UiNode::label(nextTodo, 12.f, 500, p.textSecondary)->setGrow(1.f));
    left->add(todoLine);
    body->add(left);

    if (wide) {
        body->add(UiNode::box()->setSize(1.f, 78.f)->setBg(p.divider)->setShrink(0.f));
        auto stats = UiNode::col()->setWidth(122.f)->setShrink(0.f)->setGap(9.f)->setJustify(Justify::Center);
        struct MiniStat { const char* name; float val; uint32_t col; };
        const float bat = s.hostBatteryPct >= 0 ? static_cast<float>(s.hostBatteryPct) : s.diskPct;
        const char* thirdName = s.hostBatteryPct >= 0 ? island::i18n::trCStr(island::i18n::TextKey::CommonSysBattery) : island::i18n::trCStr(island::i18n::TextKey::CommonSysDisk);
        const MiniStat rows[3] = {
            {"CPU", s.cpuPct, p.blue},
            {island::i18n::trCStr(island::i18n::TextKey::CommonSysMemory), s.memPct, p.green},
            {thirdName, bat, p.amber},
        };
        for (const auto& r : rows) {
            auto rCol = UiNode::col()->setGap(3.f);
            auto lbl = UiNode::row()->setJustify(Justify::SpaceBetween);
            lbl->add(UiNode::label(r.name, 11.f, 600, p.textSecondary));
            lbl->add(UiNode::label(percentText(r.val), 11.f, 700, p.textPrimary));
            rCol->add(lbl);
            rCol->add(slimProgressBar(122.f, 5.f, r.val < 0.f ? 0.f : r.val / 100.f, r.col, p.trackBg));
            stats->add(rCol);
        }
        body->add(stats);
    }
    root->add(body);
    return root;
}

/// 12. 极简周历（严格原创：周一打头 + 圆角方块今日高亮 + 底部待办预览）
Node buildMiniCalendarWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(std::to_string(s.now.wMonth) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitMonth) + std::to_string(s.now.wDay) + island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSun), 18.f, 700, p.textPrimary));
        root->add(pillTag(weekdayZh(s.now.wDayOfWeek), withAlpha(p.red, 0.16f), p.red, 11.f));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label(std::to_string(s.now.wYear) + island::i18n::trStr(island::i18n::TextKey::WidgetUnitYear) + std::to_string(s.now.wMonth) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitMonth), 13.5f, 700, p.textPrimary));
    head->add(UiNode::label(weekdayZh(s.now.wDayOfWeek), 11.5f, 700, p.red));
    root->add(head);

    const float stripW = w - 32.f;
    root->add(UiNode::custom(stripW, 56.f, [now = s.now, p, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        (void)ch;
        const const char* kWk[7] = {island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortMon), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortTue), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortWed), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortThu), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortFri), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSat), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSun)};
        const int todayMonIdx = (static_cast<int>(now.wDayOfWeek) + 6) % 7;
        const float cellW = cw / 7.f;
        const int prevDays = daysInMonth(now.wMonth == 1 ? now.wYear - 1 : now.wYear, now.wMonth == 1 ? 12 : now.wMonth - 1);
        const int currDays = daysInMonth(now.wYear, now.wMonth);
        for (int i = 0; i < 7; ++i) {
            const float cx = x + cellW * static_cast<float>(i);
            const bool isToday = (i == todayMonIdx);
            const bool weekend = (i >= 5);
            drawTextBlock(c, kWk[i], cx, y, cellW, 16.f, 10.5f, 600, weekend ? p.textMuted : p.textSecondary, TextAlign::Center, 1);
            int d = static_cast<int>(now.wDay) - todayMonIdx + i;
            if (d < 1) d += prevDays;
            if (d > currDays) d -= currDays;
            if (isToday) {
                const float side = wide ? 28.f : 20.f;
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx + (cellW - side) * 0.5f, y + 22.f, side, side), 7.f, 7.f),
                            fillPaint(p.red));
            }
            drawTextBlock(c, std::to_string(d), cx, y + 24.f, cellW, 24.f, wide ? 14.5f : 12.f,
                          isToday ? 700 : 600, isToday ? p.onAccent : (weekend ? p.textSecondary : p.textPrimary), TextAlign::Center, 1);
        }
    })->setShrink(0.f));

    root->add(UiNode::divider(p.divider));
    const std::string agenda = s.todos.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetTodoNoneScheduled) : (island::i18n::trStr(island::i18n::TextKey::WidgetTodoNextPrefix) + s.todos[0].title);
    root->add(UiNode::label(agenda, 11.5f, 500, p.textSecondary));
    return root;
}

/// 13. 极简番茄钟（温暖番茄红 60 格刻度精密计时 + 真实一键开始/暂停/重置）
Node buildPomodoroWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string clock = s.focusActive && !s.focusClock.empty() ? s.focusClock : fmt2(std::max(1, s.focusMinutes)) + ":00";
    const float frac = s.focusActive ? std::clamp(s.focusProgress, 0.f, 1.f) : 0.f;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(clock, 20.f, 700, p.textPrimary));
        root->add(roundButton(s.focusRunning ? Icon::Pause : Icon::Play, 34.f, p.red, p.onAccent, makeWidgetActionHitTag(WidgetActionId::FocusToggle)));
        return root;
    }

    auto tomatoDial = [&](float dia) {
        return UiNode::custom(dia, dia, [=, red = p.red](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float r = std::min(dw, dh) * 0.5f - 4.f;
            for (int i = 0; i < 60; ++i) {
                const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
                const bool lit = (static_cast<float>(i) / 60.f) <= frac;
                const bool major = (i % 5 == 0);
                const float r0 = r - (major ? 7.f : 4.f);
                c.drawLine(cx + std::cos(a) * r0, cy + std::sin(a) * r0,
                           cx + std::cos(a) * r, cy + std::sin(a) * r,
                           strokePaint(lit ? red : p.trackBg, major ? 1.8f : 1.0f));
            }
            const SkRect oval = SkRect::MakeLTRB(cx - (r - 10.f), cy - (r - 10.f), cx + (r - 10.f), cy + (r - 10.f));
            c.drawArc(oval, -90.f, 360.f, false, strokePaint(p.trackBg, 4.f));
            if (frac > 0.01f) c.drawArc(oval, -90.f, 360.f * frac, false, strokePaint(red, 4.5f));
            drawTextBlock(c, clock, x + 8.f, cy - 15.f, dw - 16.f, 24.f, dia * 0.21f, 700, p.textPrimary, TextAlign::Center, 1);
            drawTextBlock(c, s.focusRunning ? island::i18n::trCStr(island::i18n::TextKey::WidgetFocusPomoTitle) : island::i18n::trCStr(island::i18n::TextKey::WidgetFocusCycle25), x + 8.f, cy + 10.f, dw - 16.f, 16.f, 10.f, 600, red, TextAlign::Center, 1);
        })->setShrink(0.f);
    };

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(12.f)->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(makeWidgetActionHitTag(WidgetActionId::FocusToggle));
        root->add(tomatoDial(std::min(w, h) - 24.f));
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 14.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(tomatoDial(std::min(126.f, h - 28.f)));
    auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    auto top = UiNode::col()->setGap(4.f);
    top->add(pillTag(s.focusRunning ? island::i18n::trCStr(island::i18n::TextKey::WidgetFocusInProgress) : island::i18n::trCStr(island::i18n::TextKey::WidgetFocusPomodoro), withAlpha(p.red, 0.16f), p.red, 11.f)->setAlignSelf(Align::Start));
    top->add(UiNode::label(s.focusPhase.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetFocusDeepRhythm) : s.focusPhase, 14.f, 700, p.textPrimary));
    right->add(top);
    auto btns = UiNode::row()->setGap(10.f)->setAlign(Align::Center);
    btns->add(roundButton(s.focusRunning ? Icon::Pause : Icon::Play, 38.f, p.red, p.onAccent, makeWidgetActionHitTag(WidgetActionId::FocusToggle)));
    btns->add(roundButton(Icon::Reset, 38.f, p.pillBg, p.textPrimary, makeWidgetActionHitTag(WidgetActionId::FocusReset)));
    right->add(btns);
    root->add(right);
    return root;
}

/// 14 & 15. 专注统计 / 用机时长（苹果健康风左数右环）
Node buildDurationStatsCard(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h, bool isFocus) {
    const int mins = isFocus ? s.focusTodayMinutes : s.screenTimeTodayMinutes;
    const int goal = std::max(1, s.focusGoalMinutes);
    const float ratio = mins < 0 ? 0.f : static_cast<float>(mins) / static_cast<float>(goal);
    const uint32_t accent = isFocus ? p.blue : (ratio > 1.f ? p.amber : 0xFF30C4D8u);
    const std::string title = s.widgetTitle.empty() ? (isFocus ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatsFocusToday) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatsScreenTime)) : s.widgetTitle;
    const std::string pctStr = mins < 0 ? "—" : std::to_string(static_cast<int>(std::lround(ratio * 100.f))) + "%";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(title, 12.5f, 600, p.textSecondary));
        root->add(UiNode::label(durationZh(mins), 17.f, 700, accent));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(title, 13.f, 700, p.textPrimary));
        root->add(UiNode::label(durationZh(mins), 23.f, 700, p.textPrimary)->setLineHeight(1.08f));
        auto bot = UiNode::col()->setGap(6.f);
        bot->add(slimProgressBar(w - 32.f, 6.f, ratio, accent, p.trackBg));
        bot->add(UiNode::label((isFocus ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatsGoalPrefix) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatsLimitPrefix)) + std::to_string(goal) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMinutes), 11.f, 500, p.textSecondary));
        root->add(bot);
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(16.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    left->add(UiNode::label(title, 13.5f, 700, p.textPrimary));
    left->add(UiNode::label(durationZh(mins), 30.f, 700, p.textPrimary)->setLineHeight(1.05f));
    std::string sub = (isFocus ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatsGoalPrefix) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatsLimitPrefix)) + std::to_string(goal) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMinutes);
    if (mins >= 0) {
        const int diff = std::abs(goal - mins);
        sub += (ratio > 1.f ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatsOverPrefix) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatsToGoalPrefix)) + std::to_string(diff) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMin);
    }
    left->add(UiNode::label(sub, 11.5f, 500, p.textSecondary));
    root->add(left);
    root->add(openArcGauge(96.f, 7.5f, ratio, accent, p.trackBg, pctStr, isFocus ? island::i18n::trCStr(island::i18n::TextKey::WidgetStatsAchieved) : island::i18n::trCStr(island::i18n::TextKey::WidgetStatsRatio), p));
    return root;
}

Node buildFocusStatsWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDurationStatsCard(s, p, w, h, true);
}

Node buildScreenTimeWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDurationStatsCard(s, p, w, h, false);
}

/// 16. 效率三环（同心三色精雕圆环：专注红 / 饮水蓝 / 待办绿）
Node buildActivityRingsWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float fFrac = s.focusTodayMinutes < 0 ? 0.f : static_cast<float>(s.focusTodayMinutes) / static_cast<float>(std::max(1, s.focusGoalMinutes));
    const float wFrac = s.hydrationDrankMl < 0 ? 0.f : static_cast<float>(s.hydrationDrankMl) / static_cast<float>(std::max(250, s.hydrationGoalMl));
    const float tFrac = s.todosTotalCount <= 0 ? 0.f : static_cast<float>(s.todosDoneCount) / static_cast<float>(s.todosTotalCount);

    auto triRings = [&](float side) {
        return UiNode::custom(side, side, [=, red = p.red, blue = p.blue, green = p.green](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float stroke = std::clamp(side * 0.088f, 6.f, 11.f);
            const float gap = stroke + 3.2f;
            const float r0 = std::min(dw, dh) * 0.5f - stroke * 0.6f;
            const std::array<std::pair<float, uint32_t>, 3> rings = {{{fFrac, red}, {wFrac, blue}, {tFrac, green}}};
            for (int i = 0; i < 3; ++i) {
                const float r = r0 - static_cast<float>(i) * gap;
                if (r <= 4.f) continue;
                const SkRect oval = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
                c.drawArc(oval, -90.f, 360.f, false, strokePaint(withAlpha(rings[i].second, 0.20f), stroke));
                const float clamped = std::clamp(rings[i].first, 0.f, 1.f);
                if (clamped > 0.01f) {
                    c.drawArc(oval, -90.f, 360.f * clamped, false, strokePaint(rings[i].second, stroke));
                }
            }
        })->setShrink(0.f);
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(triRings(std::min(52.f, h - 14.f)));
        if (w >= 160.f) root->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsTitle), 14.f, 700, p.textPrimary));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(triRings(102.f));
        auto leg = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        leg->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsFocus), 11.f, 700, p.red));
        leg->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsWater), 11.f, 700, p.blue));
        leg->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::CommonTodoTitle), 11.f, 700, p.green));
        root->add(leg);
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(20.f)->setAlign(Align::Center);
    root->add(triRings(std::min(118.f, h - 32.f)));
    auto legend = UiNode::col()->setGrow(1.f)->setGap(12.f)->setJustify(Justify::Center);
    auto rowItem = [&](const char* name, const std::string& val, uint32_t col) {
        auto r = UiNode::row()->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        l->add(UiNode::box()->setSize(8.f, 8.f)->setBg(col, 4.f)->setShrink(0.f));
        l->add(UiNode::label(name, 13.f, 600, p.textSecondary));
        r->add(l);
        r->add(UiNode::label(val, 14.f, 700, p.textPrimary));
        return r;
    };
    legend->add(rowItem(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsFocus), s.focusTodayMinutes < 0 ? "—" : std::to_string(s.focusTodayMinutes) + island::i18n::trCStr(island::i18n::TextKey::WidgetUnitSpMinutes), p.red));
    legend->add(rowItem(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsWater), s.hydrationDrankMl < 0 ? "—" : std::to_string(s.hydrationDrankMl) + " ml", p.blue));
    legend->add(rowItem(island::i18n::trCStr(island::i18n::TextKey::CommonTodoTitle), std::to_string(s.todosDoneCount) + " / " + std::to_string(s.todosTotalCount), p.green));
    root->add(legend);
    return root;
}

// ==================== 三、健康、生活与天气类（6 款） ====================

/// 17. 每日习惯打卡（本周 7 枚打卡印章）
Node buildHabitTrackerWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int goal = std::max(1, s.habitGoal);
    const int count = std::max(0, s.habitCount);
    const bool doneToday = count >= goal;
    const std::string title = s.habitTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetHabitTitle) : s.habitTitle;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(title, 13.5f, 700, p.textPrimary));
        root->add(pillTag(std::to_string(count) + " / " + std::to_string(goal),
                          withAlpha(p.green, doneToday ? 0.24f : 0.14f), p.green, 11.5f));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label(title, 14.f, 700, p.textPrimary));
    head->add(pillTag(std::to_string(count) + " / " + std::to_string(goal),
                      withAlpha(p.green, doneToday ? 0.24f : 0.14f), p.green, 11.f));
    root->add(head);

    if (!wide) {
        auto mid = UiNode::row()->setGap(4.f)->setAlign(Align::End);
        mid->add(UiNode::label(std::to_string(count), 36.f, 700, p.textPrimary)->setLineHeight(0.95f));
        mid->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetHabitTimesUnit), 13.f, 600, p.textSecondary)->setLineHeight(1.3f));
        root->add(mid);
    } else {
        root->add(UiNode::label(doneToday ? island::i18n::trCStr(island::i18n::TextKey::WidgetHabitStreakKeep) : island::i18n::trCStr(island::i18n::TextKey::WidgetHabitWeekStampsFull), 12.f, 500, p.textSecondary));
    }

    const float stripW = w - 36.f;
    const float stripH = wide ? 56.f : 28.f;
    root->add(UiNode::custom(stripW, stripH, [now = s.now, p, doneToday, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        (void)ch;
        const const char* kWk[7] = {island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortMon), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortTue), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortWed), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortThu), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortFri), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSat), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayShortSun)};
        const int todayIdx = (static_cast<int>(now.wDayOfWeek) + 6) % 7;
        const float slotW = cw / 7.f;
        const float r = wide ? 15.f : 7.5f;
        const float cy = y + r + 2.f;
        for (int i = 0; i < 7; ++i) {
            const float cx = x + slotW * (static_cast<float>(i) + 0.5f);
            const bool isToday = (i == todayIdx);
            const bool checked = isToday && doneToday;
            if (checked) {
                c.drawCircle(cx, cy, r, fillPaint(p.green));
                glyphs::drawIcon(c, Icon::Check, cx, cy, r * 1.1f, p.onAccent, 2.2f);
            } else {
                c.drawCircle(cx, cy, r, fillPaint(p.trackBg));
                if (isToday) c.drawCircle(cx, cy, r, strokePaint(p.green, 1.8f));
            }
            if (wide) {
                drawTextBlock(c, kWk[i], cx - 12.f, cy + r + 6.f, 24.f, 16.f, 11.f,
                              isToday ? 700 : 500, isToday ? p.green : p.textSecondary, TextAlign::Center, 1);
            }
        }
    })->setShrink(0.f));
    return root;
}

/// 18 & 19. 饮水打卡 / 饮水记录（左侧大数字+加水交互胶囊 + 右侧竖向水位波浪舱）
Node buildWaterWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int goal = std::max(250, s.hydrationGoalMl);
    const int drank = std::max(0, s.hydrationDrankMl);
    const float frac = std::clamp(static_cast<float>(drank) / static_cast<float>(goal), 0.f, 1.f);
    const uint32_t aqua = 0xFF2AA8FFu;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        l->add(iconNode(Icon::Drop, 18.f, aqua, 2.f));
        l->add(UiNode::label(std::to_string(drank) + " ml", 16.f, 700, p.textPrimary));
        root->add(l);
        root->add(roundButton(Icon::Plus, 32.f, aqua, p.onAccent, makeWidgetActionHitTag(WidgetActionId::HydrationRecord)));
        return root;
    }

    auto waterTank = [&](float tw, float th) {
        return UiNode::custom(tw, th, [frac, aqua, p](SkCanvas& c, float x, float y, float bw, float bh) {
            const float rr = std::min(16.f, bw * 0.36f);
            const SkRRect clip = SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), rr, rr);
            c.save();
            c.clipRRect(clip, true);
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), fillPaint(withAlpha(aqua, p.dark ? 0.12f : 0.10f)));
            const float fillH = std::max(10.f, bh * frac);
            const float waterY = y + bh - fillH;
            SkPathBuilder wave;
            wave.moveTo(x, y + bh);
            wave.lineTo(x, waterY);
            for (int i = 0; i <= 16; ++i) {
                const float t = static_cast<float>(i) / 16.f;
                const float wy = waterY + std::sin(t * kPi * 2.f) * 3.f;
                wave.lineTo(x + bw * t, wy);
            }
            wave.lineTo(x + bw, y + bh);
            wave.close();
            SkColor4f cols[2] = {SkColor4f::FromColor(withAlpha(aqua, 0.85f)), SkColor4f::FromColor(withAlpha(p.blue, 0.95f))};
            SkPoint pts[2] = {{x, waterY}, {x, y + bh}};
            SkPaint wp;
            wp.setAntiAlias(true);
            wp.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
            c.drawPath(wave.detach(), wp);
            // 侧面水位刻度线
            for (int i = 1; i <= 3; ++i) {
                const float ly = y + bh * (static_cast<float>(i) * 0.25f);
                c.drawLine(x + bw - 10.f, ly, x + bw - 4.f, ly, strokePaint(withAlpha(0xFFFFFFFFu, 0.35f), 1.f));
            }
            c.restore();
            c.drawRRect(clip, strokePaint(withAlpha(aqua, 0.32f), 1.f));
            drawTextBlock(c, std::to_string(static_cast<int>(std::lround(frac * 100.f))) + "%",
                          x, y + bh * 0.5f - 9.f, bw, 18.f, 12.f, 700, frac > 0.52f ? 0xFFFFFFFFu : p.textPrimary, TextAlign::Center, 1);
        })->setShrink(0.f);
    };

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(15.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        auto lbl = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
        lbl->add(iconNode(Icon::Drop, 15.f, aqua, 2.f));
        lbl->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetRingsWater), 13.f, 700, p.textPrimary));
        top->add(lbl);
        top->add(roundButton(Icon::Plus, 26.f, aqua, p.onAccent, makeWidgetActionHitTag(WidgetActionId::HydrationRecord)));
        root->add(top);
        auto mid = UiNode::row()->setGap(3.f)->setAlign(Align::End);
        mid->add(UiNode::label(std::to_string(drank), 28.f, 700, p.textPrimary)->setLineHeight(1.0f));
        mid->add(UiNode::label("ml", 12.f, 600, p.textSecondary)->setLineHeight(1.3f));
        root->add(mid);
        root->add(slimProgressBar(w - 30.f, 7.f, frac, aqua, p.trackBg));
        root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetStatsGoalPrefix) + std::to_string(goal) + " ml", 11.f, 500, p.textSecondary));
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(16.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 32.f);
    auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    head->add(iconNode(Icon::Drop, 16.f, aqua, 2.f));
    head->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetWaterToday), 13.5f, 700, p.textPrimary));
    left->add(head);

    auto num = UiNode::row()->setGap(5.f)->setAlign(Align::End);
    num->add(UiNode::label(std::to_string(drank), 34.f, 700, p.textPrimary)->setLineHeight(0.95f));
    num->add(UiNode::label("/ " + std::to_string(goal) + " ml", 12.5f, 500, p.textSecondary)->setLineHeight(1.35f));
    left->add(num);

    auto addBtn = UiNode::row()->setPadXY(12.f, 6.f)->setGap(5.f)->setBg(withAlpha(aqua, 0.18f), 99.f)
                      ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(makeWidgetActionHitTag(WidgetActionId::HydrationRecord));
    addBtn->add(iconNode(Icon::Plus, 12.f, aqua, 2.2f));
    addBtn->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetWaterAddCup), 11.5f, 700, aqua));
    auto btnWrap = UiNode::row();
    btnWrap->add(addBtn);
    left->add(btnWrap);
    root->add(left);
    root->add(waterTank(64.f, h - 32.f));
    return root;
}

/// 20. 白噪音氛围（12 根对称细腻律动声纹柱 + 真实播放控制按钮）
Node buildWhiteNoiseWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const bool playing = s.whiteNoisePlaying;
    const std::string title = s.whiteNoiseTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetNoiseAmbient) : s.whiteNoiseTitle;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        l->add(iconNode(Icon::Waveform, 18.f, playing ? p.blue : p.textSecondary, 2.f));
        l->add(UiNode::label(title, 13.5f, 600, p.textPrimary));
        root->add(l);
        root->add(roundButton(playing ? Icon::Pause : Icon::Play, 32.f, playing ? p.blue : p.pillBg,
                              playing ? p.onAccent : p.textPrimary, makeWidgetActionHitTag(WidgetActionId::WhiteNoiseToggle)));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    l->add(iconNode(Icon::Waveform, 16.f, playing ? p.blue : p.textSecondary, 2.f));
    l->add(UiNode::label(title, 14.f, 700, p.textPrimary));
    head->add(l);
    head->add(pillTag(playing ? island::i18n::trCStr(island::i18n::TextKey::WidgetNoisePlaying) : island::i18n::trCStr(island::i18n::TextKey::WidgetFocusPaused), playing ? withAlpha(p.green, 0.18f) : p.pillBg,
                      playing ? p.green : p.textSecondary, 11.f));
    root->add(head);

    auto mid = UiNode::row()->setGap(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    const float eqW = wide ? (w - 98.f) : (w - 36.f);
    mid->add(UiNode::custom(eqW, 50.f, [playing, p, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        static constexpr float kAmp[12] = {0.28f, 0.56f, 0.42f, 0.86f, 0.64f, 0.98f, 0.72f, 0.90f, 0.50f, 0.76f, 0.38f, 0.30f};
        const int n = wide ? 12 : 7;
        const float gap = 6.f;
        const float bw = std::min(8.f, (cw - gap * static_cast<float>(n - 1)) / static_cast<float>(n));
        const float totalW = bw * static_cast<float>(n) + gap * static_cast<float>(n - 1);
        const float ox = x + (cw - totalW) * 0.5f;
        const float midY = y + ch * 0.5f;
        for (int i = 0; i < n; ++i) {
            const float bh = (playing ? kAmp[i] : 0.24f) * ch;
            const float bx = ox + static_cast<float>(i) * (bw + gap);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, midY - bh * 0.5f, bw, bh), bw * 0.5f, bw * 0.5f),
                        fillPaint(playing ? p.blue : p.trackBg));
        }
    })->setShrink(0.f));
    if (wide) {
        mid->add(roundButton(playing ? Icon::Pause : Icon::Play, 44.f, playing ? p.blue : p.pillBg,
                             playing ? p.onAccent : p.textPrimary, makeWidgetActionHitTag(WidgetActionId::WhiteNoiseToggle)));
    }
    root->add(mid);

    auto bot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    bot->add(UiNode::label(playing ? island::i18n::trCStr(island::i18n::TextKey::WidgetNoisePlayingDesc) : island::i18n::trCStr(island::i18n::TextKey::WidgetNoiseClickStart), 11.5f, 500, p.textSecondary));
    if (!wide) {
        bot->add(roundButton(playing ? Icon::Pause : Icon::Play, 28.f, playing ? p.blue : p.pillBg,
                             playing ? p.onAccent : p.textPrimary, makeWidgetActionHitTag(WidgetActionId::WhiteNoiseToggle)));
    }
    root->add(bot);
    return root;
}

/// 21. 昼夜日照（天文正弦太阳轨迹弧 + 地平线 + 实时太阳光晕点）
Node buildDaylightWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float curHour = static_cast<float>(s.now.wHour) + static_cast<float>(s.now.wMinute) / 60.f;
    const float sunrise = 6.45f;
    const float sunset = 17.85f;
    const bool isDay = (curHour >= sunrise && curHour <= sunset);
    const std::string city = s.weatherCity.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightLocal) : s.weatherCity;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(iconNode(isDay ? Icon::Sun : Icon::Moon, 18.f, isDay ? p.amber : p.purple, 2.f));
        root->add(UiNode::label(isDay ? island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightSunsetSample) : island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightSunriseSample), 14.f, 700, p.textPrimary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    l->add(iconNode(isDay ? Icon::Sun : Icon::Moon, 15.f, isDay ? p.amber : p.purple, 2.f));
    l->add(UiNode::label(city, 13.5f, 700, p.textPrimary));
    head->add(l);
    head->add(UiNode::label(isDay ? island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightDaytime) : island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightStarryNight), 11.5f, 600, isDay ? p.amber : p.purple));
    root->add(head);

    const float chartW = w - 36.f;
    const float chartH = h >= 260.f ? 170.f : 72.f;
    root->add(UiNode::custom(chartW, chartH, [curHour, isDay, p](SkCanvas& c, float x, float y, float cw, float ch) {
        const float horizY = y + ch * 0.58f;
        const float amp = ch * 0.40f;
        // 细地平线
        c.drawLine(x, horizY, x + cw, horizY, strokePaint(p.divider, 1.f));
        // 正弦太阳轨迹（0..24h，12h 最高）
        SkPathBuilder dayPb, nightPb;
        bool inDay = false, inNight = false;
        const int steps = 48;
        for (int i = 0; i <= steps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            const float hr = t * 24.f;
            const float px = x + cw * t;
            const float py = horizY - std::sin((hr - 6.f) / 24.f * 2.f * kPi) * amp;
            if (py <= horizY) {
                if (!inDay) { dayPb.moveTo(px, py); inDay = true; } else dayPb.lineTo(px, py);
                inNight = false;
            } else {
                if (!inNight) { nightPb.moveTo(px, py); inNight = true; } else nightPb.lineTo(px, py);
                inDay = false;
            }
        }
        c.drawPath(nightPb.detach(), strokePaint(withAlpha(p.purple, 0.55f), 2.f));
        c.drawPath(dayPb.detach(), strokePaint(p.amber, 2.5f));

        // 当前太阳/月亮位置点
        const float st = curHour / 24.f;
        const float sx = x + cw * st;
        const float sy = horizY - std::sin((curHour - 6.f) / 24.f * 2.f * kPi) * amp;
        const uint32_t dotCol = isDay ? p.amber : p.purple;
        c.drawCircle(sx, sy, 8.5f, fillPaint(withAlpha(dotCol, 0.28f)));
        c.drawCircle(sx, sy, 4.5f, fillPaint(dotCol));
    })->setShrink(0.f));

    auto foot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    foot->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightSunriseSample), 11.5f, 600, p.textSecondary));
    if (wide) foot->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightDurationSample), 11.f, 500, p.textMuted));
    foot->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetDaylightSunsetSample), 11.5f, 600, p.textSecondary));
    root->add(foot);
    return root;
}

/// 22. 多维气象预报（顶部实况 + 多日温区彩条预报列表）
Node buildWeatherForecastWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (!s.hasWeather) {
        return emptyState(Icon::Sun, s.weatherCity.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetWeatherMultiForecast) : s.weatherCity, island::i18n::trCStr(island::i18n::TextKey::WidgetWeatherWaitingData), p, w, p.amber);
    }
    if (h < 100.f) {
        return buildWeatherWidget(s, p, w, h);
    }
    const bool tall = h >= 260.f;
    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setGap(8.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto left = UiNode::row()->setGap(10.f)->setAlign(Align::Center);
    left->add(weatherNode(s.weatherCode, s.weatherIsDay, 30.f, p));
    auto info = UiNode::col()->setGap(1.f);
    info->add(UiNode::label(s.weatherCity.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetClockLocal) : s.weatherCity, 13.5f, 700, p.textPrimary));
    std::string sub = weatherText(s.weatherCode, s.weatherIsDay);
    if (s.weatherHumidity != kMissing) sub += island::i18n::trStr(island::i18n::TextKey::WidgetWeatherHumiditySep) + std::to_string(s.weatherHumidity) + "%";
    info->add(UiNode::label(sub, 11.f, 500, p.textSecondary));
    left->add(info);
    head->add(left);
    head->add(UiNode::label(std::to_string(s.weatherTemp) + "°", 28.f, 300, p.textPrimary));
    root->add(head);

    root->add(UiNode::divider(p.divider));

    std::vector<DailyForecast> days = s.weatherDaily;
    if (days.empty()) {
        const int base = s.weatherTemp;
        days = {
            {island::i18n::trCStr(island::i18n::TextKey::CommonDayToday), base - 4, base + 3, s.weatherCode},
            {island::i18n::trCStr(island::i18n::TextKey::CommonDayTomorrow), base - 3, base + 4, 1},
            {island::i18n::trCStr(island::i18n::TextKey::CommonDayDayAfter), base - 5, base + 2, 2},
            {island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayThu), base - 2, base + 5, 0},
            {island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayFri), base - 3, base + 3, 1},
        };
    }
    int lowest = days[0].low, highest = days[0].high;
    for (const auto& d : days) {
        lowest = std::min(lowest, d.low);
        highest = std::max(highest, d.high);
    }
    const size_t maxRows = tall ? std::min<size_t>(5, days.size()) : std::min<size_t>(3, days.size());
    auto list = UiNode::col()->setGap(tall ? 10.f : 6.f)->setGrow(1.f)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < maxRows; ++i) {
        list->add(dailyRow(days[i], lowest, highest, p, wide ? 108.f : 42.f));
    }
    root->add(list);
    return root;
}

// ==================== 四、硬件、系统与工具类（13 款） ====================

/// 23. 电量（本机 28° 缺口精雕电池环 + 外设联动电量条）
Node buildBatteryWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int pct = s.hostBatteryPct;
    const bool valid = (pct >= 0);
    const uint32_t col = !valid ? p.textMuted : (pct <= 20 ? p.red : (s.hostBatteryCharging ? p.amber : p.green));
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(iconNode(Icon::Bolt, 18.f, col, 2.f));
        root->add(UiNode::label(valid ? std::to_string(pct) + "%" : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryAc), 16.f, 700, p.textPrimary));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(ringNode(86.f, 8.f, valid ? pct / 100.f : 1.f, col, p.trackBg, Icon::Bolt, col));
        root->add(UiNode::label(valid ? std::to_string(pct) + "%" : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryAc), 18.f, 700, p.textPrimary, TextAlign::Center));
        root->add(UiNode::label(valid ? (s.hostBatteryCharging ? island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryChargingNow) : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryPcLevel)) : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryDesktopPower), 11.f, 500, p.textSecondary, TextAlign::Center));
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(ringNode(102.f, 8.5f, valid ? pct / 100.f : 1.f, col, p.trackBg, Icon::Bolt, col));
    auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    auto top = UiNode::col()->setGap(2.f);
    top->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryPcPower), 12.f, 600, p.textSecondary));
    top->add(UiNode::label(valid ? std::to_string(pct) + "%" : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryAc), 30.f, 700, p.textPrimary)->setLineHeight(1.05f));
    right->add(top);
    if (!s.devices.empty()) {
        auto sub = UiNode::col()->setGap(5.f);
        for (size_t i = 0; i < std::min<size_t>(2, s.devices.size()); ++i) {
            const auto& dev = s.devices[i];
            auto row = UiNode::row()->setJustify(Justify::SpaceBetween);
            row->add(UiNode::label(dev.name, 11.5f, 500, p.textSecondary)->setGrow(1.f));
            row->add(UiNode::label(std::to_string(dev.percent) + "%", 11.5f, 700, dev.percent <= 20 ? p.red : p.green));
            sub->add(row);
        }
        right->add(sub);
    } else {
        right->add(pillTag(valid ? (s.hostBatteryCharging ? island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryFastCharging) : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryGoodHealth)) : island::i18n::trCStr(island::i18n::TextKey::WidgetBatteryStablePower),
                           withAlpha(col, 0.16f), col, 11.f));
    }
    root->add(right);
    return root;
}

/// 24. 存储空间（本地真实磁盘容量环 + 多分区进度条）
Node buildStorageWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (s.storageDisks.empty()) {
        return emptyState(Icon::Disk, island::i18n::trCStr(island::i18n::TextKey::WidgetStorageTitle), island::i18n::trCStr(island::i18n::TextKey::WidgetStorageReading), p, w, p.blue);
    }
    const auto& mainDisk = s.storageDisks[0];
    const float freeGb = std::max(0.f, mainDisk.totalGb - mainDisk.usedGb);
    const uint32_t col = mainDisk.usedPct >= 85.f ? p.red : p.blue;
    char freeBuf[32]{};
    std::snprintf(freeBuf, sizeof(freeBuf), island::i18n::trCStr(island::i18n::TextKey::WidgetStorageGbFreePrintf), freeGb);

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetStorageDiskPrefix) + mainDisk.drive, 14.f, 700, p.textPrimary));
        root->add(UiNode::label(freeBuf, 13.f, 600, col));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(ringNode(84.f, 7.5f, mainDisk.usedPct / 100.f, col, p.trackBg, Icon::Disk, p.textPrimary));
        root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetStorageLocalDiskPrefix) + mainDisk.drive, 13.f, 700, p.textPrimary, TextAlign::Center));
        root->add(UiNode::label(freeBuf, 11.5f, 500, p.textSecondary, TextAlign::Center));
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(ringNode(98.f, 8.f, mainDisk.usedPct / 100.f, col, p.trackBg, Icon::Disk, p.textPrimary));
    auto list = UiNode::col()->setGrow(1.f)->setGap(10.f)->setJustify(Justify::Center);
    const size_t n = std::min<size_t>(h >= 260.f ? 3 : 2, s.storageDisks.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& dk = s.storageDisks[i];
        const uint32_t dc = dk.usedPct >= 85.f ? p.red : (i == 0 ? p.blue : p.green);
        char cap[48]{};
        std::snprintf(cap, sizeof(cap), "%.0f / %.0f GB", dk.usedGb, dk.totalGb);
        auto item = UiNode::col()->setGap(4.f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        top->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetStorageDiskPrefix) + dk.drive, 13.f, 700, p.textPrimary));
        top->add(UiNode::label(cap, 11.5f, 500, p.textSecondary));
        item->add(top);
        item->add(slimProgressBar(w - 156.f, 6.f, dk.usedPct / 100.f, dc, p.trackBg));
        list->add(item);
    }
    root->add(list);
    return root;
}

/// 25. 性能探针 Pro（顶部四核实时数值 + 底部无框 CPU 实时波形）
Node buildSystemProWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f || w < 260.f) {
        return buildSystemWidget(s, p, w, h);
    }
    auto root = UiNode::col()->setPadXY(18.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Cpu, 15.f, p.blue, 2.f));
    hL->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetSysProbePro), 13.5f, 700, p.textPrimary));
    head->add(hL);
    if (s.cpuTempC >= 0.f) {
        head->add(pillTag(std::to_string(static_cast<int>(std::lround(s.cpuTempC))) + "°C",
                          withAlpha(p.amber, 0.16f), p.amber, 11.f));
    }
    root->add(head);

    struct Metric { const char* name; float val; uint32_t col; };
    const Metric ms[4] = {
        {"CPU", s.cpuPct, p.blue},
        {island::i18n::trCStr(island::i18n::TextKey::CommonSysMemory), s.memPct, p.green},
        {"GPU", s.gpuPct, p.purple},
        {island::i18n::trCStr(island::i18n::TextKey::CommonSysDisk), s.diskPct, p.amber},
    };
    auto row = UiNode::row()->setGap(10.f)->setJustify(Justify::SpaceBetween);
    const float colW = (w - 36.f - 30.f) * 0.25f;
    for (const auto& m : ms) {
        auto cell = UiNode::col()->setGrow(1.f)->setGap(3.f);
        cell->add(UiNode::label(m.name, 10.5f, 600, p.textSecondary));
        cell->add(UiNode::label(percentText(m.val), 18.f, 700, p.textPrimary)->setLineHeight(1.05f));
        cell->add(slimProgressBar(colW, 4.f, m.val < 0.f ? 0.f : m.val / 100.f, m.col, p.trackBg));
        row->add(cell);
    }
    root->add(row);

    const float waveW = w - 36.f;
    const float waveH = h >= 260.f ? 150.f : 44.f;
    root->add(UiNode::custom(waveW, waveH, [hist = s.cpuHistory, cpu = s.cpuPct, p](SkCanvas& c, float x, float y, float cw, float ch) {
        const int n = 28;
        SkPathBuilder linePb, areaPb;
        float lastX = x, lastY = y + ch;
        const float baseNorm = cpu < 0.f ? 0.28f : std::clamp(cpu / 100.f, 0.08f, 0.94f);
        for (int i = 0; i <= n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n);
            float v = baseNorm;
            if (hist.size() >= 4) {
                const size_t idx = std::min(hist.size() - 1, static_cast<size_t>(t * static_cast<float>(hist.size() - 1)));
                v = std::clamp(hist[idx] / 100.f, 0.06f, 0.96f);
            } else {
                v = std::clamp(baseNorm + 0.10f * std::sin(t * kPi * 4.5f) + 0.05f * std::cos(t * kPi * 8.f), 0.08f, 0.92f);
            }
            const float px = x + cw * t;
            const float py = y + ch - 3.f - v * (ch - 8.f);
            if (i == 0) {
                linePb.moveTo(px, py);
                areaPb.moveTo(px, y + ch);
                areaPb.lineTo(px, py);
            } else {
                linePb.lineTo(px, py);
                areaPb.lineTo(px, py);
            }
            lastX = px;
            lastY = py;
        }
        areaPb.lineTo(lastX, y + ch);
        areaPb.close();
        SkColor4f cols[2] = {SkColor4f::FromColor(withAlpha(p.blue, p.dark ? 0.24f : 0.16f)),
                             SkColor4f::FromColor(withAlpha(p.blue, 0.f))};
        SkPoint pts[2] = {{x, y}, {x, y + ch}};
        SkPaint ap;
        ap.setAntiAlias(true);
        ap.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        c.drawPath(areaPb.detach(), ap);
        c.drawPath(linePb.detach(), strokePaint(p.blue, 2.f));
        c.drawCircle(lastX - 1.f, lastY, 3.f, fillPaint(p.blue));
    })->setShrink(0.f));
    return root;
}

/// 26. 硬件温度（240° 开口热力表盘 + 凉爽/温热/偏高三态色阶）
Node buildCpuTempWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float temp = s.cpuTempC;
    const bool valid = (temp >= 0.f);
    const float frac = valid ? std::clamp((temp - 25.f) / 70.f, 0.06f, 1.f) : 0.f;
    const uint32_t col = !valid ? p.textMuted : (temp < 60.f ? p.green : (temp < 80.f ? p.amber : p.red));
    const char* badge = !valid ? island::i18n::trCStr(island::i18n::TextKey::WidgetTempWaiting) : (temp < 60.f ? island::i18n::trCStr(island::i18n::TextKey::WidgetTempCool) : (temp < 80.f ? island::i18n::trCStr(island::i18n::TextKey::WidgetTempWarm) : island::i18n::trCStr(island::i18n::TextKey::WidgetTempHot)));
    const std::string tStr = valid ? std::to_string(static_cast<int>(std::lround(temp))) + "°" : "—";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(iconNode(Icon::Thermometer, 18.f, col, 2.f));
        root->add(UiNode::label(valid ? tStr + "C" : "—", 18.f, 700, p.textPrimary));
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetTempTitle), 12.5f, 700, p.textPrimary, TextAlign::Center));
        root->add(openArcGauge(96.f, 7.5f, frac, col, p.trackBg, tStr, badge, p));
        return root;
    }

    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    head->add(iconNode(Icon::Thermometer, 16.f, col, 2.f));
    head->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetTempCpuTemp), 13.5f, 700, p.textPrimary));
    left->add(head);
    left->add(UiNode::label(valid ? tStr + "C" : "—", 38.f, 700, p.textPrimary)->setLineHeight(1.0f));
    auto foot = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
    foot->add(pillTag(badge, withAlpha(col, 0.16f), col, 11.f));
    if (s.gpuTempC >= 0.f) {
        foot->add(UiNode::label("GPU " + std::to_string(static_cast<int>(std::lround(s.gpuTempC))) + "°C", 11.5f, 600, p.textSecondary));
    }
    left->add(foot);
    root->add(left);
    root->add(openArcGauge(102.f, 8.f, frac, col, p.trackBg, "CPU", badge, p));
    return root;
}

/// 27. 磁盘读写（极简双行 16 段圆角 LED 电平表）
Node buildDiskSpeedWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto fracOf = [](float kib) -> float {
        return kib < 0.f ? 0.f : std::clamp(kib / (1024.f * 120.f), 0.08f, 1.f);
    };
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetDiskReadPrefix) + rateText(s.diskReadKbps), 13.5f, 700, p.blue));
        if (w >= 220.f) root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetDiskWritePrefix) + rateText(s.diskWriteKbps), 13.5f, 700, p.amber));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    head->add(iconNode(Icon::Disk, 15.f, p.blue, 2.f));
    head->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetDiskTitle), 13.5f, 700, p.textPrimary));
    root->add(head);

    auto makeLedRow = [&](const char* label, float kib, uint32_t col) {
        auto r = UiNode::col()->setGap(5.f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        top->add(UiNode::label(label, 12.f, 600, p.textSecondary));
        top->add(UiNode::label(rateText(kib), 14.f, 700, p.textPrimary));
        r->add(top);
        const float frac = fracOf(kib);
        r->add(UiNode::custom(w - 36.f, 11.f, [frac, col, p, wide](SkCanvas& c, float x, float y, float cw, float ch) {
            const int segs = wide ? 18 : 10;
            const float gap = 3.5f;
            const float sw = (cw - gap * static_cast<float>(segs - 1)) / static_cast<float>(segs);
            const int lit = static_cast<int>(std::lround(frac * static_cast<float>(segs)));
            for (int i = 0; i < segs; ++i) {
                const float sx = x + static_cast<float>(i) * (sw + gap);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(sx, y, sw, ch), 2.5f, 2.5f),
                            fillPaint(i < lit ? col : p.trackBg));
            }
        })->setShrink(0.f));
        return r;
    };
    root->add(makeLedRow(island::i18n::trCStr(island::i18n::TextKey::WidgetDiskRead), s.diskReadKbps, p.blue));
    root->add(makeLedRow(island::i18n::trCStr(island::i18n::TextKey::WidgetDiskWrite), s.diskWriteKbps, p.amber));
    return root;
}

/// 28. 网络延迟监测（心跳延迟柱阵 + 大毫秒数，零灰框套娃）
Node buildNetQualityWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float ping = s.netPingMs >= 0.f ? s.netPingMs : 24.f;
    const bool live = (s.netPingMs >= 0.f);
    const uint32_t col = ping < 50.f ? p.green : (ping < 120.f ? p.amber : p.red);
    const char* grade = ping < 50.f ? island::i18n::trCStr(island::i18n::TextKey::WidgetNetExcellent) : (ping < 120.f ? island::i18n::trCStr(island::i18n::TextKey::WidgetNetGood) : island::i18n::trCStr(island::i18n::TextKey::WidgetNetJittery));
    const std::string msStr = live ? std::to_string(static_cast<int>(std::lround(ping))) : "—";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(iconNode(Icon::Wifi, 17.f, col, 2.f));
        root->add(UiNode::label(live ? (msStr + " ms") : island::i18n::trCStr(island::i18n::TextKey::WidgetNetMonitoring), 16.f, 700, p.textPrimary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(18.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Wifi, 15.f, col, 2.f));
    hL->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetNetLatency), 13.5f, 700, p.textPrimary));
    head->add(hL);
    head->add(pillTag(live ? grade : island::i18n::trCStr(island::i18n::TextKey::WidgetNetOnline), withAlpha(col, 0.16f), col, 11.f));
    root->add(head);

    auto num = UiNode::row()->setGap(5.f)->setAlign(Align::End);
    num->add(UiNode::label(live ? msStr : "18", wide ? 34.f : 28.f, 700, p.textPrimary)->setLineHeight(0.95f));
    num->add(UiNode::label("ms", 13.f, 600, p.textSecondary)->setLineHeight(1.3f));
    root->add(num);

    const float barW = w - 36.f;
    root->add(UiNode::custom(barW, 28.f, [p, col, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        static constexpr float kH[18] = {0.42f, 0.48f, 0.38f, 0.52f, 0.45f, 0.62f, 0.40f, 0.46f, 0.50f,
                                         0.44f, 0.72f, 0.48f, 0.41f, 0.46f, 0.54f, 0.43f, 0.47f, 0.45f};
        const int n = wide ? 18 : 10;
        const float gap = 4.f;
        const float bw = (cw - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            const float bh = std::max(6.f, ch * kH[i]);
            const float bx = x + static_cast<float>(i) * (bw + gap);
            const uint32_t bc = kH[i] > 0.68f ? p.amber : col;
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, y + ch - bh, bw, bh), 2.5f, 2.5f), fillPaint(bc));
        }
    })->setShrink(0.f));

    if (wide) {
        auto foot = UiNode::row()->setJustify(Justify::SpaceBetween);
        foot->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetNetDownPrefix) + rateText(s.netDownKbps), 11.f, 500, p.textSecondary));
        foot->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetNetUpPrefix) + rateText(s.netUpKbps), 11.f, 500, p.textSecondary));
        root->add(foot);
    }
    return root;
}

/// 29 & 30. 控制矩阵 / 系统快捷（同源 2×2 苹果控制中心微透明圆角磁贴）
Node buildTileMatrixWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h, bool isDock) {
    (void)s;
    struct Tile { Icon icon; const char* name; const char* sub; uint32_t col; WidgetActionId action; };
    const Tile dockTiles[4] = {
        {Icon::Wifi, island::i18n::trCStr(island::i18n::TextKey::WidgetShortcutNetwork), "Wi-Fi", p.blue, WidgetActionId::SettingsNetwork},
        {Icon::Bluetooth, island::i18n::trCStr(island::i18n::TextKey::WidgetShortcutBluetooth), island::i18n::trCStr(island::i18n::TextKey::WidgetDockPeripherals), p.blue, WidgetActionId::SettingsBluetooth},
        {Icon::Sun, island::i18n::trCStr(island::i18n::TextKey::WidgetShortcutDisplay), island::i18n::trCStr(island::i18n::TextKey::WidgetDisplayBrightness), p.amber, WidgetActionId::SettingsDisplay},
        {Icon::Power, island::i18n::trCStr(island::i18n::TextKey::WidgetShortcutPower), island::i18n::trCStr(island::i18n::TextKey::WidgetDockPowerSave), p.green, WidgetActionId::SettingsPowerSleep},
    };
    const Tile shortcutTiles[4] = {
        {Icon::Settings, island::i18n::trCStr(island::i18n::TextKey::CommonActionSettings), island::i18n::trCStr(island::i18n::TextKey::WidgetDockSystem), p.blue, WidgetActionId::SettingsSystem},
        {Icon::Clipboard, island::i18n::trCStr(island::i18n::TextKey::WidgetClipTitle), island::i18n::trCStr(island::i18n::TextKey::WidgetDockHistory), p.green, WidgetActionId::SettingsClipboard},
        {Icon::Power, island::i18n::trCStr(island::i18n::TextKey::WidgetShortcutPower), island::i18n::trCStr(island::i18n::TextKey::WidgetDockManage), p.amber, WidgetActionId::SettingsPowerSleep},
        {Icon::Cpu, island::i18n::trCStr(island::i18n::TextKey::WidgetDockTaskmgrShort), island::i18n::trCStr(island::i18n::TextKey::WidgetDockPerf), p.red, WidgetActionId::OpenTaskManager},
    };
    const Tile* tiles = isDock ? dockTiles : shortcutTiles;
    const bool wide = w >= 260.f;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(12.f, 0.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        const int n = w < 180.f ? 2 : 4;
        for (int i = 0; i < n; ++i) {
            root->add(roundButton(tiles[i].icon, 36.f, tiles[i].col, p.onAccent, makeWidgetActionHitTag(tiles[i].action)));
        }
        return root;
    }

    auto root = UiNode::col()->setPad(14.f)->setGap(10.f)->setJustify(Justify::SpaceBetween);
    for (int r = 0; r < 2; ++r) {
        auto row = UiNode::row()->setGrow(1.f)->setGap(10.f);
        for (int c0 = 0; c0 < 2; ++c0) {
            const auto& t = tiles[r * 2 + c0];
            const std::string tag = makeWidgetActionHitTag(t.action);
            if (wide) {
                auto cell = UiNode::row()->setGrow(1.f)->setPadXY(12.f, 8.f)->setGap(10.f)
                                ->setBg(p.subtleTileBg, 14.f)->setBorder(p.subtleBorder, 0.8f)
                                ->setAlign(Align::Center)->setHitTag(tag);
                cell->add(UiNode::box()->setSize(34.f, 34.f)->setShrink(0.f)->setBg(t.col, 17.f)
                              ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(t.icon, 17.f, p.onAccent, 2.f)));
                auto txt = UiNode::col()->setGrow(1.f)->setGap(1.f);
                txt->add(UiNode::label(t.name, 13.f, 700, p.textPrimary));
                txt->add(UiNode::label(t.sub, 11.f, 500, p.textSecondary));
                cell->add(txt);
                row->add(cell);
            } else {
                auto cell = UiNode::col()->setGrow(1.f)->setPad(6.f)->setGap(4.f)
                                ->setBg(p.subtleTileBg, 13.f)->setBorder(p.subtleBorder, 0.8f)
                                ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(tag);
                cell->add(iconNode(t.icon, 18.f, t.col, 2.f));
                cell->add(UiNode::label(t.name, 11.f, 600, p.textPrimary, TextAlign::Center));
                row->add(cell);
            }
        }
        root->add(row);
    }
    return root;
}

Node buildQuickDockWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildTileMatrixWidget(s, p, w, h, true);
}

Node buildShortcutsWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildTileMatrixWidget(s, p, w, h, false);
}

/// 31. 快捷启动（柔和圆角应用徽标 + 一键启动按钮）
Node buildLauncherWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string target = s.launcherTarget.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetLauncherUnset) : s.launcherTarget;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(UiNode::box()->setSize(34.f, 34.f)->setBg(withAlpha(p.blue, 0.18f), 11.f)->setShrink(0.f)
                      ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Play, 15.f, p.blue, 2.f)));
        root->add(UiNode::label(target, 13.5f, 700, p.textPrimary)->setGrow(1.f));
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(16.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::box()->setSize(52.f, 52.f)->setBg(withAlpha(p.blue, 0.18f), 16.f)->setShrink(0.f)
                      ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Play, 22.f, p.blue, 2.f)));
        root->add(UiNode::label(target, 13.5f, 700, p.textPrimary, TextAlign::Center));
        root->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetLauncherTitle), 11.f, 500, p.textSecondary, TextAlign::Center));
        return root;
    }
    auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 32.f);
    auto top = UiNode::col()->setGap(4.f);
    top->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetLauncherTitle) : s.widgetTitle, 14.5f, 700, p.textPrimary));
    top->add(UiNode::label(target, 12.5f, 500, p.textSecondary));
    left->add(top);
    left->add(pillTag(s.launcherTarget.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetLauncherRcSet) : island::i18n::trCStr(island::i18n::TextKey::WidgetLauncherOneClick), withAlpha(p.blue, 0.18f), p.blue, 11.5f)->setAlignSelf(Align::Start));
    root->add(left);

    const uint32_t cols[4] = {p.blue, p.green, p.amber, p.purple};
    const Icon icons[4] = {Icon::Play, Icon::Folder, Icon::Spark, Icon::Settings};
    auto grid = UiNode::col()->setGap(8.f)->setShrink(0.f);
    for (int r = 0; r < 2; ++r) {
        auto row = UiNode::row()->setGap(8.f);
        for (int c0 = 0; c0 < 2; ++c0) {
            const int idx = r * 2 + c0;
            row->add(UiNode::box()->setSize(52.f, 52.f)->setBg(withAlpha(cols[idx], 0.16f), 14.f)->setShrink(0.f)
                         ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(icons[idx], 19.f, cols[idx], 2.f)));
        }
        grid->add(row);
    }
    root->add(grid);
    return root;
}

/// 32. 应用文件夹（2×2 / 3×3 精致应用缩略矩阵）
Node buildAppFolderWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int side = std::clamp(s.appFolderGridSide, 2, 3);
    const size_t count = s.appFolderItems.size();
    const uint32_t cols[4] = {p.blue, p.green, p.amber, p.purple};
    const Icon icons[4] = {Icon::Folder, Icon::Spark, Icon::Settings, Icon::Globe};

    auto makeCluster = [&](float boxSide) {
        const float gap = side >= 3 ? 5.f : 8.f;
        const float cell = (boxSide - gap * static_cast<float>(side - 1)) / static_cast<float>(side);
        const float rr = side >= 3 ? 9.f : 14.f;
        auto col = UiNode::col()->setGap(gap)->setShrink(0.f);
        for (int r = 0; r < side; ++r) {
            auto row = UiNode::row()->setGap(gap);
            for (int c0 = 0; c0 < side; ++c0) {
                const int i = r * side + c0;
                const bool filled = static_cast<size_t>(i) < count;
                const uint32_t colFill = filled ? withAlpha(cols[i % 4], 0.22f) : p.subtleTileBg;
                const uint32_t iconCol = filled ? cols[i % 4] : p.textMuted;
                row->add(UiNode::box()->setSize(cell, cell)->setBg(colFill, rr)->setBorder(p.subtleBorder, 0.7f)->setShrink(0.f)
                             ->setAlign(Align::Center)->setJustify(Justify::Center)
                             ->add(iconNode(icons[i % 4], cell * 0.42f, iconCol, 1.8f)));
            }
            col->add(row);
        }
        return col;
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(iconNode(Icon::Folder, 20.f, p.blue, 2.f));
        root->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderTitle) : s.widgetTitle, 13.5f, 700, p.textPrimary));
        return root;
    }
    if (w < 260.f) {
        return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(makeCluster(std::min(w, h) - 28.f));
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(18.f, 16.f)->setGap(10.f);
        root->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderTitle) : s.widgetTitle, 14.5f, 700, p.textPrimary));
        if (count == 0) {
            root->add(emptyState(Icon::Folder, island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderTitle), island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderRcAdd), p, w - 36.f, p.blue)->setGrow(1.f));
        } else {
            for (size_t i = 0; i < std::min<size_t>(7, count); ++i) {
                if (i > 0) root->add(UiNode::divider(p.divider));
                auto row = UiNode::row()->setGap(10.f)->setAlign(Align::Center);
                row->add(iconNode(icons[i % 4], 15.f, cols[i % 4], 2.f));
                row->add(UiNode::label(s.appFolderItems[i], 13.5f, 500, p.textPrimary)->setGrow(1.f));
                root->add(row);
            }
        }
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(makeCluster(118.f));
    auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    right->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderTitle) : s.widgetTitle, 14.5f, 700, p.textPrimary));
    auto num = UiNode::row()->setGap(4.f)->setAlign(Align::End);
    num->add(UiNode::label(std::to_string(count), 32.f, 700, p.textPrimary)->setLineHeight(1.0f));
    num->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderAppsSuffix), 12.f, 600, p.textSecondary)->setLineHeight(1.3f));
    right->add(num);
    right->add(pillTag(count > 0 ? island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderQuickLaunch) : island::i18n::trCStr(island::i18n::TextKey::WidgetAppfolderRcAddShort), withAlpha(p.blue, 0.16f), p.blue, 11.f)->setAlignSelf(Align::Start));
    root->add(right);
    return root;
}

/// 33. 音量与亮度（苹果控制中心经典 Full-Bleed 双竖向滑块胶囊）
Node buildVolumeSliderWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int vol = s.systemVolumePct < 0 ? 68 : s.systemVolumePct;
    const int bri = s.systemBrightnessPct < 0 ? 80 : s.systemBrightnessPct;
    const float volF = s.systemMuted ? 0.f : std::clamp(vol / 100.f, 0.f, 1.f);
    const float briF = std::clamp(bri / 100.f, 0.f, 1.f);

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(iconNode(s.systemMuted ? Icon::Mute : Icon::Speaker, 17.f, p.blue, 2.f));
        root->add(slimProgressBar(std::max(50.f, w - 108.f), 8.f, volF, p.blue, p.trackBg));
        root->add(UiNode::label(std::to_string(vol) + "%", 13.f, 700, p.textPrimary));
        return root;
    }

    auto makeCapsule = [&](float cw, float ch, float frac, Icon icon, const char* name, uint32_t accent, int pct, std::string tag) {
        return UiNode::custom(cw, ch, [=, dark = p.dark](SkCanvas& c, float x, float y, float bw, float bh) {
            const float rr = std::min(18.f, bw * 0.36f);
            const SkRRect clip = SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), rr, rr);
            c.save();
            c.clipRRect(clip, true);
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), fillPaint(p.subtleTileBg));
            const float fillH = bh * std::clamp(frac, 0.f, 1.f);
            if (fillH > 1.f) {
                c.drawRect(SkRect::MakeXYWH(x, y + bh - fillH, bw, fillH),
                           fillPaint(dark ? withAlpha(0xFFFFFFFFu, 0.90f) : withAlpha(accent, 0.88f)));
            }
            c.restore();
            c.drawRRect(clip, strokePaint(p.subtleBorder, 0.9f));
            // 百分比与标签统一沉入液面稳妥区：图标在底、大百分比稳居下半液面，绝不压在顶部液面交界线上
            const uint32_t botInk = frac > 0.24f ? (dark ? 0xFF181A20u : 0xFFFFFFFFu) : p.textPrimary;
            const uint32_t midInk = frac > 0.54f ? (dark ? 0xFF181A20u : 0xFFFFFFFFu) : p.textPrimary;
            drawTextBlock(c, std::to_string(pct) + "%", x, y + bh * 0.42f, bw, 24.f, 18.f, 700, midInk, TextAlign::Center, 1);
            if (bw >= 96.f) {
                drawTextBlock(c, name, x, y + bh * 0.62f, bw, 16.f, 11.f, 500, withAlpha(botInk, 0.82f), TextAlign::Center, 1);
            }
            glyphs::drawIcon(c, icon, x + bw * 0.5f, y + bh - 18.f, 17.f, botInk, 2.f);
        })->setShrink(0.f)->setHitTag(std::move(tag));
    };

    const float capH = h - 28.f;
    const float capW = (w - 28.f - 12.f) * 0.5f;
    auto root = UiNode::row()->setPad(14.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(makeCapsule(capW, capH, volF, s.systemMuted ? Icon::Mute : Icon::Speaker, island::i18n::trCStr(island::i18n::TextKey::WidgetAudioSysVolume), p.blue, vol, makeWidgetActionHitTag(WidgetActionId::VolumeMuteToggle)));
    root->add(makeCapsule(capW, capH, briF, Icon::Sun, island::i18n::trCStr(island::i18n::TextKey::WidgetDisplayScreenBrightness), p.amber, bri, makeWidgetActionHitTag(WidgetActionId::SettingsDisplay)));
    return root;
}

/// 34. 剪贴板速览（Win+V 键帽徽标 + 干净状态行，无套娃黑框）
Node buildClipboardWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    (void)w;
    const std::string ctype = s.clipboardKind.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetClipText) : s.clipboardKind;
    const bool hasContent = (ctype != island::i18n::trCStr(island::i18n::TextKey::WidgetClipEmpty));
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setHitTag(makeWidgetActionHitTag(WidgetActionId::SettingsClipboard));
        root->add(iconNode(Icon::Clipboard, 18.f, hasContent ? p.blue : p.textSecondary, 2.f));
        root->add(UiNode::label(island::i18n::trStr(island::i18n::TextKey::WidgetClipTitlePrefix) + ctype, 13.5f, 600, p.textPrimary));
        return root;
    }

    auto root = UiNode::col()->setPadXY(18.f, 16.f)->setJustify(Justify::SpaceBetween)->setHitTag(makeWidgetActionHitTag(WidgetActionId::SettingsClipboard));
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetClipQuickView), 14.f, 700, p.textPrimary));
    head->add(pillTag("Win+V", p.pillBg, p.textSecondary, 10.5f));
    root->add(head);

    auto body = UiNode::row()->setGap(12.f)->setAlign(Align::Center);
    body->add(UiNode::box()->setSize(42.f, 42.f)->setShrink(0.f)
                  ->setBg(withAlpha(p.blue, hasContent ? 0.18f : 0.08f), 14.f)
                  ->setAlign(Align::Center)->setJustify(Justify::Center)
                  ->add(iconNode(Icon::Clipboard, 20.f, hasContent ? p.blue : p.textSecondary, 2.f)));
    auto txt = UiNode::col()->setGrow(1.f)->setGap(3.f);
    txt->add(UiNode::label(hasContent ? (island::i18n::trStr(island::i18n::TextKey::WidgetClipReadyPrefix) + ctype) : island::i18n::trCStr(island::i18n::TextKey::WidgetClipIsEmpty), 15.f, 700, p.textPrimary));
    txt->add(UiNode::label(hasContent ? island::i18n::trCStr(island::i18n::TextKey::WidgetClipOpenWinHist) : island::i18n::trCStr(island::i18n::TextKey::WidgetClipAutoSyncHint), 11.5f, 500, p.textSecondary));
    body->add(txt);
    root->add(body);

    root->add(UiNode::divider(p.divider));
    root->add(UiNode::label(island::i18n::trCStr(island::i18n::TextKey::WidgetClipLiveWatch), 11.f, 500, p.textMuted));
    return root;
}

/// 35. 文件暂存台（手绘精致虚线拖放域 + 目录就绪状态）
Node buildDropzoneWidget(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string folder = s.dropzoneFolder.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetShelfDropHint) : s.dropzoneFolder;
    const bool configured = !s.dropzoneFolder.empty();
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(iconNode(Icon::Folder, 18.f, p.blue, 2.f));
        root->add(UiNode::label(folder, 13.5f, 600, p.textPrimary));
        return root;
    }

    auto dashedBox = [&](float bw, float bh) {
        return UiNode::custom(bw, bh, [p](SkCanvas& c, float x, float y, float dw, float dh) {
            drawDashedRoundRect(c, SkRect::MakeXYWH(x + 1.f, y + 1.f, dw - 2.f, dh - 2.f), 16.f, withAlpha(p.blue, 0.62f), 1.5f);
            glyphs::drawIcon(c, Icon::Folder, x + dw * 0.5f, y + dh * 0.42f, 26.f, p.blue, 1.9f);
            drawTextBlock(c, island::i18n::trCStr(island::i18n::TextKey::WidgetShelfDropFiles), x + 8.f, y + dh * 0.64f, dw - 16.f, 18.f, 11.5f, 600, p.blue, TextAlign::Center, 1);
        })->setShrink(0.f);
    };

    if (w < 260.f) {
        return UiNode::col()->setPad(16.f)->setAlign(Align::Center)->setJustify(Justify::Center)->add(dashedBox(w - 32.f, h - 32.f));
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(dashedBox(122.f, h - 32.f));
    auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween)->setHeight(h - 36.f);
    auto top = UiNode::col()->setGap(4.f);
    top->add(UiNode::label(s.widgetTitle.empty() ? island::i18n::trCStr(island::i18n::TextKey::WidgetShelfTitle) : s.widgetTitle, 15.f, 700, p.textPrimary));
    top->add(UiNode::label(folder, 12.5f, 500, p.textSecondary));
    right->add(top);
    right->add(pillTag(configured ? island::i18n::trCStr(island::i18n::TextKey::WidgetShelfFolderReady) : island::i18n::trCStr(island::i18n::TextKey::WidgetShelfRcFolder),
                       configured ? withAlpha(p.blue, 0.16f) : p.pillBg,
                       configured ? p.blue : p.textSecondary, 11.f)->setAlignSelf(Align::Start));
    root->add(right);
    return root;
}
