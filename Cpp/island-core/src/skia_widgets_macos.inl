// macOS 主题专属桌面小组件渲染体系（Skia m151 + Meta Yoga Flexbox）
// 严格对照 macOS 实机小组件的内容结构、实心图标语言、信息层级与留白比例独立实现，
// 与点屿原生默认主题完全解耦，可随时在控制中心一键切换。

namespace macos_theme {

std::string monthNameUpper(int month) {
    static constexpr const char* kEn[12] = {
        "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
        "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"
    };
    return kEn[std::clamp(month, 1, 12) - 1];
}

std::string weekdayShortZh(int wday) {
    static constexpr const char* kDays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    return kDays[std::clamp(wday, 0, 6)];
}

std::string monthZh(int month) {
    static constexpr const char* kMonths[12] = {
        "一月", "二月", "三月", "四月", "五月", "六月",
        "七月", "八月", "九月", "十月", "十一月", "十二月"
    };
    return kMonths[std::clamp(month, 1, 12) - 1];
}

/// macOS 实机风格饱满实心天气图标（自动适配深/浅流光玻璃、莫奈毛玻璃、彩色动态卡与纯色材质）
void drawMacOSWeatherGlyph(SkCanvas& c, int code, bool day, float cx, float cy, float size, const WidgetPalette& p, bool sunsetGlyph = false) {
    const uint32_t cloudCol = p.macosClearGlass ? p.textPrimary : p.weather.cloud;
    const uint32_t sunCol = p.macosClearGlass ? p.textPrimary : p.weather.sun;
    const uint32_t accentCol = p.macosClearGlass ? p.textSecondary : p.blue;

    if (sunsetGlyph) {
        // 桌面原生风格：最右列日落图标：地平线 + 半轮圆太阳 + 辐射光线 + 向下小箭头
        const float yLine = cy + size * 0.22f;
        c.drawLine(cx - size * 0.44f, yLine, cx + size * 0.44f, yLine, strokePaint(cloudCol, std::max(1.4f, size * 0.085f)));
        c.drawLine(cx - size * 0.26f, yLine + size * 0.14f, cx + size * 0.26f, yLine + size * 0.14f, strokePaint(withAlpha(cloudCol, 0.72f), std::max(1.2f, size * 0.07f)));
        const float r = size * 0.21f;
        c.save();
        c.clipRect(SkRect::MakeLTRB(cx - size, cy - size, cx + size, yLine), true);
        c.drawCircle(cx, yLine, r, fillPaint(sunCol));
        c.restore();
        for (int deg : {-155, -125, -55, -25}) {
            const float a = static_cast<float>(deg) * kPi / 180.f;
            c.drawLine(cx + std::cos(a) * (r * 1.25f), yLine + std::sin(a) * (r * 1.25f),
                       cx + std::cos(a) * (r * 1.72f), yLine + std::sin(a) * (r * 1.72f),
                       strokePaint(sunCol, std::max(1.2f, size * 0.075f)));
        }
        // 正上方微小向下箭头
        const float ay0 = cy - size * 0.44f;
        const float ay1 = cy - size * 0.16f;
        c.drawLine(cx, ay0, cx, ay1, strokePaint(cloudCol, std::max(1.2f, size * 0.075f)));
        c.drawLine(cx - size * 0.12f, ay1 - size * 0.11f, cx, ay1, strokePaint(cloudCol, std::max(1.2f, size * 0.075f)));
        c.drawLine(cx + size * 0.12f, ay1 - size * 0.11f, cx, ay1, strokePaint(cloudCol, std::max(1.2f, size * 0.075f)));
        return;
    }

    auto drawSolidCloud = [&](float x, float y, float s, uint32_t col) {
        // 宽高比 ~1.5:1 饱满三圆实心云（对齐实机 cloud.fill 轮廓）
        SkPaint fp = fillPaint(col);
        const float baseY = y + s * 0.24f;
        const float rLeft = s * 0.20f;
        const float rMid = s * 0.27f;
        const float rRight = s * 0.19f;
        c.drawCircle(x - s * 0.22f, baseY - rLeft, rLeft, fp);
        c.drawCircle(x + s * 0.01f, baseY - rMid * 1.15f, rMid, fp);
        c.drawCircle(x + s * 0.25f, baseY - rRight, rRight, fp);
        c.drawRRect(SkRRect::MakeRectXY(
            SkRect::MakeLTRB(x - s * 0.42f, baseY - rLeft * 1.18f, x + s * 0.44f, baseY),
            rRight * 0.95f, rRight * 0.95f), fp);
    };

    auto drawSolidSun = [&](float x, float y, float s, uint32_t col) {
        const float r = s * 0.23f;
        c.drawCircle(x, y, r, fillPaint(col));
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * kPi * 0.25f;
            c.drawLine(x + std::cos(a) * (r * 1.38f), y + std::sin(a) * (r * 1.38f),
                       x + std::cos(a) * (r * 1.88f), y + std::sin(a) * (r * 1.88f),
                       strokePaint(col, std::max(1.5f, s * 0.095f)));
        }
    };

    if (code == 0) {
        if (day) {
            drawSolidSun(cx, cy, size, sunCol);
        } else {
            const float r = size * 0.31f;
            c.save();
            c.clipPath(SkPath::Circle(cx + r * 0.45f, cy - r * 0.25f, r * 0.86f), SkClipOp::kDifference, true);
            c.drawCircle(cx, cy, r, fillPaint(sunCol));
            c.restore();
        }
        return;
    }
    if (code >= 1 && code <= 2) {
        if (day) drawSolidSun(cx + size * 0.16f, cy - size * 0.15f, size * 0.68f, sunCol);
        drawSolidCloud(cx - size * 0.03f, cy + size * 0.06f, size * 0.94f, cloudCol);
        return;
    }
    if (code == 3 || code == 45 || code == 48) {
        drawSolidCloud(cx, cy + size * 0.02f, size * 1.02f, cloudCol);
        return;
    }
    drawSolidCloud(cx, cy - size * 0.08f, size * 0.94f, cloudCol);
    const bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    for (int i = -1; i <= 1; ++i) {
        const float dx = cx + static_cast<float>(i) * size * 0.18f;
        const float dy = cy + size * 0.28f;
        if (snow) {
            c.drawCircle(dx, dy, std::max(1.5f, size * 0.068f), fillPaint(accentCol));
        } else {
            c.drawLine(dx + size * 0.03f, dy - size * 0.05f, dx - size * 0.03f, dy + size * 0.12f,
                       strokePaint(accentCol, std::max(1.5f, size * 0.080f)));
        }
    }
}

Node macosWeatherIcon(int code, bool day, float size, const WidgetPalette& p, bool sunsetGlyph = false) {
    return UiNode::custom(size, size, [code, day, size, p, sunsetGlyph](SkCanvas& c, float x, float y, float bw, float bh) {
        drawMacOSWeatherGlyph(c, code, day, x + bw * 0.5f, y + bh * 0.5f, size, p, sunsetGlyph);
    })->setShrink(0.f);
}

/// 实机风格月历网格（桌面原生风格）：周一打头，周末柔白，今日纯白实心正圆
Node macosMonthGrid(const SYSTEMTIME& now, const WidgetPalette& p, float w, float h, float fontSize, bool withLunar) {
    return UiNode::custom(w, h, [=](SkCanvas& c, float x, float y, float bw, float bh) {
        static constexpr const char* kHeads[7] = {"一", "二", "三", "四", "五", "六", "日"};
        const int monBasedToday = (now.wDayOfWeek + 6) % 7;
        const int first = ((monBasedToday - (now.wDay - 1)) % 7 + 7) % 7;
        const int total = daysInMonth(now.wYear, now.wMonth);
        const int weeks = (first + total + 6) / 7;
        const float cw = bw / 7.f;
        const float ch = bh / static_cast<float>(weeks + 1);

        for (int i = 0; i < 7; ++i) {
            const uint32_t headCol = (i >= 5) ? p.textMuted : p.textSecondary;
            drawLabel(c, kHeads[i], x + cw * (static_cast<float>(i) + 0.5f), y + ch * 0.48f,
                      fontSize * 0.86f, 600, headCol, TextAlign::Center);
        }

        const uint32_t todayCircle = p.macosClearGlass ? (p.dark ? 0xFAFFFFFFu : 0xEA1C1F26u) : p.red;
        const uint32_t todayInk = p.macosClearGlass ? (p.dark ? 0xFF6B7888u : 0xFAFFFFFFu) : p.onAccent;
        for (int day = 1; day <= total; ++day) {
            const int cell = first + day - 1;
            const int col = cell % 7;
            const float cx = x + cw * (static_cast<float>(col) + 0.5f);
            const float cy = y + ch * (static_cast<float>(cell / 7) + 1.50f);
            const bool today = (day == now.wDay);
            const bool weekend = (col >= 5);
            if (today) {
                const float r = std::min(std::min(cw, ch) * 0.48f, fontSize * (withLunar ? 1.15f : 0.96f));
                c.drawCircle(cx, cy, r, fillPaint(todayCircle));
            }
            const uint32_t ink = today ? todayInk : (weekend ? p.textMuted : p.textPrimary);
            drawLabel(c, std::to_string(day), cx, withLunar ? cy - fontSize * 0.30f : cy,
                      fontSize, today ? 700 : 600, ink, TextAlign::Center);
            if (withLunar) {
                const auto lunar = desktop_astro::solarToLunar(now.wYear, now.wMonth, day);
                drawLabel(c, wideToUtf8(lunar.shortLabel), cx, cy + fontSize * 0.58f,
                          fontSize * 0.56f, 500, today ? todayInk : p.textMuted, TextAlign::Center);
            }
        }
    })->setShrink(0.f);
}

/// 桌面实机双段式表针（桌面原生风格）
void drawSplitClockHands(SkCanvas& c, const SYSTEMTIME& t, float cx, float cy, float r, const WidgetPalette& p, bool mini) {
    const float sec = static_cast<float>(t.wSecond) + static_cast<float>(t.wMilliseconds) / 1000.f;
    const float minute = static_cast<float>(t.wMinute) + sec / 60.f;
    const float hour = static_cast<float>(t.wHour % 12) + minute / 60.f;
    const auto seg = [&](float turns, float from, float to, float width, uint32_t col) {
        const float a = turns * 2.f * kPi - kPi * 0.5f;
        c.drawLine(cx + std::cos(a) * from, cy + std::sin(a) * from,
                   cx + std::cos(a) * to, cy + std::sin(a) * to, strokePaint(col, width));
    };
    const uint32_t secCol = p.macosClearGlass ? p.textPrimary : p.amber;
    if (mini) {
        seg(hour / 12.f, 0.f, r * 0.52f, std::max(1.8f, r * 0.088f), p.textPrimary);
        seg(minute / 60.f, 0.f, r * 0.80f, std::max(1.5f, r * 0.072f), p.textPrimary);
        c.drawCircle(cx, cy, std::max(2.0f, r * 0.075f), fillPaint(p.textPrimary));
        return;
    }
    // 时针与分针：中心短细颈 -> 饱满胶囊主针身
    seg(hour / 12.f, 0.f, r * 0.20f, std::max(1.6f, r * 0.036f), p.textPrimary);
    seg(hour / 12.f, r * 0.17f, r * 0.54f, std::max(3.2f, r * 0.094f), p.textPrimary);
    seg(minute / 60.f, 0.f, r * 0.20f, std::max(1.6f, r * 0.036f), p.textPrimary);
    seg(minute / 60.f, r * 0.17f, r * 0.85f, std::max(2.8f, r * 0.080f), p.textPrimary);
    c.drawCircle(cx, cy, std::max(3.6f, r * 0.076f), fillPaint(p.textPrimary));
    seg(sec / 60.f, -r * 0.15f, r * 0.90f, std::max(1.0f, r * 0.020f), secCol);
    c.drawCircle(cx, cy, std::max(2.0f, r * 0.044f), fillPaint(secCol));
    c.drawCircle(cx, cy, std::max(0.9f, r * 0.020f), fillPaint(p.macosClearGlass ? 0x99334155u : (p.dark ? 0xFF1C1C1Eu : 0xFFFFFFFFu)));
}

/// 实机风格模拟圆表盘：
/// - style == 0: Clock I / City I（桌面原生风格）
/// - style == 1: Clock II / City II（桌面原生风格）
Node macosAnalogDial(const SYSTEMTIME& t, const WidgetPalette& p, float side, int dialStyle = 0, bool mini = false, std::string cityTag = {}) {
    return UiNode::custom(side, side, [t, p, dialStyle, mini, cityTag = std::move(cityTag)](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        const float r = std::min(bw, bh) * (mini ? 0.47f : 0.455f);

        const uint32_t dialFace = p.macosClearGlass
            ? (p.dark ? 0x26FFFFFFu : 0x10000000u)
            : (p.dark ? 0x1CFFFFFFu : 0x0D000000u);
        c.drawCircle(cx, cy, r, fillPaint(dialFace));
        if (p.macosClearGlass) {
            c.drawCircle(cx, cy, r - 0.5f, strokePaint(p.dark ? 0x1CFFFFFFu : 0x14000000u, 0.8f));
        }

        if (dialStyle == 1) {
            // 复刻 Clock II / City II：12 根修长圆头棒形时标（零数字，纯粹极简）
            for (int i = 0; i < 12; ++i) {
                const float a = static_cast<float>(i) * kPi / 6.f - kPi * 0.5f;
                const bool cardinal = (i % 3 == 0);
                const float outer = r - r * 0.075f;
                const float len = r * 0.21f;
                const float width = cardinal ? std::max(2.0f, r * 0.048f) : std::max(1.5f, r * 0.036f);
                c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                           cx + std::cos(a) * (outer - len), cy + std::sin(a) * (outer - len),
                           strokePaint(cardinal ? p.textPrimary : p.textSecondary, width));
            }
        } else {
            const int tickStep = mini ? 5 : 1;
            for (int i = 0; i < 60; i += tickStep) {
                const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
                const bool major = (i % 5 == 0);
                const float outer = r - r * 0.045f;
                const float len = mini ? r * 0.105f : (major ? r * 0.105f : r * 0.068f);
                const float width = mini ? std::max(1.0f, r * 0.038f)
                                         : (major ? std::max(1.5f, r * 0.032f) : std::max(0.85f, r * 0.016f));
                const uint32_t col = major ? p.textPrimary : p.textMuted;
                c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                           cx + std::cos(a) * (outer - len), cy + std::sin(a) * (outer - len),
                           strokePaint(col, width));
            }
            const int every = mini ? 3 : (r < 42.f ? 3 : 1);
            const float numRing = r * (mini ? 0.615f : 0.725f);
            const float numSize = mini ? r * 0.245f : ((every == 3) ? r * 0.25f : r * 0.215f);
            for (int n = every; n <= 12; n += every) {
                const float a = static_cast<float>(n) * kPi / 6.f - kPi * 0.5f;
                drawLabel(c, std::to_string(n), cx + std::cos(a) * numRing, cy + std::sin(a) * numRing,
                          numSize, 700, p.textPrimary, TextAlign::Center);
            }
        }

        if (!cityTag.empty() && !mini) {
            drawLabel(c, cityTag, cx, cy - r * 0.36f, std::max(9.f, r * 0.16f), 700, p.textSecondary, TextAlign::Center);
        }
        drawSplitClockHands(c, t, cx, cy, r, p, mini);
    })->setShrink(0.f);
}

// ---------------- 1. 时钟全系列（Clock I / II / III / Digital / City Digital / World Clock） ----------------

/// 仅使用宿主经系统真实时区 API 算出的世界城市列表；缺失时绝不硬编码编造外国城市与时差。
std::vector<WorldCityEntry> resolvedWorldCities(const WidgetSnapshot& s) {
    if (!s.worldCities.empty()) return s.worldCities;
    return {
        {"本地时间", s.now.wHour, s.now.wMinute, 0, s.now.wHour >= 6 && s.now.wHour < 18, true},
    };
}

/// 中号模拟时钟卡：左侧真实连续扫秒表盘 + 右侧本地实时时间、日期与星期（绝不冒充多城假表盘）
Node buildMediumAnalogClockCard(const WidgetSnapshot& s, const WidgetPalette& p, float h, int dialStyle) {
    auto root = UiNode::row()->setPadXY(20.f, 14.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(macosAnalogDial(s.now, p, h - 28.f, dialStyle, false));
    auto right = UiNode::col()->setGrow(1.f)->setGap(3.f)->setJustify(Justify::Center);
    right->add(UiNode::label(
        std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 · " + weekdayShortZh(s.now.wDayOfWeek),
        12.5f, 600, p.textSecondary));
    right->add(UiNode::label(clockText(s.now), 40.f, 600, p.textPrimary)->setLineHeight(1.02f));
    right->add(UiNode::label(fmt2(s.now.wSecond) + " 秒", 12.f, 500, p.textMuted));
    root->add(right);
    return root;
}

Node buildWorldClockRow(const WidgetSnapshot& s, const WidgetPalette& p) {
    const auto cities = resolvedWorldCities(s);
    auto row = UiNode::row()->setPadXY(14.f, 14.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
    const size_t n = std::min<size_t>(4u, cities.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& c0 = cities[i];
        SYSTEMTIME ct = s.now;
        ct.wHour = static_cast<WORD>(c0.hour);
        ct.wMinute = static_cast<WORD>(c0.minute);
        const std::string diffStr = (c0.diffHours == 0) ? "+0时"
            : ((c0.diffHours > 0 ? "+" : "") + std::to_string(c0.diffHours) + "时");
        auto cell = UiNode::col()->setGrow(1.f)->setAlign(Align::Center)->setGap(3.f);
        cell->add(macosAnalogDial(ct, p, 68.f, 0, true));
        cell->add(UiNode::label(c0.name, 11.5f, 600, p.textPrimary, TextAlign::Center));
        cell->add(UiNode::label(c0.isDay ? "今日" : "夜间", 9.8f, 500, p.textSecondary, TextAlign::Center));
        cell->add(UiNode::label(diffStr, 9.5f, 500, p.textMuted, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

/// 桌面原生风格：Clock Digital & City Digital（贴边 60 辐射短刻度 + 超大居中数字时间）
Node buildDigitalRimClockImpl(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h, std::string cityTag) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setAlign(Align::Center)
            ->setJustify(w >= 260.f ? Justify::SpaceBetween : Justify::Center);
        root->add(UiNode::label(clockText(s.now), 34.f, 600, p.textPrimary)->setLineHeight(1.04f));
        if (w >= 260.f) {
            root->add(UiNode::label(cityTag.empty() ? (std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日") : cityTag,
                                    13.f, 500, p.textSecondary, TextAlign::Right));
        }
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::col()->setPadXY(22.f, 16.f)->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        root->add(UiNode::label(cityTag.empty()
                                    ? (monthZh(s.now.wMonth) + " " + std::to_string(s.now.wDay) + "日 · " + weekdayShortZh(s.now.wDayOfWeek))
                                    : (cityTag + " · " + weekdayShortZh(s.now.wDayOfWeek)),
                                12.f, 600, p.textSecondary, TextAlign::Center));
        root->add(UiNode::label(clockText(s.now), 66.f, 700, p.textPrimary, TextAlign::Center)->setLineHeight(0.96f));
        root->add(UiNode::label(fmt2(s.now.wSecond) + " 秒", 11.5f, 500, p.textMuted, TextAlign::Center));
        return root;
    }
    const float side = std::min(w, h);
    return UiNode::custom(w, h, [t = s.now, p, side, cityTag = std::move(cityTag)](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        const float half = side * 0.5f - side * 0.052f;
        // 复刻 Clock Digital 极度贴边的一整圈 60 根均匀辐射短刻度
        for (int i = 0; i < 60; ++i) {
            const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
            const float outer = squareRadius(a, half);
            const float len = side * 0.044f;
            const uint32_t col = (i <= t.wSecond) ? p.textPrimary : p.textMuted;
            c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                       cx + std::cos(a) * (outer - len), cy + std::sin(a) * (outer - len),
                       strokePaint(col, std::max(1.2f, side * 0.011f)));
        }
        if (!cityTag.empty()) {
            drawLabel(c, cityTag, cx, cy - side * 0.275f, std::max(10.f, side * 0.075f), 700, p.textSecondary, TextAlign::Center);
        }
        const std::string time = clockText(t);
        // 复刻 Clock Digital 高挑紧凑的 紧凑粗体 数字比例（轻度水平压缩 0.84x + 大号 700 字重）
        const float fontSize = std::min(side * 0.42f, (half * 1.82f) / std::max(0.5f, measureLabel(time, 1.f, 700)));
        c.save();
        c.translate(cx, cy + (cityTag.empty() ? 0.f : side * 0.04f));
        c.scale(0.84f, 1.0f);
        drawLabel(c, time, 0.f, 0.f, fontSize, 700, p.textPrimary, TextAlign::Center);
        c.restore();
    })->setShrink(0.f);
}

Node buildDigitalRimClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDigitalRimClockImpl(s, p, w, h, {});
}

/// 评估壁纸切片指定区域的平均感知亮度（用于无框日期文字的自动深浅反差决策）
float sampleBackdropRegionLuma(const desktop_glass::BgraImage* img, float yFromFrac, float yToFrac, float fallbackLuma) noexcept {
    if (!img || !img->valid()) return fallbackLuma;
    const uint32_t y0 = static_cast<uint32_t>(std::clamp(yFromFrac, 0.f, 1.f) * static_cast<float>(img->height));
    const uint32_t y1 = std::max(y0 + 1u, static_cast<uint32_t>(std::clamp(yToFrac, 0.f, 1.f) * static_cast<float>(img->height)));
    const uint32_t stepX = std::max<uint32_t>(1u, img->width / 24u);
    const uint32_t stepY = std::max<uint32_t>(1u, (y1 - y0) / 8u);
    double sum = 0.0;
    uint32_t n = 0;
    for (uint32_t y = y0; y < std::min(y1, img->height); y += stepY) {
        const size_t row = static_cast<size_t>(y) * img->width * 4u;
        for (uint32_t x = 0; x < img->width; x += stepX) {
            const size_t idx = row + static_cast<size_t>(x) * 4u;
            sum += desktop_glass::detail::rgbLuma(
                img->pixels[idx + 2] / 255.f,
                img->pixels[idx + 1] / 255.f,
                img->pixels[idx + 0] / 255.f);
            ++n;
        }
    }
    return n > 0 ? static_cast<float>(sum / static_cast<double>(n)) : fallbackLuma;
}

/// 按壁纸主色提取温润深同色墨水（在暖杏粉壁纸上呈深暖棕灰，在蓝白雪山上呈深冷炭灰，告别生硬死黑）
uint32_t harmonizedDarkInk(uint32_t seedRgb, uint8_t alpha = 0xDCu) noexcept {
    float r = 0.f, g = 0.f, b = 0.f;
    desktop_glass::detail::unpackRgb(seedRgb, r, g, b);
    const float hr = 0.14f + r * 0.22f;
    const float hg = 0.14f + g * 0.19f;
    const float hb = 0.15f + b * 0.18f;
    return (static_cast<uint32_t>(alpha) << 24) | desktop_glass::detail::packRgb(hr, hg, hb);
}

/// 绘制无框悬浮日期标题（自动按背后壁纸局部亮度与主色调决定温润深同色或纯白微影）
void drawAdaptiveFloatingDate(SkCanvas& c, const std::string& text, float cx, float cy, float size, int weight,
                              const desktop_glass::BgraImage* backdrop, const desktop_glass::MonetPalette& monet, float yFrom, float yTo) {
    const float localLuma = sampleBackdropRegionLuma(backdrop, yFrom, yTo, monet.averageLuma);
    const bool useDarkInk = localLuma >= 0.56f;
    if (useDarkInk) {
        drawLabel(c, text, cx, cy + 0.5f, size, weight, 0x30FFFFFFu, TextAlign::Center);
        drawLabel(c, text, cx, cy, size, weight, harmonizedDarkInk(monet.seedRgb, 0xDCu), TextAlign::Center);
    } else {
        drawLabel(c, text, cx, cy + 1.0f, size, weight, 0x40000000u, TextAlign::Center);
        drawLabel(c, text, cx, cy, size, weight, 0xFAFFFFFFu, TextAlign::Center);
    }
}

/// 全新 4 款无框 3D 液态玻璃立体折射数字时钟（支持 sculpted / stacked / editorial / capsule / rim）：
/// - sculpted（默认）：1:1 复刻锁屏实拍图 —— 顶部日期 + 超大胖圆头 3D 折射数字 + 水滴双圆珠冒号；
/// - stacked：无框 巨幅上下双行 3D 液态玻璃立雕时钟；
/// - editorial：高对比度衬线体 3D 水晶立雕时钟 + 公历/农历日期；
/// - capsule：独立悬浮液态水滴玻璃胶囊时钟（日期小水滴 + HH/MM 双枚厚水晶玻璃块）；
/// - rim / digitalRim：保留 macOS 实机 60 刻度环绕数字表盘。
Node buildLiquidGlassClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (s.clockFace == "rim" || s.clockFace == "digitalRim") {
        return buildDigitalRimClockImpl(s, p, w, h, {});
    }

    int displayHour = static_cast<int>(s.now.wHour);
    if (s.clockHour12) {
        displayHour = displayHour % 12;
        if (displayHour == 0) displayHour = 12;
    }
    const std::string hh = fmt2(displayHour);
    const std::string mm = fmt2(s.now.wMinute);
    const std::string ss = fmt2(s.now.wSecond);
    const std::string dateStr = std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 " + weekdayShortZh(s.now.wDayOfWeek);
    const auto lun = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarStr = wideToUtf8(lun.monthName + lun.dayName);

    const auto mat = desktop_glass::parseMaterialKind(s.material, s.systemDark);
    const bool glassRefract = desktop_glass::materialNeedsBackdrop(mat) && !s.systemHighContrast;

    // 解析最终样式（兼容历史 default "classic" 自动走默认 sculpted 3D 液态玻璃雕塑）
    std::string style = s.clockFace;
    if (style.empty() || style == "classic" || style == "square" || style == "minimal") {
        style = "sculpted";
    }

    // 1×1 / 4×1 超窄条自适应
    if (h < 100.f) {
        const std::string timeStr = s.clockShowSeconds ? (hh + ":" + mm + ":" + ss) : (hh + ":" + mm);
        if (!glassRefract) {
            return UiNode::row()->setPadXY(14.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::Center)
                ->add(UiNode::label(timeStr, std::min(44.f, h * 0.62f), 700, p.textPrimary, TextAlign::Center));
        }
        return UiNode::custom(w, h, [timeStr, backdrop = s.backdrop, gpIn = s.glassParams, op = s.opacity](SkCanvas& c, float x, float y, float bw, float bh) {
            desktop_glass::LiquidGlassGlyphParams gp;
            gp.bevelPx = std::clamp(bh * 0.14f, 6.f, 12.f);
            gp.refraction = 0.72f + gpIn.refraction * 0.45f;
            gp.dispersion = gpIn.dispersion * 0.9f;
            gp.lightAngleDeg = gpIn.specularAngle;
            gp.opacity = op;
            drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                const float fs = std::min(bh * 0.76f, (bw * 0.88f) / std::max(0.5f, measureLabel(timeStr, 1.f, 700)));
                drawInflatedGlyphLabel(mc, timeStr, bw * 0.5f, bh * 0.5f, fs, 700, 0.045f, 0xFFFFFFFFu, TextAlign::Center);
            });
        })->setShrink(0.f);
    }

    // 非玻璃材质（纯黑曜石/纯白极简/彩色动态卡）优雅退回清晰高质感大字体排版
    if (!glassRefract) {
        auto root = UiNode::col()->setPadXY(18.f, 14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        root->add(UiNode::label(style == "editorial" ? (dateStr + " · " + lunarStr) : dateStr, 13.f, 600, p.textSecondary, TextAlign::Center));
        if (style == "stacked") {
            const float fs = std::min(w * 0.54f, h * 0.36f);
            root->add(UiNode::label(hh, fs, 700, p.textPrimary, TextAlign::Center)->setLineHeight(0.92f));
            root->add(UiNode::label(mm, fs, 700, p.textPrimary, TextAlign::Center)->setLineHeight(0.92f));
        } else {
            const std::string timeStr = s.clockShowSeconds ? (hh + ":" + mm + ":" + ss) : (hh + ":" + mm);
            const float fs = std::min(h * 0.54f, (w - 28.f) / std::max(0.5f, measureLabel(timeStr, 1.f, 700, style == "editorial")));
            root->add(UiNode::label(timeStr, fs, 700, p.textPrimary, TextAlign::Center)->setSerif(style == "editorial")->setLineHeight(0.96f));
        }
        return root;
    }

    // 真实物理 3D 液态玻璃雕塑渲染（无底框直接悬浮壁纸！）
    return UiNode::custom(w, h, [style, hh, mm, ss, showSec = s.clockShowSeconds, dateStr, lunarStr,
                                 backdrop = s.backdrop, gpIn = s.glassParams, monet = s.monet, op = s.opacity]
        (SkCanvas& c, float x, float y, float bw, float bh) {
        desktop_glass::LiquidGlassGlyphParams gp;
        gp.refraction = std::clamp(0.58f + gpIn.refraction * 0.34f, 0.28f, 1.05f);
        gp.dispersion = std::clamp(gpIn.dispersion * 0.55f, 0.0f, 0.48f);
        gp.specular = 0.62f;
        gp.volumeFrost = 0.14f;
        gp.shadowAlpha = 0.0f;
        gp.lightAngleDeg = gpIn.specularAngle;
        gp.opacity = op;

        // 款式 4：capsule（独立悬浮液态水滴玻璃胶囊时钟）
        if (style == "capsule") {
            const float topBarH = std::clamp(bh * 0.17f, 22.f, 30.f);
            const float padX = std::clamp(bw * 0.045f, 8.f, 18.f);
            const float gap = std::clamp(bw * 0.04f, 8.f, 16.f);
            const float tileY = topBarH + std::clamp(bh * 0.08f, 8.f, 16.f);
            const float tileH = std::max(54.f, bh - tileY - 8.f);
            const int tiles = showSec ? 3 : 2;
            const float tileW = (bw - padX * 2.f - gap * static_cast<float>(tiles - 1)) / static_cast<float>(tiles);
            const float tileR = std::min(tileW, tileH) * 0.30f;
            const float pillW = std::min(bw - padX * 2.f, std::max(112.f, measureLabel(dateStr, 12.f, 600) + 28.f));
            const float pillX = (bw - pillW) * 0.5f;

            gp.bevelPx = std::clamp(std::min(tileW, tileH) * 0.11f, 7.f, 13.f);
            gp.refraction = std::clamp(0.66f + gpIn.refraction * 0.32f, 0.35f, 1.05f);
            gp.specular = 0.46f;
            gp.volumeFrost = 0.11f;
            drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                SkPaint fp;
                fp.setAntiAlias(true);
                fp.setColor(0xFFFFFFFFu);
                // 顶部独立日期水滴胶囊
                mc.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(pillX, 4.f, pillW, topBarH), topBarH * 0.5f, topBarH * 0.5f), fp);
                // 下方独立悬浮厚水晶数字水滴块
                for (int i = 0; i < tiles; ++i) {
                    const float tx = padX + static_cast<float>(i) * (tileW + gap);
                    mc.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(tx, tileY, tileW, tileH), tileR, tileR), fp);
                }
            });

            // 胶囊内高锐度清透文字（随背后明暗与主色自动谐调）
            drawAdaptiveFloatingDate(c, dateStr, x + bw * 0.5f, y + 4.f + topBarH * 0.5f,
                                     std::clamp(topBarH * 0.46f, 10.5f, 13.f), 600, backdrop, monet, 0.0f, 0.25f);
            const std::string parts[3] = {hh, mm, ss};
            const float numFs = std::min(tileH * 0.64f, (tileW * 0.78f) / std::max(0.5f, measureLabel("88", 1.f, 700)));
            const float localL = sampleBackdropRegionLuma(backdrop, 0.30f, 0.90f, monet.averageLuma);
            const uint32_t darkInk = harmonizedDarkInk(monet.seedRgb, 0xCCu);
            for (int i = 0; i < tiles; ++i) {
                const float cx = x + padX + static_cast<float>(i) * (tileW + gap) + tileW * 0.5f;
                const float cy = y + tileY + tileH * 0.5f;
                const uint32_t ink = localL > 0.62f ? darkInk : 0xF5FFFFFFu;
                drawLabel(c, parts[i], cx, cy + 0.8f, numFs, 700, localL > 0.62f ? 0x36FFFFFFu : 0x36000000u, TextAlign::Center);
                drawLabel(c, parts[i], cx, cy, numFs, 700, ink, TextAlign::Center);
            }
            return;
        }

        // 辅助：逐字符舒展绘制（确保每个数字之间都有优雅独立呼吸间距，360° 完整展示厚水晶边缘）
        auto drawSpacedPair = [&](SkCanvas& mc, const std::string& twoDigits, float cx, float cy, float fs,
                                  float inflate, float extraGapRatio, bool serif) {
            if (twoDigits.size() != 2) {
                drawInflatedGlyphLabel(mc, twoDigits, cx, cy, fs, 700, inflate, 0xFFFFFFFFu, TextAlign::Center, serif);
                return;
            }
            const std::string d0 = twoDigits.substr(0, 1);
            const std::string d1 = twoDigits.substr(1, 1);
            const float w0 = measureLabel(d0, fs, 700, serif);
            const float w1 = measureLabel(d1, fs, 700, serif);
            const float gapPx = fs * extraGapRatio;
            const float tot = w0 + w1 + gapPx;
            const float leftX = cx - tot * 0.5f;
            // Georgia 衬线体旧式数字基线微调（让 3/4/5/7/9 上提、6/8 微沉，实现表盘级等高齐平）
            auto serifDy = [serif, fs](char ch) -> float {
                if (!serif) return 0.f;
                if (ch == '3' || ch == '4' || ch == '5' || ch == '7' || ch == '9') return -fs * 0.085f;
                if (ch == '6' || ch == '8') return fs * 0.045f;
                return 0.f;
            };
            drawInflatedGlyphLabel(mc, d0, leftX + w0 * 0.5f, cy + serifDy(d0[0]), fs, 700, inflate, 0xFFFFFFFFu, TextAlign::Center, serif);
            drawInflatedGlyphLabel(mc, d1, leftX + w0 + gapPx + w1 * 0.5f, cy + serifDy(d1[0]), fs, 700, inflate, 0xFFFFFFFFu, TextAlign::Center, serif);
        };

        // 款式 2：stacked（无框 巨幅上下双行 3D 液态玻璃立雕时钟）
        if (style == "stacked") {
            const float dateFs = std::clamp(bh * 0.075f, 11.5f, 17.f);
            const float dateY = dateFs * 0.85f + 4.f;
            const float areaTop = dateY + dateFs * 0.95f;
            const float areaH = std::max(60.f, bh - areaTop - 8.f);
            const float rowFs = std::min(areaH * 0.51f, (bw * 0.80f) / std::max(0.5f, measureLabel("88", 1.f, 700)));
            const float cy1 = areaTop + areaH * 0.255f;
            const float cy2 = areaTop + areaH * 0.745f;

            gp.bevelPx = std::clamp(rowFs * 0.085f, 5.f, 11.f);
            drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                drawSpacedPair(mc, hh, bw * 0.5f, cy1, rowFs, 0.018f, 0.065f, false);
                drawSpacedPair(mc, mm, bw * 0.5f, cy2, rowFs, 0.018f, 0.065f, false);
            });
            drawAdaptiveFloatingDate(c, dateStr, x + bw * 0.5f, y + dateY, dateFs, 600, backdrop, monet, 0.0f, 0.24f);
            return;
        }

        // 款式 3：editorial（极优雅高对比度衬线体 3D 液态玻璃立雕，逐字符等高对齐）
        if (style == "editorial") {
            const std::string subDate = dateStr + " · " + lunarStr;
            const float dateFs = std::clamp(bh * 0.095f, 11.5f, 16.f);
            const float dateY = bh * 0.14f;
            const float digitCy = bh * 0.585f;
            if (showSec) {
                const std::string timeStr = hh + ":" + mm + ":" + ss;
                const float unitW = std::max(0.5f, measureLabel(timeStr, 1.f, 700, true));
                const float fs = std::min(bh * 0.72f, (bw * 0.90f) / unitW);
                gp.bevelPx = std::clamp(fs * 0.115f, 6.f, 16.f);
                gp.specular = 0.94f;
                drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                    drawInflatedGlyphLabel(mc, timeStr, bw * 0.5f, digitCy, fs, 700, 0.020f, 0xFFFFFFFFu, TextAlign::Center, true);
                });
            } else {
                const float hhUnit = std::max(0.5f, measureLabel(hh, 1.f, 700, true)) + 0.07f;
                const float mmUnit = std::max(0.5f, measureLabel(mm, 1.f, 700, true)) + 0.07f;
                constexpr float kColonGapUnit = 0.34f;
                const float fs = std::min(bh * 0.74f, (bw * 0.90f) / (hhUnit + mmUnit + kColonGapUnit));
                const float hhW = hhUnit * fs;
                const float mmW = mmUnit * fs;
                const float colonW = kColonGapUnit * fs;
                const float startX = (bw - (hhW + colonW + mmW)) * 0.5f;
                const float colonCx = startX + hhW + colonW * 0.5f;
                const float dotR = std::clamp(fs * 0.074f, 4.5f, 12.f);
                const float dotDy = fs * 0.165f;

                gp.bevelPx = std::clamp(fs * 0.080f, 5.f, 10.f);
                gp.specular = 0.56f;
                drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                    drawSpacedPair(mc, hh, startX + hhW * 0.5f, digitCy, fs, 0.010f, 0.055f, true);
                    drawSpacedPair(mc, mm, startX + hhW + colonW + mmW * 0.5f, digitCy, fs, 0.010f, 0.055f, true);
                    SkPaint dotP;
                    dotP.setAntiAlias(true);
                    dotP.setColor(0xFFFFFFFFu);
                    mc.drawCircle(colonCx, digitCy - dotDy, dotR, dotP);
                    mc.drawCircle(colonCx, digitCy + dotDy, dotR, dotP);
                });
            }
            drawAdaptiveFloatingDate(c, subDate, x + bw * 0.5f, y + dateY, dateFs, 600, backdrop, monet, 0.0f, 0.28f);
            return;
        }

        // 款式 1（默认）：sculpted —— 1:1 复刻锁屏雪山实拍图「21:58」3D 液态玻璃胖圆头雕塑 + 双圆珠水滴冒号！
        const float dateFs = std::clamp(bh * 0.105f, 12.f, 19.f);
        const float dateY = bh * 0.135f;
        const float digitCy = bh * 0.585f;
        const float availH = bh * 0.76f;
        const float availW = bw * 0.93f;

        if (showSec) {
            const std::string timeStr = hh + ":" + mm + ":" + ss;
            const float fs = std::min(availH * 0.95f, availW / std::max(0.5f, measureLabel(timeStr, 1.f, 700)));
            gp.bevelPx = std::clamp(fs * 0.135f, 7.f, 18.f);
            drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                drawInflatedGlyphLabel(mc, timeStr, bw * 0.5f, digitCy, fs, 700, 0.046f, 0xFFFFFFFFu, TextAlign::Center);
            });
        } else {
            // 精确独立排布 "H H" + [两颗饱满圆球液态玻璃冒号] + "M M"，与实拍图 21:58 的舒展间距与圆润比例 1:1 对齐！
            const float hhUnit = std::max(0.5f, measureLabel(hh, 1.f, 700)) + 0.085f;
            const float mmUnit = std::max(0.5f, measureLabel(mm, 1.f, 700)) + 0.085f;
            constexpr float kColonGapUnit = 0.36f;
            const float totalUnit = hhUnit + mmUnit + kColonGapUnit;
            const float fs = std::min(availH * 1.12f, availW / totalUnit);
            const float hhW = hhUnit * fs;
            const float mmW = mmUnit * fs;
            const float colonW = kColonGapUnit * fs;
            const float startX = (bw - (hhW + colonW + mmW)) * 0.5f;
            const float colonCx = startX + hhW + colonW * 0.5f;
            const float dotR = std::clamp(fs * 0.090f, 5.f, 15.f);
            const float dotDy = fs * 0.175f;

            gp.bevelPx = std::clamp(fs * 0.088f, 5.5f, 11.5f);
            drawLiquidGlassSculptedMask(c, x, y, bw, bh, backdrop, gp, [&](SkCanvas& mc) {
                drawSpacedPair(mc, hh, startX + hhW * 0.5f, digitCy, fs, 0.026f, 0.072f, false);
                drawSpacedPair(mc, mm, startX + hhW + colonW + mmW * 0.5f, digitCy, fs, 0.026f, 0.072f, false);
                SkPaint dotP;
                dotP.setAntiAlias(true);
                dotP.setColor(0xFFFFFFFFu);
                mc.drawCircle(colonCx, digitCy - dotDy, dotR, dotP);
                mc.drawCircle(colonCx, digitCy + dotDy, dotR, dotP);
            });
        }
        drawAdaptiveFloatingDate(c, dateStr, x + bw * 0.5f, y + dateY, dateFs, 600, backdrop, monet, 0.0f, 0.28f);
    })->setShrink(0.f);
}

Node buildCityDigitalClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    // 仅在存在真实定位/配置城市时显示城市标，绝不硬编码假 "BJS"
    return buildDigitalRimClockImpl(s, p, w, h, s.weatherCity);
}

/// 桌面原生风格：Clock III（满幅方形 60 刻度 + 12/3/6/9 四向粗体数字 + 双段机械表针）
Node buildSquareClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f || (w >= 260.f && h < 260.f)) return buildDigitalRimClock(s, p, w, h);
    const float side = std::min(w, h);
    return UiNode::custom(w, h, [t = s.now, p, side](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        const float half = side * 0.5f - side * 0.055f;
        for (int i = 0; i < 60; ++i) {
            const float a = static_cast<float>(i) * kPi / 30.f - kPi * 0.5f;
            const bool major = (i % 5 == 0);
            const float outer = squareRadius(a, half);
            const float len = major ? side * 0.088f : side * 0.044f;
            c.drawLine(cx + std::cos(a) * outer, cy + std::sin(a) * outer,
                       cx + std::cos(a) * (outer - len), cy + std::sin(a) * (outer - len),
                       strokePaint(major ? p.textPrimary : p.textMuted, major ? 1.85f : 1.0f));
        }
        const float nr = half * 0.62f;
        const float fs = side * 0.15f;
        drawLabel(c, "12", cx, cy - nr, fs, 700, p.textPrimary, TextAlign::Center);
        drawLabel(c, "3", cx + nr, cy, fs, 700, p.textPrimary, TextAlign::Center);
        drawLabel(c, "6", cx, cy + nr, fs, 700, p.textPrimary, TextAlign::Center);
        drawLabel(c, "9", cx - nr, cy, fs, 700, p.textPrimary, TextAlign::Center);
        drawSplitClockHands(c, t, cx, cy, half * 0.90f, p, false);
    })->setShrink(0.f);
}

/// 桌面原生风格：Clock II（极简无数字 12 棒形时标圆盘）
Node buildMinimalDialClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) return buildDigitalRimClock(s, p, w, h);
    if (w >= 260.f && h < 260.f) return buildMediumAnalogClockCard(s, p, h, 1);
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)
        ->add(macosAnalogDial(s.now, p, std::min(w, h) - 8.f, 1, false));
}

Node buildClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) return buildDigitalRimClock(s, p, w, h);
    if (s.clockFace == "digitalRim") return buildDigitalRimClock(s, p, w, h);
    if (w >= 260.f && h < 260.f) {
        return buildMediumAnalogClockCard(s, p, h, s.clockFace == "minimal" ? 1 : 0);
    }
    // 根据右键/编辑器 faceStyle 无缝切换全部 4 款 macOS 实机时钟：
    // classic -> Clock I, minimal -> Clock II, square -> Clock III, digitalRim -> Clock Digital
    if (s.clockFace == "square") return buildSquareClock(s, p, w, h);
    if (s.clockFace == "minimal") return buildMinimalDialClock(s, p, w, h);
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)
        ->add(macosAnalogDial(s.now, p, std::min(w, h) - 8.f, 0, false));
}

Node buildWorldClock(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) return buildDigitalRimClock(s, p, w, h);
    const auto cities = resolvedWorldCities(s);
    if (w < 260.f) {
        // 桌面原生风格：的 2×2 四城表盘小卡
        auto root = UiNode::col()->setPad(10.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        for (int r = 0; r < 2; ++r) {
            auto row = UiNode::row()->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
            for (int cIdx = 0; cIdx < 2; ++cIdx) {
                const auto& c0 = cities[static_cast<size_t>(r * 2 + cIdx) % cities.size()];
                SYSTEMTIME ct = s.now;
                ct.wHour = static_cast<WORD>(c0.hour);
                ct.wMinute = static_cast<WORD>(c0.minute);
                row->add(macosAnalogDial(ct, p, 64.f, 0, true));
            }
            root->add(row);
        }
        return root;
    }
    if (h < 260.f) return buildWorldClockRow(s, p);

    // 大卡 2×2 四城大表盘 + 城市与时差
    auto root = UiNode::col()->setPad(18.f)->setGap(14.f)->setJustify(Justify::SpaceEvenly);
    for (int r = 0; r < 2; ++r) {
        auto row = UiNode::row()->setGrow(1.f)->setGap(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        for (int cIdx = 0; cIdx < 2; ++cIdx) {
            const auto& c0 = cities[static_cast<size_t>(r * 2 + cIdx) % cities.size()];
            SYSTEMTIME ct = s.now;
            ct.wHour = static_cast<WORD>(c0.hour);
            ct.wMinute = static_cast<WORD>(c0.minute);
            auto cell = UiNode::col()->setGrow(1.f)->setAlign(Align::Center)->setGap(4.f);
            cell->add(macosAnalogDial(ct, p, 96.f, 0, false));
            cell->add(UiNode::label(c0.name + " · " + fmt2(c0.hour) + ":" + fmt2(c0.minute), 12.f, 600, p.textPrimary, TextAlign::Center));
            row->add(cell);
        }
        root->add(row);
    }
    return root;
}

// ---------------- 2. 日历系列（桌面原生风格） ----------------

Node buildCalendar(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(UiNode::label(std::to_string(s.now.wDay), 36.f, 300, p.textPrimary)->setLineHeight(1.06f));
        if (w >= 140.f) {
            auto side = UiNode::col()->setGap(1.f);
            side->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek), 12.f, 700, p.red));
            side->add(UiNode::label(monthZh(s.now.wMonth), 12.f, 500, p.textSecondary));
            root->add(side);
        }
        return root;
    }

    // 小卡（164×164）：桌面原生风格：（左上单行月份 + 7 列月历 + 纯白正圆高亮今日）
    if (w < 260.f && h < 260.f) {
        auto root = UiNode::col()->setPadLTRB(14.f, 13.f, 14.f, 12.f)->setGap(5.f);
        root->add(UiNode::label(monthZh(s.now.wMonth), 13.f, 700, p.red));
        root->add(macosMonthGrid(s.now, p, w - 28.f, h - 43.f, 10.6f, false));
        return root;
    }

    // 中卡（340×164）：桌面原生风格：（左星期+大数字+两条半透明玻璃事件条，右完整月历）
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadLTRB(16.f, 14.f, 14.f, 14.f)->setGap(14.f)->setAlign(Align::Stretch);
        auto left = UiNode::col()->setWidth(148.f)->setShrink(0.f)->setJustify(Justify::SpaceBetween);
        auto dateBlock = UiNode::col()->setGap(0.f);
        dateBlock->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek), 11.f, 700, p.red));
        dateBlock->add(UiNode::label(std::to_string(s.now.wDay), 36.f, 300, p.textPrimary)->setLineHeight(1.00f));
        left->add(dateBlock);

        auto events = UiNode::col()->setGap(5.f);
        const uint32_t eventPillBg = p.macosClearGlass ? (p.dark ? 0x26FFFFFFu : 0x10000000u) : p.subtleTileBg;
        if (s.todos.empty()) {
            auto emptyPill = UiNode::row()->setPadXY(8.f, 7.f)->setBg(eventPillBg, 7.f)
                ->setAlign(Align::Center)->setGap(6.f);
            emptyPill->add(UiNode::box()->setSize(2.5f, 18.f)->setBg(p.textMuted, 1.5f)->setShrink(0.f));
            emptyPill->add(UiNode::label("今日无日程", 11.f, 500, p.textSecondary)->setGrow(1.f));
            events->add(emptyPill);
        } else {
            for (size_t i = 0; i < std::min<size_t>(2u, s.todos.size()); ++i) {
                const auto& item = s.todos[i];
                auto card = UiNode::row()->setPadXY(7.f, 5.f)->setGap(6.f)
                    ->setBg(eventPillBg, 7.f)->setAlign(Align::Center);
                card->add(UiNode::box()->setSize(2.5f, 24.f)->setBg(i == 0 ? p.red : p.blue, 1.5f)->setShrink(0.f));
                auto txt = UiNode::col()->setGrow(1.f)->setGap(0.f);
                txt->add(UiNode::label(item.title, 11.2f, 600, p.textPrimary));
                if (!item.timeText.empty()) {
                    txt->add(UiNode::label(item.timeText, 9.8f, 500, p.textSecondary));
                }
                card->add(txt);
                events->add(card);
            }
        }
        left->add(events);
        root->add(left);

        auto right = UiNode::col()->setGrow(1.f)->setGap(4.f);
        right->add(UiNode::label(monthZh(s.now.wMonth), 11.f, 700, p.textPrimary));
        right->add(macosMonthGrid(s.now, p, w - 192.f, h - 46.f, 10.2f, false));
        root->add(right);
        return root;
    }

    // 大卡（340×340）：桌面原生风格：（左今日时间轴+玻璃事件块，右明日时间轴）
    auto root = UiNode::row()->setPadXY(16.f, 16.f)->setGap(16.f)->setAlign(Align::Stretch);
    const float colW = (w - 48.f) * 0.5f;

    auto leftCol = UiNode::col()->setWidth(colW)->setGap(6.f);
    auto lHead = UiNode::col()->setGap(0.f);
    lHead->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek), 11.f, 700, p.red));
    lHead->add(UiNode::label(std::to_string(s.now.wDay), 34.f, 400, p.textPrimary)->setLineHeight(1.02f));
    leftCol->add(lHead);
    leftCol->add(UiNode::custom(colW, h - 94.f, [s, p](SkCanvas& c, float x, float y, float bw, float bh) {
        std::vector<island::macos_telemetry::TimelineEventInput> evInputs;
        evInputs.reserve(s.todos.size());
        for (const auto& t : s.todos) {
            evInputs.push_back({t.title, t.timeText});
        }
        constexpr int kSlots = 7;
        const auto tl = island::macos_telemetry::layoutCalendarTimeline(evInputs, s.now.wHour, s.now.wMinute, kSlots);
        const bool hasUntimed = !tl.untimedTitles.empty();
        const float untimedH = hasUntimed ? 22.f : 0.f;
        const float gridH = std::max(40.f, bh - untimedH - 8.f);
        const float rowH = gridH / static_cast<float>(kSlots);

        for (int i = 0; i < kSlots; ++i) {
            const float ly = y + static_cast<float>(i) * rowH + 8.f;
            drawLabel(c, std::to_string((tl.window.startHour + i) % 24), x + 16.f, ly, 10.f, 600, p.textMuted, TextAlign::Right);
            c.drawLine(x + 24.f, ly, x + bw, ly, strokePaint(p.divider, 0.7f));
        }
        const float nowY = y + 8.f + tl.window.nowFraction * gridH;
        c.drawCircle(x + 24.f, nowY, 3.0f, fillPaint(p.textPrimary));
        c.drawLine(x + 24.f, nowY, x + bw, nowY, strokePaint(p.textPrimary, 1.25f));

        const float trackX = x + 24.f;
        const float trackW = std::max(24.f, bw - 24.f);
        for (size_t i = 0; i < tl.timedEvents.size(); ++i) {
            const auto& ev = tl.timedEvents[i];
            const float colGap = ev.columnCount > 1 ? 3.f : 0.f;
            const float cellW = (trackW - colGap * static_cast<float>(ev.columnCount - 1)) / static_cast<float>(ev.columnCount);
            const float ex = trackX + static_cast<float>(ev.column) * (cellW + colGap);
            const float ey = y + 8.f + ev.topFrac * gridH;
            const float eh = std::min(std::max(20.f, ev.heightFrac * gridH), y + 8.f + gridH - ey - 2.f);
            if (eh < 18.f) continue;
            const SkRect box = SkRect::MakeXYWH(ex, ey, cellW, eh);
            c.drawRRect(SkRRect::MakeRectXY(box, 6.f, 6.f), fillPaint(p.subtleTileBg));
            c.drawRRect(SkRRect::MakeRectXY(box, 6.f, 6.f), strokePaint(p.subtleBorder, 0.7f));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(box.left() + 4.f, box.top() + 4.f, 2.5f, eh - 8.f), 1.5f, 1.5f),
                        fillPaint((i % 2 == 0) ? p.red : p.blue));
            drawTextBlock(c, ev.title, box.left() + 10.f, box.top() + 2.f, box.width() - 12.f, eh * 0.56f,
                          10.5f, 600, p.textPrimary, TextAlign::Left, 1);
            if (!ev.timeText.empty() && eh >= 26.f) {
                drawTextBlock(c, ev.timeText, box.left() + 10.f, box.top() + eh * 0.52f, box.width() - 12.f, eh * 0.42f,
                              9.f, 500, p.textSecondary, TextAlign::Left, 1);
            }
        }
        if (hasUntimed) {
            const float uy = y + bh - untimedH + 2.f;
            const std::string tag = "待办: " + tl.untimedTitles.front() +
                (tl.untimedTitles.size() > 1 ? (" +" + std::to_string(tl.untimedTitles.size() - 1)) : "");
            drawTextBlock(c, tag, x, uy, bw, untimedH - 2.f, 9.8f, 500, p.textSecondary, TextAlign::Left, 1);
        }
    })->setShrink(0.f));
    root->add(leftCol);

    auto rightCol = UiNode::col()->setWidth(colW)->setGap(6.f);
    rightCol->add(UiNode::label("明日", 11.f, 600, p.textSecondary)->setHeight(20.f));
    rightCol->add(UiNode::custom(colW, h - 64.f, [p](SkCanvas& c, float x, float y, float bw, float bh) {
        constexpr int kSlots = 8;
        const float rowH = bh / static_cast<float>(kSlots);
        for (int i = 0; i < kSlots; ++i) {
            const float ly = y + static_cast<float>(i) * rowH + 8.f;
            drawLabel(c, std::to_string(9 + i), x + 16.f, ly, 10.f, 600, p.textMuted, TextAlign::Right);
            c.drawLine(x + 24.f, ly, x + bw, ly, strokePaint(p.divider, 0.7f));
        }
    })->setShrink(0.f));
    root->add(rightCol);
    return root;
}

/// 桌面原生风格：Calendar Date（居中超大日期 + 顶部星期月份）
Node buildDateCard(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f || w >= 260.f) return buildCalendar(s, p, w, h);
    auto root = UiNode::col()->setPad(16.f)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(2.f);
    root->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek) + " · " + monthZh(s.now.wMonth), 15.f, 700, p.red, TextAlign::Center));
    root->add(UiNode::label(std::to_string(s.now.wDay), 68.f, 700, p.textPrimary, TextAlign::Center)->setLineHeight(0.98f));
    return root;
}

/// 桌面原生风格：Up Next Small / Medium（今日日程速览）
Node buildTodayUpNext(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) return buildCalendar(s, p, w, h);
    if (w >= 260.f) return buildCalendar(s, p, w, h);
    auto root = UiNode::col()->setPad(15.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(0.f);
    top->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek), 11.f, 700, p.red));
    top->add(UiNode::label(std::to_string(s.now.wDay), 32.f, 300, p.textPrimary)->setLineHeight(1.02f));
    root->add(top);
    if (s.todos.empty()) {
        auto mid = UiNode::col()->setGrow(1.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        mid->add(UiNode::label("今日无日程", 12.f, 500, p.textMuted, TextAlign::Center));
        root->add(mid);
    } else {
        auto list = UiNode::col()->setGap(5.f);
        for (size_t i = 0; i < std::min<size_t>(2u, s.todos.size()); ++i) {
            auto card = UiNode::row()->setPadXY(7.f, 5.f)->setGap(6.f)
                ->setBg(p.subtleTileBg, 7.f)->setBorder(p.subtleBorder, 0.7f)->setAlign(Align::Center);
            card->add(UiNode::box()->setSize(2.5f, 22.f)->setBg(i == 0 ? p.red : p.blue, 1.5f)->setShrink(0.f));
            auto txt = UiNode::col()->setGrow(1.f)->setGap(0.f);
            txt->add(UiNode::label(s.todos[i].title, 11.f, 600, p.textPrimary));
            if (!s.todos[i].timeText.empty()) txt->add(UiNode::label(s.todos[i].timeText, 9.5f, 500, p.textSecondary));
            card->add(txt);
            list->add(card);
        }
        root->add(list);
    }
    return root;
}

Node buildLunarCalendar(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarFull = wideToUtf8(lunar.monthName + lunar.dayName);
    if (h < 100.f) {
        return UiNode::row()->setPadXY(16.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label(lunarFull, 17.f, 600, p.textPrimary));
    }
    if (w < 260.f && h < 260.f) {
        auto root = UiNode::col()->setPadLTRB(14.f, 13.f, 14.f, 12.f)->setGap(4.f);
        auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        head->add(UiNode::label(monthZh(s.now.wMonth), 12.5f, 700, p.red));
        head->add(UiNode::label(lunarFull, 10.5f, 600, p.textSecondary, TextAlign::Right));
        root->add(head);
        root->add(macosMonthGrid(s.now, p, w - 28.f, h - 41.f, 10.2f, false));
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(18.f, 16.f)->setGap(8.f);
        auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        head->add(UiNode::label(monthZh(s.now.wMonth) + " · " + lunarFull, 16.f, 700, p.textPrimary));
        head->add(UiNode::label(wideToUtf8(lunar.gzYear + lunar.zodiac + L"年"), 12.f, 500, p.textSecondary, TextAlign::Right));
        root->add(head);
        root->add(macosMonthGrid(s.now, p, w - 36.f, h - 68.f, 12.5f, true));
        return root;
    }
    auto root = UiNode::row()->setPadXY(16.f, 14.f)->setGap(14.f)->setAlign(Align::Stretch);
    auto left = UiNode::col()->setWidth(114.f)->setShrink(0.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(2.f);
    top->add(UiNode::label(wideToUtf8(lunar.monthName), 11.5f, 700, p.red));
    top->add(UiNode::label(wideToUtf8(lunar.dayName), 30.f, 300, p.textPrimary)->setLineHeight(1.06f));
    left->add(top);
    left->add(UiNode::label(wideToUtf8(lunar.gzYear + lunar.zodiac + L"年") + "\n" +
                            std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日 " + weekdayShortZh(s.now.wDayOfWeek),
                            11.f, 500, p.textSecondary, TextAlign::Left, 2));
    root->add(left);
    root->add(macosMonthGrid(s.now, p, w - 160.f, h - 28.f, 10.5f, false)->setAlignSelf(Align::Center));
    return root;
}

// ---------------- 3. 提醒事项（桌面原生风格） ----------------

Node remindersListRows(const WidgetSnapshot& s, const WidgetPalette& p, size_t capacity, float rowH, bool showTime) {
    if (s.todos.empty()) {
        return UiNode::col()->setGrow(1.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label("暂无提醒事项", 12.5f, 500, p.textMuted, TextAlign::Center));
    }
    const size_t show = std::min(s.todos.size(), capacity);
    auto list = UiNode::col()->setGrow(1.f)->setGap(0.f);
    for (size_t i = 0; i < show; ++i) {
        const auto& item = s.todos[i];
        auto wrap = UiNode::col()->setShrink(0.f);
        auto row = UiNode::row()->setHeight(rowH - 1.f)->setAlign(Align::Center)->setGap(9.f);
        auto check = UiNode::box()->setSize(22.f, rowH - 2.f)->setShrink(0.f)
            ->setAlign(Align::Center)->setJustify(Justify::Center);
        if (!item.id.empty()) check->setHitTag("todo:" + item.id);
        check->add(UiNode::box()->setSize(16.5f, 16.5f)->setRadius(8.25f)
                       ->setBorder(p.macosClearGlass ? (p.dark ? 0x88FFFFFFu : 0x661C1F26u) : p.blue, 1.25f));
        row->add(check);
        row->add(UiNode::label(item.title, 12.8f, 500, p.textPrimary)->setGrow(1.f));
        if (showTime && !item.timeText.empty()) {
            row->add(UiNode::label(item.timeText, 10.8f, 500, p.textSecondary, TextAlign::Right)->setShrink(0.f));
        }
        wrap->add(row);
        if (i + 1 < show) {
            wrap->add(UiNode::divider(p.divider)->setMargin(30.f, 0.f, 0.f, 0.f));
        }
        list->add(wrap);
    }
    return list;
}

Node buildTodos(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string count = std::to_string(s.todos.size());
    const uint32_t titleCol = p.macosClearGlass ? p.textPrimary : p.blue;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(w >= 240.f && !s.todos.empty() ? s.todos.front().title : "提醒事项", 14.f, 600, p.textPrimary)->setGrow(1.f));
        root->add(UiNode::label(count, 26.f, 700, p.textPrimary, TextAlign::Right));
        return root;
    }

    auto listBadge = [&]() {
        return UiNode::box()->setSize(28.f, 28.f)->setBg(p.pillBg, 14.f)->setShrink(0.f)
            ->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(iconNode(Icon::Check, 14.f, p.textPrimary, 2.0f));
    };

    // 中卡（340×164）：桌面原生风格：中卡——左栏顶部图标+底部大计数与标题，右栏提醒列表！
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(16.f, 14.f)->setGap(14.f)->setAlign(Align::Stretch);
        auto left = UiNode::col()->setWidth(92.f)->setShrink(0.f)->setJustify(Justify::SpaceBetween);
        left->add(listBadge());
        auto stat = UiNode::col()->setGap(1.f);
        stat->add(UiNode::label(count, 32.f, 700, p.textPrimary)->setLineHeight(1.0f));
        stat->add(UiNode::label("提醒事项", 13.f, 700, titleCol));
        left->add(stat);
        root->add(left);
        root->add(remindersListRows(s, p, 4u, 33.f, true));
        return root;
    }

    // 大卡（340×340）：桌面原生风格：大卡——左上大数字+标题，右上图标，下方宽敞列表
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(18.f, 16.f)->setGap(10.f);
        auto head = UiNode::row()->setAlign(Align::Start)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::col()->setGap(1.f);
        left->add(UiNode::label(count, 30.f, 700, p.textPrimary)->setLineHeight(1.0f));
        left->add(UiNode::label("提醒事项", 14.f, 700, titleCol));
        head->add(left);
        head->add(listBadge());
        root->add(head);
        root->add(remindersListRows(s, p, 6u, 38.f, true));
        return root;
    }

    // 小卡（164×164）：桌面原生风格：（标题 Bold + 右上计数 Heavy/800 + 条目 Medium）
    auto root = UiNode::col()->setPadLTRB(15.f, 13.f, 15.f, 11.f)->setGap(5.f);
    auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    head->add(UiNode::label("提醒事项", 14.5f, 700, titleCol));
    head->add(UiNode::label(count, 26.f, 800, p.textPrimary, TextAlign::Right)->setLineHeight(1.0f));
    root->add(head);
    root->add(remindersListRows(s, p, 3u, 35.f, false));
    return root;
}

// ---------------- 4. 天气与日出日落（桌面原生风格） ----------------

Node macosHourlyRow(const WidgetSnapshot& s, const WidgetPalette& p) {
    const size_t n = std::min<size_t>(s.weatherHourly.size(), 6u);
    auto row = UiNode::row()->setJustify(n >= 4 ? Justify::SpaceBetween : Justify::SpaceEvenly)->setAlign(Align::Center);
    for (size_t i = 0; i < n; ++i) {
        const auto& hour = s.weatherHourly[i];
        // 最末列若处于傍晚 17~18 时，展示精致日落图标
        const bool isSunsetSlot = (i + 1 == n) && (hour.label == "17时" || hour.label == "18时");
        auto cell = UiNode::col()->setWidth(48.f)->setAlign(Align::Center)->setGap(4.f);
        cell->add(UiNode::label(hour.label, 11.f, 600, p.macosClearGlass ? p.textSecondary : p.textSecondary, TextAlign::Center));
        cell->add(macosWeatherIcon(hour.code, hour.day, 23.f, p, isSunsetSlot));
        cell->add(UiNode::label(std::to_string(hour.temp) + "°", 13.5f, 700, p.textPrimary, TextAlign::Center));
        row->add(cell);
    }
    return row;
}

Node buildWeather(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (!s.hasWeather) {
        if (h < 100.f) {
            return UiNode::row()->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(8.f)
                ->add(macosWeatherIcon(0, true, 22.f, p))
                ->add(w >= 140.f ? UiNode::label("暂无天气", 13.f, 500, p.textSecondary) : nullptr);
        }
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(s.weatherCity.empty() ? "天气" : s.weatherCity, 14.5f, 700, p.textPrimary));
        root->add(UiNode::label("--°", 42.f, 300, p.textSecondary)->setLineHeight(1.04f));
        root->add(UiNode::label("在控制中心配置城市", 11.5f, 500, p.textMuted));
        return root;
    }

    const std::string city = s.weatherCity.empty() ? "本地天气" : s.weatherCity;
    const std::string temp = std::to_string(s.weatherTemp) + "°";
    const std::string desc = weatherText(s.weatherCode, s.weatherIsDay);
    const std::string range = s.hasWeatherRange
        ? "最高 " + std::to_string(s.weatherHigh) + "°  最低 " + std::to_string(s.weatherLow) + "°"
        : std::string{};

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(macosWeatherIcon(s.weatherCode, s.weatherIsDay, 28.f, p));
        if (w >= 140.f) root->add(UiNode::label(temp, 34.f, 300, p.textPrimary)->setLineHeight(1.06f));
        if (w >= 260.f) {
            auto side = UiNode::col()->setGrow(1.f)->setAlign(Align::End);
            side->add(UiNode::label(city + " · " + desc, 13.f, 600, p.textPrimary, TextAlign::Right));
            if (!range.empty()) side->add(UiNode::label(range, 11.f, 500, p.textSecondary, TextAlign::Right));
            root->add(side);
        }
        return root;
    }

    // weatherForecast 小卡：桌面原生风格：底部中间 Daily Forecast 小卡
    if (s.kind == L"weatherForecast" && w < 260.f && !s.weatherDaily.empty()) {
        auto root = UiNode::col()->setPadLTRB(14.f, 12.f, 14.f, 11.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
        auto tl = UiNode::col()->setGap(0.f);
        tl->add(UiNode::label(city, 12.f, 700, p.textPrimary));
        tl->add(UiNode::label(temp, 28.f, 300, p.textPrimary)->setLineHeight(1.0f));
        top->add(tl);
        auto tr = UiNode::col()->setAlign(Align::End)->setGap(1.f);
        tr->add(macosWeatherIcon(s.weatherCode, s.weatherIsDay, 15.f, p));
        if (s.hasWeatherRange) {
            tr->add(UiNode::label("↑" + std::to_string(s.weatherHigh) + "°", 10.f, 600, p.textPrimary, TextAlign::Right));
            tr->add(UiNode::label("↓" + std::to_string(s.weatherLow) + "°", 10.f, 500, p.textSecondary, TextAlign::Right));
        }
        top->add(tr);
        root->add(top);

        auto rows = UiNode::col()->setGap(3.f);
        for (size_t i = 0; i < std::min<size_t>(4u, s.weatherDaily.size()); ++i) {
            const auto& d = s.weatherDaily[i];
            auto r = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
            r->add(UiNode::label(d.label, 11.f, 600, p.textPrimary)->setWidth(32.f));
            r->add(macosWeatherIcon(d.code, true, 14.f, p));
            r->add(UiNode::label(std::to_string(d.low) + "°", 11.f, 500, p.textSecondary, TextAlign::Right)->setWidth(24.f));
            r->add(UiNode::label(std::to_string(d.high) + "°", 11.f, 600, p.textPrimary, TextAlign::Right)->setWidth(24.f));
            rows->add(r);
        }
        root->add(rows);
        return root;
    }

    // weatherForecast 中卡：详情与多日预报双栏布局（严格预算，确保 4x2=340px 不裁切右栏高温）
    if (s.kind == L"weatherForecast" && w >= 260.f && h < 260.f && !s.weatherDaily.empty()) {
        const auto wb = island::macos_layout::computeWeatherForecastMediumBudget(w);
        auto root = UiNode::row()->setPadLTRB(wb.padX, wb.padTop, wb.padX, wb.padBottom)->setGap(wb.colGap)->setAlign(Align::Stretch);
        auto left = UiNode::col()->setWidth(wb.leftWidth)->setShrink(0.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
        auto tl = UiNode::col()->setGap(0.f);
        tl->add(UiNode::label(city, 12.5f, 700, p.textPrimary));
        tl->add(UiNode::label(temp, 32.f, 300, p.textPrimary)->setLineHeight(1.0f));
        top->add(tl);
        auto tr = UiNode::col()->setAlign(Align::End)->setGap(1.f);
        tr->add(macosWeatherIcon(s.weatherCode, s.weatherIsDay, 15.f, p));
        if (s.hasWeatherRange) {
            tr->add(UiNode::label("↑" + std::to_string(s.weatherHigh) + "°", 10.f, 600, p.textPrimary, TextAlign::Right));
            tr->add(UiNode::label("↓" + std::to_string(s.weatherLow) + "°", 10.f, 500, p.textSecondary, TextAlign::Right));
        }
        top->add(tr);
        left->add(top);

        // 桌面原生风格：下左 Details 详情字段
        auto details = UiNode::col()->setGap(4.f);
        auto d1 = UiNode::col()->setGap(0.f);
        d1->add(UiNode::label("天气实况", 10.f, 700, p.textPrimary));
        d1->add(UiNode::label(s.weatherFeels != kMissing
                                  ? (desc + " · 体感 " + std::to_string(s.weatherFeels) + "°")
                                  : desc,
                              10.f, 500, p.textSecondary));
        details->add(d1);
        auto d2 = UiNode::col()->setGap(0.f);
        d2->add(UiNode::label("相对湿度", 10.f, 700, p.textPrimary));
        d2->add(UiNode::label(s.weatherHumidity != kMissing
                                  ? (std::to_string(s.weatherHumidity) + "%")
                                  : (s.hasWeatherRange ? ("温差 " + std::to_string(s.weatherHigh - s.weatherLow) + "°") : "—"),
                              10.f, 500, p.textSecondary));
        details->add(d2);
        left->add(details);
        root->add(left);

        root->add(UiNode::divider(p.divider, true));

        // 右栏：4 日多日预报（动态温条宽度，杜绝右侧裁切）
        auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween);
        int lowest = s.weatherDaily.front().low;
        int highest = s.weatherDaily.front().high;
        for (const auto& day : s.weatherDaily) {
            lowest = std::min(lowest, day.low);
            highest = std::max(highest, day.high);
        }
        for (size_t i = 0; i < std::min<size_t>(4u, s.weatherDaily.size()); ++i) {
            const auto& d = s.weatherDaily[i];
            const float span = static_cast<float>(std::max(1, highest - lowest));
            const float from = static_cast<float>(d.low - lowest) / span;
            const float to = static_cast<float>(d.high - lowest) / span;
            auto r = UiNode::row()->setAlign(Align::Center)->setGap(wb.rowGap);
            r->add(UiNode::label(d.label, 11.f, 600, p.textPrimary)->setWidth(wb.dayLabelWidth)->setShrink(0.f));
            r->add(macosWeatherIcon(d.code, true, wb.iconSize, p));
            r->add(UiNode::label(std::to_string(d.low) + "°", 10.5f, 500, p.textSecondary, TextAlign::Right)->setWidth(wb.tempWidth)->setShrink(0.f));
            r->add(UiNode::custom(wb.barWidth, 4.f, [=, track = p.trackBg, barCol = p.macosClearGlass ? p.textPrimary : p.amber](SkCanvas& c, float x, float y, float bw, float bh) {
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), bh * 0.5f, bh * 0.5f), fillPaint(track));
                const float fw = std::max(bh, bw * (to - from));
                const float fl = std::min(x + bw * from, x + bw - fw);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(fl, y, fw, bh), bh * 0.5f, bh * 0.5f), fillPaint(barCol));
            })->setGrow(1.f)->setShrink(1.f));
            r->add(UiNode::label(std::to_string(d.high) + "°", 10.5f, 600, p.textPrimary, TextAlign::Right)->setWidth(wb.tempWidth)->setShrink(0.f));
            right->add(r);
        }
        root->add(right);
        return root;
    }

    // 小卡（164×164）：桌面原生风格：（城市名 Bold + 大号温度轻盈 Light 300 贴合 无衬线现代体 观感）
    if (w < 260.f) {
        auto root = UiNode::col()->setPadLTRB(16.f, 13.f, 16.f, 13.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(0.f);
        top->add(UiNode::label(city, 15.f, 700, p.textPrimary));
        top->add(UiNode::label(temp, 46.f, 300, p.textPrimary)->setLineHeight(0.98f));
        root->add(top);

        auto foot = UiNode::col()->setGap(2.f);
        foot->add(macosWeatherIcon(s.weatherCode, s.weatherIsDay, 22.f, p));
        foot->add(UiNode::label(desc, 13.5f, 600, p.textPrimary));
        if (!range.empty()) foot->add(UiNode::label(range, 11.f, 500, p.textSecondary));
        root->add(foot);
        return root;
    }

    // 中卡 / 大卡：桌面原生风格：（右顶云朵对齐左顶城市、右底状态对齐左底温度！）
    auto header = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Stretch);
    auto left = UiNode::col()->setGap(0.f);
    left->add(UiNode::label(city, 15.f, 700, p.textPrimary));
    left->add(UiNode::label(temp, 45.f, 300, p.textPrimary)->setLineHeight(0.98f));
    header->add(left);

    auto right = UiNode::col()->setAlign(Align::End)->setJustify(Justify::SpaceBetween);
    right->add(macosWeatherIcon(s.weatherCode, s.weatherIsDay, 24.f, p));
    auto rBot = UiNode::col()->setAlign(Align::End)->setGap(1.f);
    rBot->add(UiNode::label(desc, 14.f, 600, p.textPrimary, TextAlign::Right));
    if (!range.empty()) rBot->add(UiNode::label(range, 11.f, 500, p.textSecondary, TextAlign::Right));
    right->add(rBot);
    header->add(right);

    auto root = UiNode::col()->setPadLTRB(16.f, 13.f, 16.f, 12.f)->setJustify(Justify::SpaceBetween);
    root->add(header);
    if (s.weatherHourly.size() >= 3) {
        if (h >= 260.f) root->add(UiNode::divider(p.divider));
        root->add(macosHourlyRow(s, p));
    } else {
        auto facts = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        if (s.weatherFeels != kMissing) facts->add(UiNode::label("体感 " + std::to_string(s.weatherFeels) + "°", 12.f, 600, p.textSecondary));
        if (s.weatherHumidity != kMissing) facts->add(UiNode::label("湿度 " + std::to_string(s.weatherHumidity) + "%", 12.f, 600, p.textSecondary));
        if (s.weatherFeels == kMissing && s.weatherHumidity == kMissing && !range.empty()) {
            facts->add(UiNode::label(range, 12.f, 600, p.textSecondary));
        }
        root->add(facts);
    }
    if (h >= 260.f && !s.weatherDaily.empty()) {
        root->add(UiNode::divider(p.divider));
        int lowest = s.weatherDaily.front().low;
        int highest = s.weatherDaily.front().high;
        for (const auto& day : s.weatherDaily) {
            lowest = std::min(lowest, day.low);
            highest = std::max(highest, day.high);
        }
        auto list = UiNode::col()->setGap(2.f);
        const size_t maxDays = std::min<size_t>(5u, s.weatherDaily.size());
        for (size_t i = 0; i < maxDays; ++i) {
            const auto& day = s.weatherDaily[i];
            const float span = static_cast<float>(std::max(1, highest - lowest));
            const float from = static_cast<float>(day.low - lowest) / span;
            const float to = static_cast<float>(day.high - lowest) / span;
            auto row = UiNode::row()->setAlign(Align::Center)->setHeight(25.f);
            row->add(UiNode::label(day.label, 12.5f, 600, p.textPrimary)->setWidth(44.f));
            row->add(macosWeatherIcon(day.code, true, 18.f, p));
            row->add(UiNode::label(std::to_string(day.low) + "°", 12.5f, 500, p.textSecondary, TextAlign::Right)->setWidth(36.f));
            row->add(UiNode::spacer());
            row->add(UiNode::custom(w - 196.f, 4.5f, [=, track = p.trackBg, barCol = p.macosClearGlass ? p.textPrimary : p.amber](SkCanvas& c, float x, float y, float bw, float bh) {
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), bh * 0.5f, bh * 0.5f), fillPaint(track));
                const float fw = std::max(bh, bw * (to - from));
                const float fl = std::min(x + bw * from, x + bw - fw);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(fl, y, fw, bh), bh * 0.5f, bh * 0.5f), fillPaint(barCol));
            })->setShrink(0.f));
            row->add(UiNode::spacer());
            row->add(UiNode::label(std::to_string(day.high) + "°", 12.5f, 600, p.textPrimary, TextAlign::Right)->setWidth(32.f));
            list->add(row);
        }
        root->add(list);
    }
    return root;
}

/// 桌面原生风格：右下角 Sunrise and Sunset（顶小日落图标 + 大号时刻 + 晨曦柔光正弦太阳弧 + 发光太阳点）
Node buildDaylight(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int nowMin = static_cast<int>(s.now.wHour) * 60 + static_cast<int>(s.now.wMinute);
    const bool hasSun = (s.weatherSunriseMin >= 0 && s.weatherSunsetMin > s.weatherSunriseMin &&
                         !s.weatherSunrise.empty() && !s.weatherSunset.empty());
    const float hourFrac = std::clamp(static_cast<float>(nowMin) / 1440.f, 0.f, 1.f);
    const bool daytime = hasSun ? (nowMin >= s.weatherSunriseMin && nowMin < s.weatherSunsetMin)
                                : s.weatherIsDay;
    const float riseFrac = hasSun ? std::clamp(static_cast<float>(s.weatherSunriseMin) / 1440.f, 0.05f, 0.45f) : 0.25f;
    const float setFrac = hasSun ? std::clamp(static_cast<float>(s.weatherSunsetMin) / 1440.f, 0.55f, 0.95f) : 0.75f;
    const auto tier = island::macos_layout::classifyMacosWidgetTier(w, h);
    if (tier != island::macos_layout::MacosWidgetTier::Standard) {
        const auto cb = island::macos_layout::computeCompactHeightBudget(w, h);
        const std::string primaryTime = hasSun ? (daytime ? s.weatherSunset : s.weatherSunrise) : "—";
        if (tier == island::macos_layout::MacosWidgetTier::CompactSquare) {
            auto root = UiNode::col()->setPadXY(cb.padX, cb.padY)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(4.f);
            root->add(macosWeatherIcon(0, true, 16.f, p, true));
            root->add(UiNode::label(primaryTime, 15.f, 700, p.textPrimary, TextAlign::Center));
            return root;
        }
        auto root = UiNode::row()->setPadXY(cb.padX, cb.padY)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        left->add(macosWeatherIcon(0, true, 16.f, p, true));
        auto info = UiNode::col()->setGap(1.f);
        info->add(UiNode::label(hasSun ? (daytime ? "日落" : "日出") : "日出日落", 10.5f, 700, p.textSecondary));
        info->add(UiNode::label(primaryTime, 18.f, 600, p.textPrimary));
        left->add(info);
        root->add(left);
        if (cb.showSecondaryLine) {
            root->add(UiNode::label(hasSun ? (daytime ? ("日出 " + s.weatherSunrise) : ("日落 " + s.weatherSunset)) : "等待数据",
                                    11.f, 500, p.textSecondary, TextAlign::Right));
        }
        return root;
    }
    auto root = UiNode::col()->setPadLTRB(15.f, 13.f, 15.f, 12.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(1.f);
    auto badge = UiNode::row()->setGap(4.f)->setAlign(Align::Center);
    badge->add(macosWeatherIcon(0, true, 13.f, p, true));
    badge->add(UiNode::label(hasSun ? (daytime ? "日落" : "日出") : "日出日落", 11.f, 700, p.textSecondary));
    top->add(badge);
    top->add(UiNode::label(hasSun ? (daytime ? s.weatherSunset : s.weatherSunrise) : "—", 25.f, 600, p.textPrimary)->setLineHeight(1.04f));
    root->add(top);

    const float chartW = w - 30.f;
    const float chartH = h >= 260.f ? 150.f : 58.f;
    root->add(UiNode::custom(chartW, chartH, [hourFrac, riseFrac, setFrac, hasSun, p](SkCanvas& c, float x, float y, float bw, float bh) {
        const float horizonY = y + bh * 0.56f;
        const float amp = bh * 0.36f;
        const float noonFrac = (riseFrac + setFrac) * 0.5f;
        const float halfDay = std::max(0.12f, (setFrac - riseFrac) * 0.5f);
        auto sunHeight = [&](float t) -> float {
            // 将日出与日落精确对齐地平线交点，正午最高
            const float rel = (t - noonFrac) / halfDay;
            return std::cos(std::clamp(rel, -1.8f, 1.8f) * (kPi * 0.5f));
        };

        // 地平线以上弧面柔光渐变填充
        SkPathBuilder fillPb;
        SkPathBuilder linePb;
        constexpr int kN = 48;
        for (int i = 0; i <= kN; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kN);
            const float px = x + bw * t;
            const float py = horizonY - sunHeight(t) * amp;
            if (i == 0) {
                linePb.moveTo(px, py);
                fillPb.moveTo(px, horizonY);
                fillPb.lineTo(px, py);
            } else {
                linePb.lineTo(px, py);
                fillPb.lineTo(px, py);
            }
        }
        fillPb.lineTo(x + bw, horizonY);
        fillPb.close();

        c.save();
        c.clipRect(SkRect::MakeLTRB(x, y, x + bw, horizonY), true);
        SkColor4f gCols[2] = {
            SkColor4f::FromColor(withAlpha(p.textPrimary, hasSun ? 0.24f : 0.10f)),
            SkColor4f::FromColor(withAlpha(p.textPrimary, 0.02f)),
        };
        SkPoint pts[2] = {{x, y}, {x, horizonY}};
        SkPaint gp;
        gp.setAntiAlias(true);
        gp.setShader(SkShaders::LinearGradient(pts, {{gCols, {}, SkTileMode::kClamp}, {}}));
        c.drawPath(fillPb.detach(), gp);
        c.restore();

        c.drawLine(x, horizonY, x + bw, horizonY, strokePaint(p.divider, 1.0f));
        const SkPath curve = linePb.detach();
        c.save();
        c.clipRect(SkRect::MakeLTRB(x, y, x + bw, horizonY), true);
        c.drawPath(curve, strokePaint(hasSun ? p.textPrimary : p.textMuted, 2.2f));
        c.restore();
        c.save();
        c.clipRect(SkRect::MakeLTRB(x, horizonY, x + bw, y + bh), true);
        c.drawPath(curve, strokePaint(p.textMuted, 1.6f));
        c.restore();

        if (hasSun) {
            const float sx = x + bw * hourFrac;
            const float sy = horizonY - sunHeight(hourFrac) * amp;
            c.drawCircle(sx, sy, 7.5f, fillPaint(withAlpha(p.textPrimary, 0.26f)));
            c.drawCircle(sx, sy, 4.0f, fillPaint(p.textPrimary));
        }
    })->setShrink(0.f));

    root->add(UiNode::label(hasSun ? (daytime ? ("日出: " + s.weatherSunrise) : ("日落: " + s.weatherSunset)) : "等待天气日照数据",
                            11.f, 500, p.textSecondary));
    return root;
}

// ---------------- 5. 电池 / 无线设备 / 系统仪表（桌面原生风格） ----------------

Node macosRing(float dia, float stroke, float frac, uint32_t color, uint32_t track, Icon icon, uint32_t ink) {
    return UiNode::custom(dia, dia, [=](SkCanvas& c, float x, float y, float bw, float bh) {
        const float cx = x + bw * 0.5f;
        const float cy = y + bh * 0.5f;
        const float r = (dia - stroke - 1.f) * 0.5f;
        c.drawCircle(cx, cy, r, strokePaint(track, stroke));
        if (frac > 0.004f) {
            const SkRect arcRect = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
            c.drawArc(arcRect, -90.f, 360.f * std::min(frac, 1.f), false, strokePaint(color, stroke));
        }
        glyphs::drawIcon(c, icon, cx, cy, dia * 0.36f, ink, 1.85f);
    })->setShrink(0.f);
}

Node macosRingGrid(const std::vector<Gauge>& items, const WidgetPalette& p, float w, float h, bool showLabels) {
    const size_t limit = h < 100.f ? (w < 140.f ? 1u : w < 260.f ? 2u : 4u) : 4u;
    const size_t count = std::min(items.size(), limit);
    if (h < 100.f) {
        auto row = UiNode::row()->setPadXY(14.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        for (size_t i = 0; i < count; ++i) {
            row->add(macosRing(48.f, 4.0f, std::max(0.f, items[i].pct) / 100.f, items[i].color, p.trackBg, items[i].icon, p.textPrimary));
        }
        return row;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly)->setGap(10.f);
        for (size_t r = 0; r < 2; ++r) {
            auto row = UiNode::row()->setGap(14.f)->setAlign(Align::Center)->setJustify(Justify::Center);
            for (size_t cIdx = 0; cIdx < 2; ++cIdx) {
                const size_t idx = r * 2 + cIdx;
                if (idx < count) {
                    row->add(macosRing(56.f, 4.0f, std::max(0.f, items[idx].pct) / 100.f, items[idx].color, p.trackBg, items[idx].icon, p.textPrimary));
                } else {
                    row->add(UiNode::custom(56.f, 56.f, [track = p.trackBg](SkCanvas& c, float x, float y, float bw, float bh) {
                        c.drawCircle(x + bw * 0.5f, y + bh * 0.5f, 25.5f, strokePaint(track, 4.0f));
                    })->setShrink(0.f));
                }
            }
            root->add(row);
        }
        return root;
    }
    // 大卡（340×340）：桌面原生风格：右侧大卡横排设备列表！
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(18.f, 16.f)->setGap(0.f)->setJustify(Justify::SpaceEvenly);
        const size_t rows = std::max<size_t>(4u, std::min<size_t>(6u, items.size()));
        for (size_t i = 0; i < rows; ++i) {
            auto wrap = UiNode::col()->setShrink(0.f);
            auto row = UiNode::row()->setHeight(44.f)->setAlign(Align::Center)->setGap(12.f);
            if (i < items.size()) {
                row->add(iconNode(items[i].icon, 18.f, p.textPrimary, 1.85f));
                auto mid = UiNode::col()->setGrow(1.f)->setGap(4.f);
                auto lbl = UiNode::row()->setJustify(Justify::SpaceBetween);
                lbl->add(UiNode::label(items[i].name, 12.5f, 600, p.textPrimary));
                lbl->add(UiNode::label(percentText(items[i].pct), 12.5f, 600, p.textSecondary, TextAlign::Right));
                mid->add(lbl);
                mid->add(UiNode::progressBar(4.5f, std::max(0.f, items[i].pct) / 100.f, items[i].color, p.trackBg));
                row->add(mid);
            } else {
                row->add(UiNode::spacer());
            }
            wrap->add(row);
            if (i + 1 < rows) wrap->add(UiNode::divider(p.divider));
            root->add(wrap);
        }
        return root;
    }
    auto row = UiNode::row()->setPadXY(16.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < 4; ++i) {
        auto cell = UiNode::col()->setWidth(70.f)->setAlign(Align::Center)->setGap(4.f);
        if (i < count) {
            cell->add(macosRing(58.f, 4.2f, std::max(0.f, items[i].pct) / 100.f, items[i].color, p.trackBg, items[i].icon, p.textPrimary));
            cell->add(UiNode::label(percentText(items[i].pct), 14.5f, 600, p.textPrimary, TextAlign::Center));
            if (showLabels) cell->add(UiNode::label(items[i].name, 10.5f, 500, p.textSecondary, TextAlign::Center));
        } else {
            cell->add(UiNode::custom(58.f, 58.f, [track = p.trackBg](SkCanvas& c, float x, float y, float bw, float bh) {
                c.drawCircle(x + bw * 0.5f, y + bh * 0.5f, 26.5f, strokePaint(track, 4.2f));
            })->setShrink(0.f));
            cell->add(UiNode::label(" ", 14.5f, 500, p.textMuted, TextAlign::Center));
            if (showLabels) cell->add(UiNode::label(" ", 10.5f, 500, p.textMuted, TextAlign::Center));
        }
        row->add(cell);
    }
    return row;
}

Node buildSystem(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::vector<Gauge> items{
        {Icon::Cpu, "处理器", s.cpuPct, p.blue},
        {Icon::Memory, "内存", s.memPct, p.green},
        {Icon::Gpu, "显卡", s.gpuPct, p.purple},
        {Icon::Disk, "磁盘", s.diskPct, p.amber},
    };
    return macosRingGrid(items, p, w, h, true);
}

Node buildWireless(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    std::vector<Gauge> items;
    if (s.hostBatteryPct >= 0) {
        const auto hp = static_cast<float>(std::clamp(s.hostBatteryPct, 0, 100));
        items.push_back({Icon::Laptop, "本机", hp, hp <= 20.f && !s.hostBatteryCharging ? p.red : p.green});
    }
    for (const auto& d : s.devices) {
        const auto pct = static_cast<float>(std::clamp(d.percent, 0, 100));
        items.push_back({deviceIcon(d.name), d.name, pct, pct <= 20.f && !d.charging ? p.red : p.green});
    }
    return macosRingGrid(items, p, w, h, !items.empty());
}

// ---------------- 6. 实时网速（桌面原生风格） ----------------

Node macosStocksChart(const std::vector<float>& series, float fallbackVal, float cw, float ch, const WidgetPalette& p) {
    return UiNode::custom(cw, ch, [series, fallbackVal, p](SkCanvas& c, float x, float y, float bw, float bh) {
        if (bw < 16.f || bh < 16.f) return;
        const float midY = y + bh * 0.42f;
        for (float dx = 0.f; dx < bw; dx += 6.f) {
            c.drawLine(x + dx, midY, std::min(x + bw, x + dx + 3.f), midY, strokePaint(p.textMuted, 0.8f));
        }

        const uint32_t lineCol = p.macosClearGlass ? p.textPrimary : p.blue;
        if (series.size() < 2) {
            // 仅凭真实采样点绘制趋势曲线；尚无历史采样序列时绝不用正弦波伪造假曲线
            if (fallbackVal >= 0.f) {
                const float norm = std::clamp(fallbackVal / std::max(fallbackVal * 1.35f, 100.f), 0.14f, 0.78f);
                const float py = y + bh - 4.f - norm * (bh - 10.f);
                c.drawLine(x, py, x + bw, py, strokePaint(withAlpha(lineCol, 0.75f), 1.8f));
            }
            return;
        }
        SkPathBuilder linePb;
        SkPathBuilder areaPb;
        const size_t nPts = series.size();
        float maxV = std::max(fallbackVal, 100.f);
        for (float v : series) maxV = std::max(maxV, v);
        float lastX = x;
        for (size_t i = 0; i < nPts; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(nPts - 1);
            const float px = x + bw * t;
            const float norm = std::clamp(series[i] / (maxV * 1.15f), 0.08f, 0.92f);
            const float py = y + bh - 4.f - norm * (bh - 10.f);
            if (i == 0) {
                linePb.moveTo(px, py);
                areaPb.moveTo(px, y + bh);
                areaPb.lineTo(px, py);
            } else {
                linePb.lineTo(px, py);
                areaPb.lineTo(px, py);
            }
            lastX = px;
        }
        areaPb.lineTo(lastX, y + bh);
        areaPb.close();
        SkColor4f cols[2] = {
            SkColor4f::FromColor(withAlpha(lineCol, 0.34f)),
            SkColor4f::FromColor(withAlpha(lineCol, 0.0f)),
        };
        SkPoint pts[2] = {{x, y}, {x, y + bh}};
        SkPaint ap;
        ap.setAntiAlias(true);
        ap.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        c.drawPath(areaPb.detach(), ap);
        c.drawPath(linePb.detach(), strokePaint(lineCol, 2.0f));
    })->setShrink(0.f);
}

Node buildNetSpeed(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(iconNode(Icon::ArrowDown, 24.f, p.textPrimary, 2.2f));
        root->add(UiNode::label("↓ " + rateText(s.netDownKbps), 14.f, 600, p.textPrimary));
        if (w >= 260.f) root->add(UiNode::label("↑ " + rateText(s.netUpKbps), 14.f, 500, p.textSecondary));
        return root;
    }

    // 中卡（340×164）：桌面原生风格：Stocks Symbol Medium——左指标摘要+底部大数，右纯白趋势曲线！
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(16.f, 14.f)->setGap(16.f)->setAlign(Align::Stretch);
        auto left = UiNode::col()->setWidth(134.f)->setShrink(0.f)->setJustify(Justify::SpaceBetween);
        auto head = UiNode::col()->setGap(1.f);
        head->add(UiNode::label("实时网速", 13.5f, 700, p.textPrimary));
        head->add(UiNode::label("网络实时吞吐", 10.f, 500, p.textSecondary));
        left->add(head);

        auto rows = UiNode::col()->setGap(3.f);
        auto r1 = UiNode::row()->setJustify(Justify::SpaceBetween);
        r1->add(UiNode::label("上行", 10.5f, 500, p.textMuted));
        r1->add(UiNode::label(rateText(s.netUpKbps), 10.5f, 600, p.textPrimary, TextAlign::Right));
        rows->add(r1);
        auto r2 = UiNode::row()->setJustify(Justify::SpaceBetween);
        r2->add(UiNode::label("延迟", 10.5f, 500, p.textMuted));
        r2->add(UiNode::label(s.netPingMs >= 0.f ? (std::to_string(static_cast<int>(std::lround(s.netPingMs))) + " ms") : "—",
                              10.5f, 600, p.textPrimary, TextAlign::Right));
        rows->add(r2);
        left->add(rows);

        left->add(UiNode::label(rateText(s.netDownKbps), 26.f, 500, p.textPrimary)->setLineHeight(1.04f));
        root->add(left);

        auto right = UiNode::col()->setGrow(1.f)->setJustify(Justify::SpaceBetween);
        auto rHead = UiNode::row()->setJustify(Justify::End);
        rHead->add(UiNode::label("↑ " + rateText(s.netUpKbps), 11.5f, 600, p.textSecondary, TextAlign::Right));
        right->add(rHead);
        right->add(macosStocksChart(s.netDownHistory, std::max(0.f, s.netDownKbps), w - 182.f, 96.f, p));
        root->add(right);
        return root;
    }

    // 小卡 / 大卡：桌面原生风格
    auto root = UiNode::col()->setPadLTRB(15.f, 13.f, 15.f, 12.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto titleCol = UiNode::col()->setGap(1.f);
    titleCol->add(UiNode::label("实时网速", 13.f, 700, p.textPrimary));
    titleCol->add(UiNode::label("下行速率", 10.f, 500, p.textSecondary));
    head->add(titleCol);
    head->add(UiNode::label("↑ " + rateText(s.netUpKbps), 11.f, 600, p.textSecondary, TextAlign::Right));
    root->add(head);
    root->add(macosStocksChart(s.netDownHistory, std::max(0.f, s.netDownKbps), w - 30.f, h >= 260.f ? 176.f : 56.f, p));
    root->add(UiNode::label(rateText(s.netDownKbps), w >= 260.f ? 32.f : 25.f, 600, p.textPrimary, TextAlign::Right)->setLineHeight(1.04f));
    return root;
}

// ---------------- 7. 备忘录（桌面原生风格） ----------------

Node buildNote(const WidgetSnapshot& s, const WidgetPalette& p, float /*w*/, float h) {
    const std::string title = s.noteTitle.empty() ? "备忘录" : s.noteTitle;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(8.f)->setAlign(Align::Center);
        root->add(UiNode::label(s.noteText.empty() ? title : s.noteText, 13.f, 500, p.textPrimary)->setGrow(1.f));
        return root;
    }
    auto root = UiNode::col()->setGap(0.f);
    // 复刻 Notes 顶栏：默认彩色动态卡呈现正宗 经典备忘录 暖琥珀金顶栏；自定义彩卡色或其余材质呈柔滑半透明玻璃条
    const auto mat = desktop_glass::parseMaterialKind(s.material, s.systemDark);
    const bool classicNoteYellowBar = (mat == desktop_glass::WidgetMaterialKind::ColorCard && s.cardColor.empty());
    auto bar = UiNode::row()->setHeight(36.f)->setPadXY(15.f, 0.f)
        ->setBg(classicNoteYellowBar ? 0xFFF5B800u : p.subtleTileBg)
        ->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    bar->add(UiNode::label(title, 13.f, 700, classicNoteYellowBar ? 0xFFFFFFFFu : p.textPrimary));
    bar->add(UiNode::label(std::to_string(s.now.wMonth) + "/" + std::to_string(s.now.wDay), 11.f, 600,
                           classicNoteYellowBar ? 0xE6FFFFFFu : p.textSecondary, TextAlign::Right));
    root->add(bar);
    root->add(UiNode::divider(p.divider));

    auto body = UiNode::col()->setGrow(1.f)->setPadXY(15.f, 10.f)->setGap(4.f);
    if (s.noteText.empty()) {
        body->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label("暂无备忘录", 12.5f, 500, p.textMuted, TextAlign::Center));
    } else {
        body->add(UiNode::label(s.noteText, 12.8f, 500, p.textPrimary, TextAlign::Left, h >= 260.f ? 10 : 4)->setLineHeight(1.42f));
    }
    root->add(body);
    return root;
}

// ---------------- 8. 屏幕时长 / 专注统计（桌面原生风格） ----------------

Node buildScreenTime(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int mins = (s.kind == L"focusStats") ? s.focusTodayMinutes : s.screenTimeTodayMinutes;
    const std::string heading = (s.kind == L"focusStats") ? "今日专注" : "屏幕使用时间";
    const std::string value = mins >= 0 ? durationZh(mins) : "—";
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(heading, 12.5f, 600, p.textSecondary));
        root->add(UiNode::label(value, 18.f, 700, p.textPrimary, TextAlign::Right));
        return root;
    }

    const int goal = std::max(1, s.focusGoalMinutes);
    const float pct = mins >= 0 ? std::clamp(static_cast<float>(mins) / static_cast<float>(goal), 0.f, 1.f) : 0.f;
    const uint32_t barCol = p.macosClearGlass ? p.textPrimary : p.blue;
    auto root = UiNode::col()->setPadLTRB(16.f, 13.f, 16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::col()->setGap(2.f);
    head->add(UiNode::label(heading, 11.5f, 600, p.textSecondary));
    head->add(UiNode::label(value, h >= 260.f ? 32.f : 26.f, 600, p.textPrimary)->setLineHeight(1.06f));
    root->add(head);

    auto barWrap = UiNode::col()->setGap(6.f);
    barWrap->add(slimProgressBar(w - 32.f, 7.f, pct, barCol, p.trackBg));
    auto foot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    foot->add(UiNode::label("目标 " + durationZh(goal), 11.f, 500, p.textSecondary));
    foot->add(UiNode::label(mins >= 0 ? (std::to_string(static_cast<int>(std::lround(pct * 100.f))) + "%") : "暂无读数",
                            11.f, 600, p.textMuted, TextAlign::Right));
    barWrap->add(foot);
    root->add(barWrap);
    return root;
}

// ---------------- 9. 快捷开关（桌面原生风格） ----------------

Node buildQuickToggle(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    struct Mode { const char* key; Icon icon; const char* name; int action; };
    const Mode modes[] = {
        {"wifi", Icon::Wifi, "Wi-Fi", 16},
        {"bluetooth", Icon::Bluetooth, "蓝牙", 17},
        {"mute", Icon::Mute, "静音", 13},
        {"focus", Icon::Timer, "专注", 6},
        {"display", Icon::Sun, "显示", 14},
        {"power", Icon::Power, "睡眠", 22},
    };
    const auto makeGlassTile = [&](const Mode& m) {
        auto tile = UiNode::col()->setGrow(1.f)->setPadXY(12.f, 10.f)->setJustify(Justify::SpaceBetween)
            ->setBg(p.subtleTileBg, 14.f)->setBorder(p.subtleBorder, 0.75f)
            ->setHitTag("action:" + std::to_string(m.action));
        tile->add(iconNode(m.icon, 18.f, p.textPrimary, 2.0f));
        tile->add(UiNode::label(m.name, 12.5f, 600, p.textPrimary));
        return tile;
    };
    if (w >= 260.f && h >= 100.f) {
        const int rows = h >= 260.f ? 3 : 2;
        auto root = UiNode::col()->setPad(12.f)->setGap(8.f);
        for (int r = 0; r < rows; ++r) {
            auto row = UiNode::row()->setGrow(1.f)->setGap(8.f);
            row->add(makeGlassTile(modes[r * 2]));
            row->add(makeGlassTile(modes[r * 2 + 1]));
            root->add(row);
        }
        return root;
    }
    const Mode* m = &modes[0];
    for (const auto& cand : modes) if (s.toggleKind == cand.key) m = &cand;
    const std::string tag = "action:" + std::to_string(m->action);
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag(tag);
        root->add(iconNode(m->icon, 22.f, p.textPrimary, 2.0f));
        if (w >= 140.f) root->add(UiNode::label(m->name, 14.f, 600, p.textPrimary));
        return root;
    }
    auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween)->setHitTag(tag);
    root->add(iconNode(m->icon, 26.f, p.textPrimary, 2.0f));
    root->add(UiNode::label(m->name, 15.f, 700, p.textPrimary));
    return root;
}

// ---------------- 10. 杂志日签（桌面原生风格） ----------------

Node buildQuote(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string text = s.quoteText.empty() ? "保持热爱，奔赴山海。" : s.quoteText;
    const std::string author = s.quoteAuthor.empty() ? "今日思语" : s.quoteAuthor;
    if (h < 100.f) {
        return UiNode::row()->setPadXY(16.f, 0.f)->setAlign(Align::Center)->setJustify(Justify::Center)
            ->add(UiNode::label(text, 13.f, 500, p.textPrimary, TextAlign::Center, 2));
    }
    auto root = UiNode::col()->setPadXY(16.f, 15.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    head->add(UiNode::label(weekdayShortZh(s.now.wDayOfWeek) + " · " + std::to_string(s.now.wMonth) + "月" + std::to_string(s.now.wDay) + "日",
                            11.f, 600, p.textSecondary));
    head->add(iconNode(Icon::Quote, 15.f, p.textSecondary, 1.8f));
    root->add(head);
    const float fs = h >= 260.f ? 22.f : (w >= 260.f ? 18.f : 15.f);
    root->add(UiNode::label(text, fs, 600, p.textPrimary, TextAlign::Left, h >= 260.f ? 6 : 3)->setLineHeight(1.36f));
    root->add(UiNode::label(author, 11.5f, 500, p.textSecondary));
    return root;
}

// ---------------- 11. 音乐、专注与 AI 额度（macOS 液态玻璃极简构图） ----------------

Node buildMusic(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.hasMusic ? s.musicTitle : "未在播放";
    const std::string artist = s.hasMusic ? s.musicArtist : "音乐";
    const auto mat = desktop_glass::parseMaterialKind(s.material, s.systemDark);
    const auto macCover = [&](float side, float radius) -> Node {
        if (s.albumArt && s.albumArt->valid()) {
            return albumArt(s, side, radius);
        }
        if (p.macosClearGlass || mat == desktop_glass::WidgetMaterialKind::ColorCard) {
            return UiNode::box()->setSize(side, side)->setShrink(0.f)
                ->setBg(p.dark ? 0x26FFFFFFu : 0x12000000u, radius)
                ->setBorder(p.dark ? 0x34FFFFFFu : 0x1C000000u, 0.75f)
                ->setAlign(Align::Center)->setJustify(Justify::Center)
                ->add(iconNode(Icon::Note, side * 0.40f, p.textPrimary, 2.0f));
        }
        return albumArt(s, side, radius);
    };
    const auto names = [&](float size) {
        auto col = UiNode::col()->setGap(1.f);
        col->add(UiNode::label(title, size, 600, p.textPrimary));
        col->add(UiNode::label(artist, size - 1.5f, 500, p.textSecondary));
        return col;
    };
    if (h < 100.f) {
        if (w < 140.f) return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(macCover(w - 24.f, 12.f));
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(macCover(h - 24.f, 10.f));
        root->add(names(13.5f)->setGrow(1.f));
        if (w >= 260.f) root->add(transportRow(s, p, 18.f, 4.f));
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(20.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::row()->setJustify(Justify::Center)->add(macCover(148.f, 16.f)));
        root->add(names(17.f));
        root->add(playbackBar(s, p));
        root->add(transportRow(s, p, 28.f, 22.f));
        return root;
    }
    if (w >= 260.f) {
        auto root = UiNode::row()->setPad(16.f)->setGap(16.f)->setAlign(Align::Center);
        root->add(macCover(h - 32.f, 14.f));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(h - 32.f)->setJustify(Justify::SpaceBetween);
        side->add(names(15.5f));
        side->add(playbackBar(s, p));
        side->add(transportRow(s, p, 22.f, 14.f));
        root->add(side);
        return root;
    }
    auto root = UiNode::col()->setPad(15.f)->setJustify(Justify::SpaceBetween);
    root->add(macCover(56.f, 12.f));
    root->add(names(13.5f));
    root->add(transportRow(s, p, 20.f, 8.f));
    return root;
}

Node buildFocus(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string clock = s.focusActive && !s.focusClock.empty() ? s.focusClock : fmt2(s.focusMinutes) + ":00";
    const Icon icon = s.focusRunning ? Icon::Pause : Icon::Play;
    const uint32_t btnBg = p.macosClearGlass ? p.pillBg : p.red;
    const uint32_t btnFg = p.macosClearGlass ? p.textPrimary : p.onAccent;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        if (w < 140.f) return root->setJustify(Justify::Center)->add(roundButton(icon, 38.f, btnBg, btnFg, "action:6"));
        root->add(UiNode::label(clock, 28.f, 300, p.textPrimary)->setLineHeight(1.06f));
        root->add(roundButton(icon, 34.f, btnBg, btnFg, "action:6"));
        return root;
    }

    auto ringView = [&](float dia) {
        return UiNode::custom(dia, dia, [=, ringCol = p.macosClearGlass ? p.textPrimary : p.amber](SkCanvas& c, float x, float y, float bw, float bh) {
            const float cx = x + bw * 0.5f;
            const float cy = y + bh * 0.5f;
            const float stroke = std::max(4.5f, dia * 0.056f);
            const float r = std::min(bw, bh) * 0.5f - stroke;
            c.drawCircle(cx, cy, r, strokePaint(p.trackBg, stroke));
            const float frac = island::macos_telemetry::resolveFocusRingFraction(s.focusActive, s.focusProgress);
            if (frac > 0.001f) {
                c.drawArc(SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r), -90.f, 360.f * frac, false, strokePaint(ringCol, stroke));
            }
            drawLabel(c, clock, cx, cy, dia * 0.22f, 500, p.textPrimary, TextAlign::Center);
        })->setShrink(0.f);
    };

    auto actions = [&](float btnH) {
        auto row = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        row->add(roundButton(icon, btnH, btnBg, btnFg, "action:6"));
        row->add(roundButton(Icon::Reset, btnH, p.subtleTileBg, p.textPrimary, "action:25"));
        return row;
    };

    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(20.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(ringView(118.f));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(112.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::col()->setGap(3.f);
        top->add(UiNode::label(s.focusRunning ? "专注中" : "专注计时", 12.f, 600, p.textSecondary));
        top->add(UiNode::label(s.focusActive ? s.focusPhase : (std::to_string(s.focusMinutes) + " 分钟"), 17.f, 600, p.textPrimary));
        side->add(top);
        side->add(actions(34.f));
        root->add(side);
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(22.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(ringView(184.f));
        root->add(UiNode::label(s.focusRunning ? "专注进行中" : "轻点开始专注", 13.f, 500, p.textSecondary, TextAlign::Center));
        root->add(actions(38.f));
        return root;
    }
    auto root = UiNode::col()->setPad(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(ringView(92.f));
    root->add(actions(30.f));
    return root;
}

Node buildAiQuota(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (s.quotas.empty()) {
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label("AI 额度", 13.5f, 700, p.textPrimary));
        root->add(UiNode::label("暂未接入来源", 12.f, 500, p.textMuted));
        return root;
    }
    if (h < 100.f || (w < 260.f && h < 260.f)) {
        const auto& q = s.quotas.front();
        if (h < 100.f) {
            auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
            root->add(UiNode::label(q.name, 13.f, 600, p.textPrimary));
            root->add(UiNode::label(percentText(q.remainingPct), 20.f, 600, p.textPrimary, TextAlign::Right));
            return root;
        }
        auto root = UiNode::col()->setPad(15.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::ring(84.f, 6.f, q.remainingPct / 100.f, p.macosClearGlass ? p.textPrimary : p.blue,
                               p.trackBg, percentText(q.remainingPct), 18.f, p.textPrimary));
        auto names = UiNode::col()->setAlign(Align::Center)->setGap(1.f);
        names->add(UiNode::label(q.name, 13.f, 700, p.textPrimary, TextAlign::Center));
        names->add(UiNode::label(q.detail, 10.8f, 500, p.textSecondary, TextAlign::Center));
        root->add(names);
        return root;
    }
    const size_t cap = h >= 260.f ? 6u : 3u;
    const size_t show = std::min(s.quotas.size(), cap);
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setGap(0.f)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < show; ++i) {
        const auto& q = s.quotas[i];
        auto wrap = UiNode::col()->setGap(5.f);
        auto top = UiNode::row()->setAlign(Align::Center)->setGap(6.f);
        top->add(UiNode::label(q.name, 12.8f, 600, p.textPrimary));
        top->add(UiNode::label(q.detail, 10.8f, 500, p.textSecondary)->setGrow(1.f));
        top->add(UiNode::label(percentText(q.remainingPct), 12.8f, 600, p.textPrimary, TextAlign::Right)->setShrink(0.f));
        wrap->add(top);
        wrap->add(UiNode::progressBar(4.5f, q.remainingPct / 100.f, p.macosClearGlass ? p.textPrimary : p.green, p.trackBg));
        root->add(wrap);
        if (i + 1 < show) root->add(UiNode::divider(p.divider));
    }
    return root;
}

// ==================== 扩展效率、媒体与硬件类（补齐 54/54 全覆盖） ====================

/// 30. 年度进度（macOS 极简大百分比 + 12 细竖胶囊月历条）
Node buildYearProgress(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    int passed = s.now.wDay;
    for (int m = 1; m < s.now.wMonth; ++m) passed += daysInMonth(s.now.wYear, m);
    const int totalDays = ((s.now.wYear % 4 == 0 && s.now.wYear % 100 != 0) || s.now.wYear % 400 == 0) ? 366 : 365;
    passed = std::clamp(passed, 1, totalDays);
    const float pct = static_cast<float>(passed) * 100.f / static_cast<float>(totalDays);
    char pctBuf[16]{};
    std::snprintf(pctBuf, sizeof(pctBuf), "%.1f%%", pct);
    const uint32_t barHi = p.macosClearGlass ? p.textPrimary : p.blue;
    const uint32_t barCur = p.macosClearGlass ? p.textPrimary : p.amber;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(pctBuf, 22.f, 600, p.textPrimary));
        if (w >= 180.f) root->add(slimProgressBar(w - 130.f, 5.f, pct / 100.f, barHi, p.trackBg));
        return root;
    }

    const bool wide = w >= 260.f;
    const bool tall = h >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto topL = UiNode::col()->setGap(1.f);
    topL->add(UiNode::label(std::to_string(s.now.wYear) + " 年度", 12.f, 700, p.textSecondary));
    topL->add(UiNode::label(pctBuf, wide ? 34.f : 28.f, 400, p.textPrimary)->setLineHeight(1.02f));
    head->add(topL);
    if (wide) {
        head->add(UiNode::label(std::to_string(passed) + " / " + std::to_string(totalDays) + " 天",
                                11.5f, 500, p.textSecondary, TextAlign::Right));
    }
    root->add(head);

    const float chartW = w - 32.f;
    const float chartH = tall ? 186.f : 62.f;
    root->add(UiNode::custom(chartW, chartH, [now = s.now, p, wide, barHi, barCur](SkCanvas& c, float x, float y, float cw, float ch) {
        const int cols = wide ? 12 : 6;
        const int rows = wide ? 1 : 2;
        const float slotW = cw / static_cast<float>(cols);
        const float pillW = std::min(10.f, slotW * 0.44f);
        const float labelH = rows == 1 ? 15.f : 0.f;
        const float rowGap = 8.f;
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
                const uint32_t colFill = (m == now.wMonth) ? barCur : withAlpha(barHi, 0.78f);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(px, py + pillH - fh, pillW, fh), pillW * 0.5f, pillW * 0.5f),
                            fillPaint(colFill));
            }
            if (rows == 1) {
                drawLabel(c, std::to_string(m), px + pillW * 0.5f, py + pillH + 9.f, 9.8f,
                          m == now.wMonth ? 700 : 500, m == now.wMonth ? p.textPrimary : p.textMuted, TextAlign::Center);
            }
        }
    })->setShrink(0.f));
    return root;
}

/// 31. 系统运行时长（macOS 极简状态点 + 轻盈大时长 + 24 根细竖健康条）
Node buildUptime(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int totalMins = static_cast<int>(s.uptimeSec / 60ULL);
    const std::string dur = durationZh(totalMins);
    const uint32_t accent = p.macosClearGlass ? p.textPrimary : p.green;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label("系统运行", 12.f, 600, p.textSecondary));
        root->add(UiNode::label(dur, 16.f, 600, p.textPrimary));
        return root;
    }
    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(UiNode::box()->setSize(6.5f, 6.5f)->setBg(accent, 3.5f)->setShrink(0.f));
    hL->add(UiNode::label(s.widgetTitle.empty() ? "系统运行" : s.widgetTitle, 12.5f, 700, p.textPrimary));
    head->add(hL);
    head->add(UiNode::label("在线", 11.f, 500, p.textSecondary));
    root->add(head);

    root->add(UiNode::label(dur, wide ? 32.f : 23.f, 400, p.textPrimary)->setLineHeight(1.06f));

    const float barW = w - 32.f;
    root->add(UiNode::custom(barW, 18.f, [accent, wide](SkCanvas& c, float x, float y, float cw, float ch) {
        const int bars = wide ? 24 : 12;
        const float gap = 3.5f;
        const float bw = (cw - gap * static_cast<float>(bars - 1)) / static_cast<float>(bars);
        for (int i = 0; i < bars; ++i) {
            const float bx = x + static_cast<float>(i) * (bw + gap);
            const float alpha = 0.28f + 0.68f * (static_cast<float>(i + 1) / static_cast<float>(bars));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, y + 2.f, bw, ch - 4.f), 2.f, 2.f),
                        fillPaint(withAlpha(accent, alpha)));
        }
    })->setShrink(0.f));
    root->add(UiNode::label("自上次开机持续运行", 11.f, 500, p.textMuted));
    return root;
}

/// 32 & 33. 纪念日 / 事件倒计时（macOS 极简大数字焦点卡，零多余外框与彩色胶囊）
Node buildDateEventMacOS(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h, bool anniversary) {
    const uint32_t accent = p.macosClearGlass ? p.textPrimary : (anniversary ? 0xFFFF4F79u : p.amber);
    const Icon icon = anniversary ? Icon::HeartFilled : Icon::Lap;
    const std::string tagStr = anniversary ? (s.eventDaysDelta < 0 ? "已相伴" : "纪念日") : "倒计时";
    const std::string title = s.eventTitle.empty() ? (anniversary ? "特别的日子" : "目标节点") : s.eventTitle;
    const int absDays = std::abs(s.eventDaysDelta);
    const std::string numStr = s.hasEventDate ? std::to_string(absDays) : "—";
    const std::string unitStr = !s.hasEventDate ? "待设置" : (anniversary ? (s.eventDaysDelta < 0 ? "天前" : "天后") : "天");

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        left->add(iconNode(icon, 14.f, accent, 1.8f));
        left->add(UiNode::label(title, 13.f, 600, p.textPrimary));
        root->add(left);
        root->add(UiNode::label(numStr + " " + unitStr, 17.f, 600, accent));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        auto tL = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
        tL->add(iconNode(icon, 12.f, accent, 1.8f));
        tL->add(UiNode::label(tagStr, 11.5f, 700, p.textSecondary));
        top->add(tL);
        root->add(top);

        auto mid = UiNode::row()->setGap(4.f)->setAlign(Align::End);
        mid->add(UiNode::label(numStr, absDays >= 1000 ? 34.f : 44.f, 400, p.textPrimary)->setLineHeight(0.94f));
        mid->add(UiNode::label(unitStr, 12.5f, 600, p.textSecondary)->setLineHeight(1.45f));
        root->add(mid);

        auto bot = UiNode::col()->setGap(1.f);
        bot->add(UiNode::label(title, 13.f, 700, p.textPrimary));
        bot->add(UiNode::label(s.hasEventDate ? s.eventDate : "右键设置目标日期", 11.f, 500, p.textMuted));
        root->add(bot);
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(16.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setHeight(h - 32.f)->setJustify(Justify::SpaceBetween);
    auto badge = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    badge->add(iconNode(icon, 13.f, accent, 1.8f));
    badge->add(UiNode::label(tagStr, 12.f, 700, p.textSecondary));
    left->add(badge);
    left->add(UiNode::label(title, 19.f, 700, p.textPrimary, TextAlign::Left, 2)->setLineHeight(1.2f));
    left->add(UiNode::label(s.hasEventDate ? s.eventDate : "右键设置目标日期", 11.5f, 500, p.textMuted));
    root->add(left);

    auto right = UiNode::col()->setWidth(98.f)->setShrink(0.f)->setGap(2.f)->setAlign(Align::End)->setJustify(Justify::Center);
    right->add(UiNode::label(numStr, absDays >= 1000 ? 36.f : 50.f, 400, p.textPrimary, TextAlign::Right)->setLineHeight(0.94f));
    right->add(UiNode::label(unitStr, 12.f, 600, p.textSecondary, TextAlign::Right));
    root->add(right);
    return root;
}

Node buildAnniversary(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDateEventMacOS(s, p, w, h, true);
}

Node buildCountdown(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    return buildDateEventMacOS(s, p, w, h, false);
}

/// 34. 日程倒计时（严格复刻 macOS Calendar Up Next 左侧纯白竖条玻璃日程块）
Node buildSchedule(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.eventTitle.empty() ? "重要日程" : s.eventTitle;
    const std::string leftTxt = s.eventLeftText.empty() ? (s.hasEventDate ? "即将开始" : "待配置") : s.eventLeftText;
    const uint32_t barCol = p.macosClearGlass ? p.textPrimary : p.red;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(7.f)->setAlign(Align::Center);
        l->add(UiNode::box()->setSize(3.f, 22.f)->setBg(barCol, 1.5f)->setShrink(0.f));
        l->add(UiNode::label(title, 13.f, 600, p.textPrimary));
        root->add(l);
        root->add(UiNode::label(leftTxt, 12.5f, 600, p.textSecondary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    head->add(UiNode::label("即将到来", 12.f, 700, p.textSecondary));
    if (s.hasEventDate) {
        head->add(UiNode::label(s.eventDate, 11.f, 500, p.textMuted, TextAlign::Right));
    }
    root->add(head);

    auto block = UiNode::row()->setPadXY(10.f, 9.f)->setGap(9.f)
                     ->setBg(p.subtleTileBg, 9.f)->setBorder(p.subtleBorder, 0.7f)->setAlign(Align::Stretch);
    block->add(UiNode::box()->setWidth(3.f)->setBg(barCol, 1.5f)->setShrink(0.f));
    auto info = UiNode::col()->setGrow(1.f)->setGap(2.f)->setJustify(Justify::Center);
    info->add(UiNode::label(title, wide ? 15.f : 13.5f, 700, p.textPrimary, TextAlign::Left, 2)->setLineHeight(1.22f));
    info->add(UiNode::label(s.hasEventDate ? s.eventDate : "右键设定日程截止时间", 11.f, 500, p.textSecondary));
    block->add(info);
    root->add(block);

    auto foot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::End);
    foot->add(UiNode::label("剩余", 11.5f, 500, p.textMuted));
    foot->add(UiNode::label(leftTxt, wide ? 22.f : 16.f, 600, p.textPrimary, TextAlign::Right));
    root->add(foot);
    return root;
}

/// 35. 效率三环（macOS Fitness / Batteries 纤细同心三环 + 极简无框读数）
Node buildActivityRings(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float fFrac = s.focusTodayMinutes < 0 ? 0.f : static_cast<float>(s.focusTodayMinutes) / static_cast<float>(std::max(1, s.focusGoalMinutes));
    const float wFrac = s.hydrationDrankMl < 0 ? 0.f : static_cast<float>(s.hydrationDrankMl) / static_cast<float>(std::max(250, s.hydrationGoalMl));
    const float tFrac = s.todosTotalCount <= 0 ? 0.f : static_cast<float>(s.todosDoneCount) / static_cast<float>(s.todosTotalCount);

    const uint32_t c0 = p.macosClearGlass ? p.textPrimary : p.red;
    const uint32_t c1 = p.macosClearGlass ? p.textSecondary : p.blue;
    const uint32_t c2 = p.macosClearGlass ? p.textMuted : p.green;

    auto triRings = [&](float side) {
        return UiNode::custom(side, side, [=, track = p.trackBg](SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.5f;
            const float cy = y + dh * 0.5f;
            const float stroke = std::clamp(side * 0.082f, 5.5f, 9.5f);
            const float gap = stroke + 3.2f;
            const float r0 = std::min(dw, dh) * 0.5f - stroke * 0.6f;
            const std::array<std::pair<float, uint32_t>, 3> rings = {{{fFrac, c0}, {wFrac, c1}, {tFrac, c2}}};
            for (int i = 0; i < 3; ++i) {
                const float r = r0 - static_cast<float>(i) * gap;
                if (r <= 4.f) continue;
                const SkRect oval = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
                c.drawArc(oval, -90.f, 360.f, false, strokePaint(p.macosClearGlass ? track : withAlpha(rings[i].second, 0.20f), stroke));
                const float clamped = std::clamp(rings[i].first, 0.f, 1.f);
                if (clamped > 0.01f) {
                    c.drawArc(oval, -90.f, 360.f * clamped, false, strokePaint(rings[i].second, stroke));
                }
            }
        })->setShrink(0.f);
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(triRings(std::min(50.f, h - 14.f)));
        if (w >= 160.f) root->add(UiNode::label("效率三环", 13.5f, 600, p.textPrimary));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setGap(6.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(triRings(98.f));
        auto leg = UiNode::row()->setGap(8.f)->setAlign(Align::Center);
        leg->add(UiNode::label("专注", 10.8f, 600, c0));
        leg->add(UiNode::label("饮水", 10.8f, 600, c1));
        leg->add(UiNode::label("待办", 10.8f, 600, c2));
        root->add(leg);
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(triRings(std::min(116.f, h - 32.f)));
    auto legend = UiNode::col()->setGrow(1.f)->setGap(0.f)->setJustify(Justify::SpaceEvenly)->setHeight(h - 36.f);
    auto rowItem = [&](const char* name, const std::string& val, uint32_t col) {
        auto r = UiNode::row()->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        l->add(UiNode::box()->setSize(6.5f, 6.5f)->setBg(col, 3.5f)->setShrink(0.f));
        l->add(UiNode::label(name, 12.f, 600, p.textSecondary));
        r->add(l);
        r->add(UiNode::label(val, 13.5f, 600, p.textPrimary, TextAlign::Right));
        return r;
    };
    legend->add(rowItem("专注", s.focusTodayMinutes < 0 ? "—" : std::to_string(s.focusTodayMinutes) + " 分", c0));
    legend->add(UiNode::divider(p.divider));
    legend->add(rowItem("饮水", s.hydrationDrankMl < 0 ? "—" : std::to_string(s.hydrationDrankMl) + " ml", c1));
    legend->add(UiNode::divider(p.divider));
    legend->add(rowItem("待办", std::to_string(s.todosDoneCount) + " / " + std::to_string(s.todosTotalCount), c2));
    root->add(legend);
    return root;
}

/// 36. 每日习惯打卡（macOS Reminders 顶部大计数 + 极简 7 日圆圈印章）
Node buildHabitTracker(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int goal = std::max(1, s.habitGoal);
    const int count = std::max(0, s.habitCount);
    const bool doneToday = count >= goal;
    const std::string title = s.habitTitle.empty() ? "每日习惯" : s.habitTitle;
    const uint32_t activeCol = p.macosClearGlass ? p.textPrimary : p.green;
    const uint32_t checkInk = p.macosClearGlass ? p.onAccent : p.onAccent;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label(title, 13.f, 700, p.textPrimary));
        root->add(UiNode::label(std::to_string(count) + " / " + std::to_string(goal), 16.f, 600, p.textPrimary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
    auto hL = UiNode::col()->setGap(2.f);
    hL->add(UiNode::label(title, 13.5f, 700, p.textPrimary));
    hL->add(UiNode::label(doneToday ? "今日已达标" : ("目标 " + std::to_string(goal) + " 次"), 11.f, 500, p.textSecondary));
    head->add(hL);
    head->add(UiNode::label(std::to_string(count), wide ? 30.f : 26.f, 600, p.textPrimary, TextAlign::Right)->setLineHeight(0.95f));
    root->add(head);

    const float stripW = w - 32.f;
    const float stripH = wide ? 52.f : 36.f;
    root->add(UiNode::custom(stripW, stripH, [now = s.now, p, doneToday, wide, activeCol, checkInk](SkCanvas& c, float x, float y, float cw, float ch) {
        (void)ch;
        static constexpr const char* kWk[7] = {"一", "二", "三", "四", "五", "六", "日"};
        const int todayIdx = (static_cast<int>(now.wDayOfWeek) + 6) % 7;
        const float slotW = cw / 7.f;
        const float r = wide ? 13.5f : 7.5f;
        const float cy = y + r + 2.f;
        for (int i = 0; i < 7; ++i) {
            const float cx = x + slotW * (static_cast<float>(i) + 0.5f);
            const bool isToday = (i == todayIdx);
            const bool checked = isToday && doneToday;
            if (checked) {
                c.drawCircle(cx, cy, r, fillPaint(activeCol));
                glyphs::drawIcon(c, Icon::Check, cx, cy, r * 1.1f, checkInk, 2.0f);
            } else {
                c.drawCircle(cx, cy, r, fillPaint(p.trackBg));
                if (isToday) c.drawCircle(cx, cy, r, strokePaint(activeCol, 1.6f));
            }
            drawLabel(c, kWk[i], cx, cy + r + (wide ? 11.f : 9.f), wide ? 10.5f : 9.2f,
                      isToday ? 700 : 500, isToday ? p.textPrimary : p.textMuted, TextAlign::Center);
        }
    })->setShrink(0.f));
    return root;
}

/// 37. 饮水打卡 / 饮水记录（macOS 极简清透水滴环 + 单色玻璃 `+250 ml` 按钮，完整保留 action:3）
Node buildWaterGoal(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int goal = std::max(250, s.hydrationGoalMl);
    const int drank = std::max(0, s.hydrationDrankMl);
    const float frac = std::clamp(static_cast<float>(drank) / static_cast<float>(goal), 0.f, 1.f);
    const auto mat = desktop_glass::parseMaterialKind(s.material, s.systemDark);
    const bool monoAccent = p.macosClearGlass || (mat == desktop_glass::WidgetMaterialKind::ColorCard && p.dark);
    const uint32_t accent = monoAccent ? p.textPrimary : 0xFF2AA8FFu;
    const uint32_t btnBg = monoAccent ? p.pillBg : 0xFF2AA8FFu;
    const uint32_t btnFg = monoAccent ? p.textPrimary : p.onAccent;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        l->add(iconNode(Icon::Drop, 16.f, accent, 1.9f));
        l->add(UiNode::label(std::to_string(drank) + " ml", 16.f, 600, p.textPrimary));
        root->add(l);
        root->add(roundButton(Icon::Plus, 30.f, btnBg, btnFg, "action:3"));
        return root;
    }

    if (w < 260.f) {
        auto root = UiNode::col()->setPadXY(15.f, 14.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        auto l = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
        l->add(iconNode(Icon::Drop, 13.f, accent, 1.9f));
        l->add(UiNode::label("饮水", 12.5f, 700, p.textPrimary));
        top->add(l);
        top->add(roundButton(Icon::Plus, 26.f, btnBg, btnFg, "action:3"));
        root->add(top);

        auto mid = UiNode::row()->setGap(3.f)->setAlign(Align::End);
        mid->add(UiNode::label(std::to_string(drank), 32.f, 400, p.textPrimary)->setLineHeight(0.96f));
        mid->add(UiNode::label("ml", 12.f, 500, p.textSecondary)->setLineHeight(1.38f));
        root->add(mid);

        auto bot = UiNode::col()->setGap(5.f);
        bot->add(slimProgressBar(w - 30.f, 5.f, frac, accent, p.trackBg));
        bot->add(UiNode::label("目标 " + std::to_string(goal) + " ml", 11.f, 500, p.textMuted));
        root->add(bot);
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setHeight(h - 32.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    head->add(iconNode(Icon::Drop, 14.f, accent, 1.9f));
    head->add(UiNode::label("今日饮水", 13.f, 700, p.textPrimary));
    left->add(head);

    auto num = UiNode::row()->setGap(5.f)->setAlign(Align::End);
    num->add(UiNode::label(std::to_string(drank), 36.f, 400, p.textPrimary)->setLineHeight(0.94f));
    num->add(UiNode::label("/ " + std::to_string(goal) + " ml", 12.f, 500, p.textSecondary)->setLineHeight(1.38f));
    left->add(num);

    auto addBtn = UiNode::row()->setPadXY(12.f, 6.f)->setGap(5.f)
                      ->setBg(p.subtleTileBg, 99.f)->setBorder(p.subtleBorder, 0.7f)
                      ->setAlign(Align::Center)->setJustify(Justify::Center)->setHitTag("action:3");
    addBtn->add(iconNode(Icon::Plus, 11.5f, accent, 2.1f));
    addBtn->add(UiNode::label("250 ml", 11.5f, 600, p.textPrimary));
    auto btnWrap = UiNode::row();
    btnWrap->add(addBtn);
    left->add(btnWrap);
    root->add(left);

    const std::string pctStr = std::to_string(static_cast<int>(std::lround(frac * 100.f))) + "%";
    root->add(UiNode::ring(std::min(106.f, h - 36.f), 6.5f, frac, accent, p.trackBg, pctStr, 20.f, p.textPrimary));
    return root;
}

/// 38. 剪贴板速览（macOS Notes 顶栏玻璃条风格，完整保留 action:21）
Node buildClipboard(const WidgetSnapshot& s, const WidgetPalette& p, float /*w*/, float h) {
    const std::string ctype = s.clipboardKind.empty() ? "文本" : s.clipboardKind;
    const bool hasContent = (ctype != "空");
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setHitTag("action:21");
        root->add(iconNode(Icon::Clipboard, 16.f, p.textPrimary, 1.8f));
        root->add(UiNode::label("剪贴板 · " + ctype, 13.f, 600, p.textPrimary));
        return root;
    }

    auto root = UiNode::col()->setPad(0.f)->setGap(0.f)->setHitTag("action:21");
    auto header = UiNode::row()->setPadXY(16.f, 11.f)->setJustify(Justify::SpaceBetween)->setAlign(Align::Center)
                      ->setBg(p.macosClearGlass ? p.subtleTileBg : withAlpha(p.blue, 0.14f), 0.f);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Clipboard, 13.f, p.textPrimary, 1.8f));
    hL->add(UiNode::label("剪贴板", 13.f, 700, p.textPrimary));
    header->add(hL);
    header->add(UiNode::label("Win+V", 11.f, 500, p.textSecondary));
    root->add(header);
    root->add(UiNode::divider(p.divider));

    auto body = UiNode::col()->setPadXY(16.f, 12.f)->setGrow(1.f)->setJustify(Justify::SpaceBetween);
    auto mainInfo = UiNode::col()->setGap(4.f);
    mainInfo->add(UiNode::label(hasContent ? ("已就绪 · " + ctype) : "剪贴板为空", 15.f, 600, p.textPrimary));
    mainInfo->add(UiNode::label(hasContent ? "点击打开剪贴板历史" : "复制文本或截图后自动同步", 11.5f, 500, p.textSecondary));
    body->add(mainInfo);
    body->add(UiNode::label("实时监听中", 10.8f, 500, p.textMuted));
    root->add(body);
    return root;
}

/// 39. 黑胶唱片（macOS Music 清透烟灰唱盘 + 无框纯白播控，完整保留 action:18/19/20）
Node buildVinylRecord(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.hasMusic ? s.musicTitle : "未在播放";
    const std::string artist = s.hasMusic ? s.musicArtist : "音乐";
    const bool clearGlass = p.macosClearGlass;

    auto macDisc = [&](float side) {
        return UiNode::custom(side, side, [img = makeSkImage(s.albumArt), playing = s.musicPlaying,
                                           turn = static_cast<float>(std::fmod(s.musicPosition, 60.0) * 24.0), clearGlass]
            (SkCanvas& c, float x, float y, float dw, float dh) {
            const float cx = x + dw * 0.46f, cy = y + dh * 0.52f, r = std::min(dw, dh) * 0.44f;
            // 液态玻璃采用清透烟灰唱片盘面，避免大块黑斑破坏玻璃透感
            const uint32_t discBody = clearGlass ? 0x9C161A22u : 0xFF16181Du;
            c.drawCircle(cx, cy, r, fillPaint(discBody));
            c.drawCircle(cx, cy, r - 0.5f, strokePaint(0x48FFFFFFu, 1.f));
            for (float f = 0.90f; f > 0.48f; f -= 0.07f) {
                c.drawCircle(cx, cy, r * f, strokePaint(0x22FFFFFFu, 0.65f));
            }
            const float label = r * 0.40f;
            c.save();
            c.rotate(turn, cx, cy);
            c.clipPath(SkPath::Circle(cx, cy, label), true);
            if (img) {
                drawImageCover(c, img, SkRect::MakeLTRB(cx - label, cy - label, cx + label, cy + label));
            } else {
                c.drawCircle(cx, cy, label, fillPaint(clearGlass ? 0xC8FFFFFFu : 0xFFFA3B52u));
            }
            c.restore();
            c.drawCircle(cx, cy, label, strokePaint(0x40FFFFFFu, 0.9f));
            c.drawCircle(cx, cy, r * 0.06f, fillPaint(clearGlass ? 0xFF283546u : 0xFFF3F4F6u));

            // 纤细纯白银色唱臂
            const float px = x + dw * 0.86f, py = y + dh * 0.18f;
            c.drawCircle(px, py, r * 0.11f, fillPaint(0x44FFFFFFu));
            c.drawCircle(px, py, r * 0.11f, strokePaint(0x90FFFFFFu, 1.f));
            const float bendX = playing ? (x + dw * 0.79f) : (x + dw * 0.88f);
            const float bendY = playing ? (y + dh * 0.55f) : (y + dh * 0.53f);
            const float tipX = playing ? (cx + r * 0.50f) : (x + dw * 0.82f);
            const float tipY = playing ? (cy + r * 0.34f) : (y + dh * 0.71f);
            SkPathBuilder arm;
            arm.moveTo(px, py);
            arm.lineTo(bendX, bendY);
            arm.lineTo(tipX, tipY);
            c.drawPath(arm.detach(), strokePaint(0xE8FFFFFFu, std::max(1.5f, r * 0.036f)));
            c.drawCircle(tipX, tipY, std::max(2.f, r * 0.048f), fillPaint(0xFAFFFFFFu));
        })->setShrink(0.f)->setHitTag("action:19");
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(10.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(macDisc(h - 14.f));
        if (w >= 140.f) root->add(UiNode::label(title, 13.5f, 600, p.textPrimary)->setGrow(1.f));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPad(16.f)->setGap(16.f)->setAlign(Align::Center);
        root->add(macDisc(h - 32.f));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(h - 32.f)->setJustify(Justify::SpaceBetween);
        auto txt = UiNode::col()->setGap(1.f);
        txt->add(UiNode::label(title, 15.5f, 600, p.textPrimary));
        txt->add(UiNode::label(artist, 13.5f, 500, p.textSecondary));
        side->add(txt);
        side->add(playbackBar(s, p));
        side->add(transportRow(s, p, 22.f, 14.f));
        root->add(side);
        return root;
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPad(20.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(macDisc(182.f));
        auto txt = UiNode::col()->setAlign(Align::Center)->setGap(2.f);
        txt->add(UiNode::label(title, 16.5f, 600, p.textPrimary, TextAlign::Center));
        txt->add(UiNode::label(artist, 13.f, 500, p.textSecondary, TextAlign::Center));
        root->add(txt);
        root->add(transportRow(s, p, 24.f, 18.f));
        return root;
    }
    return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(macDisc(132.f));
}

/// 40. 月相（macOS Weather Astronomy 极简月盘 + 参数列表，无多余星尘与胶囊）
Node buildMoonPhase(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto moon = desktop_astro::computeMoonPhase(s.now.wYear, s.now.wMonth, s.now.wDay, s.now.wHour, s.now.wMinute);
    const auto phase = static_cast<float>(moon.phaseFraction);
    const auto illum = static_cast<float>(std::clamp(moon.illumination, 0.0, 1.0));
    const std::string name = wideToUtf8(moon.name);
    const std::string lit = percentText(illum * 100.f);
    const auto lunar = desktop_astro::solarToLunar(s.now.wYear, s.now.wMonth, s.now.wDay);
    const std::string lunarDay = wideToUtf8(lunar.monthName + lunar.dayName);
    const int daysToFull = static_cast<int>(std::lround(moon.daysToFullMoon));

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::Center);
        root->add(moonDisc(h - 16.f, phase, false));
        if (w >= 140.f) root->add(UiNode::label(name, 14.5f, 600, p.textPrimary));
        return root;
    }
    if (w >= 260.f && h < 260.f) {
        auto root = UiNode::row()->setPadXY(18.f, 15.f)->setGap(18.f)->setAlign(Align::Center);
        root->add(moonDisc(116.f, phase, false));
        auto side = UiNode::col()->setGrow(1.f)->setHeight(114.f)->setJustify(Justify::SpaceBetween);
        side->add(UiNode::label(name, 18.f, 700, p.textPrimary));
        auto rowParam = [&](const char* k, const std::string& v) {
            auto r = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
            r->add(UiNode::label(k, 11.5f, 500, p.textSecondary));
            r->add(UiNode::label(v, 12.f, 600, p.textPrimary, TextAlign::Right));
            return r;
        };
        auto list = UiNode::col()->setGap(5.f);
        list->add(rowParam("照明度", lit));
        list->add(UiNode::divider(p.divider));
        list->add(rowParam("农历", lunarDay));
        list->add(UiNode::divider(p.divider));
        list->add(rowParam("下次满月", daysToFull == 0 ? "今夜" : std::to_string(daysToFull) + " 天后"));
        side->add(list);
        root->add(side);
        return root;
    }
    const bool large = h >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, large ? 20.f : 14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(moonDisc(large ? 196.f : 98.f, phase, false));
    auto txt = UiNode::col()->setAlign(Align::Center)->setGap(1.f);
    txt->add(UiNode::label(name, large ? 19.f : 14.f, 700, p.textPrimary, TextAlign::Center));
    txt->add(UiNode::label("照明度 " + lit + " · " + lunarDay, large ? 12.5f : 10.8f, 500, p.textSecondary, TextAlign::Center));
    root->add(txt);
    return root;
}

/// 41. 桌面相框（macOS Photos Featured 风格：全出血照片 + 底部柔和暗渐层 + 左下单行优雅标题）
Node buildPhotoFrame(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto img = makeSkImage(s.photoImage);
    if (!img) {
        if (h < 100.f) {
            return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Photo, 22.f, p.textSecondary));
        }
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        top->add(iconNode(Icon::Photo, 15.f, p.textPrimary, 1.8f));
        top->add(UiNode::label("照片", 13.5f, 700, p.textPrimary));
        root->add(top);
        root->add(UiNode::label("右键选择本地照片文件夹", 11.5f, 500, p.textSecondary));
        return root;
    }
    const bool caption = !s.photoCaption.empty() && h >= 100.f;
    auto root = UiNode::custom(w, h, [img, caption](SkCanvas& c, float x, float y, float bw, float bh) {
        drawImageCover(c, img, SkRect::MakeXYWH(x, y, bw, bh));
        if (!caption) return;
        SkColor4f colors[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0x96000000u)};
        SkPoint pts[2] = {{x, y + bh * 0.56f}, {x, y + bh}};
        SkPaint paint;
        paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
        c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.56f, bw, bh * 0.44f), paint);
    });
    root->setJustify(Justify::End)->setPad(16.f);
    if (caption) root->add(UiNode::label(s.photoCaption, 14.5f, 600, 0xFAFFFFFFu));
    return root;
}

/// 42. 时光记忆相册（macOS Photos Memories 沉浸式玻璃相片卡，告别厚重歪斜白相纸）
Node buildPolaroidMemories(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string caption = s.photoCaption.empty()
        ? (s.widgetTitle.empty() ? "精选回忆" : s.widgetTitle)
        : s.photoCaption;
    char dateBuf[32];
    std::snprintf(dateBuf, sizeof(dateBuf), "%04u年%u月%u日",
                  static_cast<unsigned>(s.now.wYear ? s.now.wYear : 2026),
                  static_cast<unsigned>(s.now.wMonth ? s.now.wMonth : 1),
                  static_cast<unsigned>(s.now.wDay ? s.now.wDay : 1));
    const std::string dateStr(dateBuf);
    auto img = makeSkImage(s.photoImage);
    const auto tier = island::macos_layout::classifyMacosWidgetTier(w, h);
    if (tier != island::macos_layout::MacosWidgetTier::Standard) {
        const auto cb = island::macos_layout::computeCompactHeightBudget(w, h);
        if (img) {
            auto root = UiNode::custom(w, h, [img](SkCanvas& c, float x, float y, float bw, float bh) {
                drawImageCover(c, img, SkRect::MakeXYWH(x, y, bw, bh));
                SkColor4f colors[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0x9A000000u)};
                SkPoint pts[2] = {{x, y + bh * 0.45f}, {x, y + bh}};
                SkPaint paint;
                paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
                c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.45f, bw, bh * 0.55f), paint);
            });
            root->setJustify(Justify::End)->setPadXY(cb.padX, cb.padY);
            root->add(UiNode::label(caption, tier == island::macos_layout::MacosWidgetTier::CompactSquare ? 11.f : 13.f, 700, 0xFAFFFFFFu));
            return root;
        }
        if (tier == island::macos_layout::MacosWidgetTier::CompactSquare) {
            auto root = UiNode::col()->setPadXY(cb.padX, cb.padY)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(4.f);
            root->add(iconNode(Icon::Photo, 18.f, p.textPrimary, 1.8f));
            root->add(UiNode::label("回忆", 11.f, 700, p.textPrimary, TextAlign::Center));
            return root;
        }
        auto root = UiNode::row()->setPadXY(cb.padX, cb.padY)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(7.f)->setAlign(Align::Center)->setGrow(1.f);
        left->add(iconNode(Icon::Photo, 16.f, p.textPrimary, 1.8f));
        left->add(UiNode::label(caption, 13.f, 700, p.textPrimary)->setGrow(1.f)->setShrink(1.f));
        root->add(left);
        if (cb.showSecondaryLine) {
            root->add(UiNode::label(dateStr, 10.5f, 500, p.textMuted, TextAlign::Right)->setShrink(0.f));
        }
        return root;
    }

    if (img) {
        auto root = UiNode::custom(w, h, [img](SkCanvas& c, float x, float y, float bw, float bh) {
            drawImageCover(c, img, SkRect::MakeXYWH(x, y, bw, bh));
            SkColor4f colors[2] = {SkColor4f::FromColor(0x00000000u), SkColor4f::FromColor(0xA4000000u)};
            SkPoint pts[2] = {{x, y + bh * 0.48f}, {x, y + bh}};
            SkPaint paint;
            paint.setShader(SkShaders::LinearGradient(pts, {{colors, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(x, y + bh * 0.48f, bw, bh * 0.52f), paint);
        });
        root->setJustify(Justify::End)->setPad(16.f)->setGap(2.f);
        root->add(UiNode::label(dateStr, 11.f, 600, 0xCCFFFFFFu));
        root->add(UiNode::label(caption, w >= 260.f ? 18.f : 15.f, 700, 0xFAFFFFFFu));
        return root;
    }

    auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Photo, 14.f, p.textPrimary, 1.8f));
    hL->add(UiNode::label("回忆", 13.f, 700, p.textPrimary));
    head->add(hL);
    head->add(UiNode::label(dateStr, 10.8f, 500, p.textMuted));
    root->add(head);

    auto center = UiNode::col()->setGap(3.f);
    center->add(UiNode::label(caption, w >= 260.f ? 17.f : 14.5f, 600, p.textPrimary));
    center->add(UiNode::label("拖入图片或右键选择回忆相册", 11.5f, 500, p.textSecondary));
    root->add(center);
    return root;
}

/// 43. 白噪音氛围（macOS Voice Memos 极简纯白声波纹 + 玻璃播放钮，完整保留 action:18）
Node buildWhiteNoise(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const bool playing = s.whiteNoisePlaying;
    const std::string title = s.whiteNoiseTitle.empty() ? "白噪音" : s.whiteNoiseTitle;
    const uint32_t barCol = p.macosClearGlass ? p.textPrimary : p.blue;
    const uint32_t btnBg = p.macosClearGlass ? p.pillBg : (playing ? p.blue : p.pillBg);
    const uint32_t btnFg = p.macosClearGlass ? p.textPrimary : (playing ? p.onAccent : p.textPrimary);

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        l->add(iconNode(Icon::Waveform, 16.f, p.textPrimary, 1.8f));
        l->add(UiNode::label(title, 13.f, 600, p.textPrimary));
        root->add(l);
        root->add(roundButton(playing ? Icon::Pause : Icon::Play, 30.f, btnBg, btnFg, "action:18"));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto l = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    l->add(iconNode(Icon::Waveform, 14.f, p.textPrimary, 1.8f));
    l->add(UiNode::label(title, 13.5f, 700, p.textPrimary));
    head->add(l);
    head->add(UiNode::label(playing ? "播放中" : "已暂停", 11.f, 500, p.textSecondary));
    root->add(head);

    auto mid = UiNode::row()->setGap(14.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    const float eqW = wide ? (w - 92.f) : (w - 32.f);
    mid->add(UiNode::custom(eqW, 46.f, [playing, p, wide, barCol](SkCanvas& c, float x, float y, float cw, float ch) {
        static constexpr float kAmp[14] = {0.24f, 0.52f, 0.36f, 0.84f, 0.62f, 0.96f, 0.70f, 0.88f, 0.48f, 0.74f, 0.40f, 0.62f, 0.32f, 0.22f};
        const int n = wide ? 14 : 8;
        const float gap = 5.f;
        const float bw = std::min(5.f, (cw - gap * static_cast<float>(n - 1)) / static_cast<float>(n));
        const float totalW = bw * static_cast<float>(n) + gap * static_cast<float>(n - 1);
        const float ox = x + (cw - totalW) * 0.5f;
        const float midY = y + ch * 0.5f;
        for (int i = 0; i < n; ++i) {
            const float bh = (playing ? kAmp[i] : 0.22f) * ch;
            const float bx = ox + static_cast<float>(i) * (bw + gap);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, midY - bh * 0.5f, bw, bh), bw * 0.5f, bw * 0.5f),
                        fillPaint(playing ? barCol : p.trackBg));
        }
    })->setShrink(0.f));
    if (wide) {
        mid->add(roundButton(playing ? Icon::Pause : Icon::Play, 40.f, btnBg, btnFg, "action:18"));
    }
    root->add(mid);

    auto bot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    bot->add(UiNode::label(playing ? "自然环境白噪音" : "轻点开始播放", 11.f, 500, p.textMuted));
    if (!wide) {
        bot->add(roundButton(playing ? Icon::Pause : Icon::Play, 26.f, btnBg, btnFg, "action:18"));
    }
    root->add(bot);
    return root;
}

/// 44. 存储空间（macOS Batteries Large 风格：左简洁磁盘环 + 右极简分区列表与细条）
Node buildStorage(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (s.storageDisks.empty()) {
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label("存储空间", 13.5f, 700, p.textPrimary));
        root->add(UiNode::label("正在读取磁盘信息", 11.5f, 500, p.textMuted));
        return root;
    }
    const auto& mainDisk = s.storageDisks[0];
    const float freeGb = std::max(0.f, mainDisk.totalGb - mainDisk.usedGb);
    const uint32_t barCol = p.macosClearGlass ? p.textPrimary : (mainDisk.usedPct >= 85.f ? p.red : p.blue);
    char freeBuf[32]{};
    std::snprintf(freeBuf, sizeof(freeBuf), "%.0f GB 可用", freeGb);

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label("磁盘 " + mainDisk.drive, 13.5f, 600, p.textPrimary));
        root->add(UiNode::label(freeBuf, 12.5f, 500, p.textSecondary));
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(14.f)->setGap(4.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(ringNode(78.f, 6.f, mainDisk.usedPct / 100.f, barCol, p.trackBg, Icon::Disk, p.textPrimary));
        auto txt = UiNode::col()->setAlign(Align::Center)->setGap(1.f);
        txt->add(UiNode::label("磁盘 " + mainDisk.drive, 13.f, 700, p.textPrimary, TextAlign::Center));
        txt->add(UiNode::label(freeBuf, 11.f, 500, p.textSecondary, TextAlign::Center));
        root->add(txt);
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 16.f)->setGap(18.f)->setAlign(Align::Center);
    root->add(ringNode(92.f, 6.5f, mainDisk.usedPct / 100.f, barCol, p.trackBg, Icon::Disk, p.textPrimary));
    auto list = UiNode::col()->setGrow(1.f)->setGap(0.f)->setJustify(Justify::SpaceEvenly)->setHeight(h - 36.f);
    const size_t n = std::min<size_t>(h >= 260.f ? 3u : 2u, s.storageDisks.size());
    for (size_t i = 0; i < n; ++i) {
        const auto& dk = s.storageDisks[i];
        const uint32_t dc = p.macosClearGlass ? p.textPrimary : (dk.usedPct >= 85.f ? p.red : p.blue);
        char cap[48]{};
        std::snprintf(cap, sizeof(cap), "%.0f / %.0f GB", dk.usedGb, dk.totalGb);
        auto item = UiNode::col()->setGap(4.f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        top->add(UiNode::label("磁盘 " + dk.drive, 12.5f, 700, p.textPrimary));
        top->add(UiNode::label(cap, 11.f, 500, p.textSecondary, TextAlign::Right));
        item->add(top);
        item->add(slimProgressBar(w - 150.f, 4.5f, dk.usedPct / 100.f, dc, p.trackBg));
        list->add(item);
        if (i + 1 < n) list->add(UiNode::divider(p.divider));
    }
    root->add(list);
    return root;
}

/// 45. 性能探针 Pro（严格复刻 macOS Stocks Watchlist 紧凑四行指标 + 迷你纯白趋势线）
Node buildSystemPro(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (h < 100.f || w < 260.f) {
        return buildSystem(s, p, w, h);
    }
    struct RowMetric {
        const char* name;
        std::string sub;
        float val;
        const std::vector<float>* hist;
    };
    const std::string cpuSub = s.cpuTempC >= 0.f ? (std::to_string(static_cast<int>(std::lround(s.cpuTempC))) + "°C") : "处理器";
    const std::string gpuSub = s.gpuTempC >= 0.f ? (std::to_string(static_cast<int>(std::lround(s.gpuTempC))) + "°C") : "图形核心";
    const RowMetric rows[4] = {
        {"CPU", cpuSub, s.cpuPct, &s.cpuHistory},
        {"内存", "系统内存", s.memPct, &s.memHistory},
        {"GPU", gpuSub, s.gpuPct, &s.gpuHistory},
        {"磁盘", "存储活动", s.diskPct, &s.diskHistory},
    };
    const size_t show = h >= 260.f ? 4u : 3u;
    const uint32_t lineCol = p.macosClearGlass ? p.textPrimary : p.blue;

    auto root = UiNode::col()->setPadXY(16.f, 12.f)->setGap(0.f)->setJustify(Justify::SpaceEvenly);
    for (size_t i = 0; i < show; ++i) {
        const auto& m = rows[i];
        auto r = UiNode::row()->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::col()->setWidth(74.f)->setShrink(0.f)->setGap(1.f);
        left->add(UiNode::label(m.name, 13.f, 700, p.textPrimary));
        left->add(UiNode::label(m.sub, 10.5f, 500, p.textMuted));
        r->add(left);

        const float sparkW = std::max(60.f, w - 180.f);
        const auto series = island::macos_telemetry::normalizePercentHistory(*m.hist);
        r->add(UiNode::custom(sparkW, 24.f, [series, lineCol, divCol = p.divider]
            (SkCanvas& c, float x, float y, float cw, float ch) {
            c.drawLine(x, y + ch * 0.5f, x + cw, y + ch * 0.5f, strokePaint(divCol, 0.6f));
            if (!series.hasCurve) return;
            SkPathBuilder pb;
            const size_t n = series.points.size();
            for (size_t k = 0; k < n; ++k) {
                const float t = static_cast<float>(k) / static_cast<float>(n - 1u);
                const float px = x + cw * t;
                const float py = y + ch - 3.f - series.points[k] * (ch - 6.f);
                if (k == 0) pb.moveTo(px, py); else pb.lineTo(px, py);
            }
            c.drawPath(pb.detach(), strokePaint(lineCol, 1.5f));
        })->setGrow(1.f));

        r->add(UiNode::label(percentText(m.val), 15.f, 600, p.textPrimary, TextAlign::Right)->setWidth(52.f)->setShrink(0.f));
        root->add(r);
        if (i + 1 < show) root->add(UiNode::divider(p.divider));
    }
    return root;
}

/// 46. 硬件温度（macOS Stocks 单指标真实采样曲线 + 轻盈大温度读数，无真实历史时不虚构波纹）
Node buildCpuTemp(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const float temp = s.cpuTempC;
    const bool valid = (temp >= 0.f);
    const uint32_t accent = p.macosClearGlass ? p.textPrimary : (!valid ? p.textMuted : (temp < 60.f ? p.green : (temp < 80.f ? p.amber : p.red)));
    const char* badge = !valid ? "等待读数" : (temp < 60.f ? "凉爽" : (temp < 80.f ? "温热" : "偏高"));
    const std::string tStr = valid ? std::to_string(static_cast<int>(std::lround(temp))) + "°" : "—";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(UiNode::label("核心温度", 12.5f, 600, p.textSecondary));
        root->add(UiNode::label(valid ? (tStr + "C") : "—", 18.f, 600, p.textPrimary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Thermometer, 13.f, accent, 1.9f));
    hL->add(UiNode::label(wide ? "处理器温度" : "核心温度", 12.5f, 700, p.textPrimary));
    head->add(hL);
    head->add(UiNode::label(badge, 11.f, 600, p.textSecondary, TextAlign::Right));
    root->add(head);

    const float chartW = w - 32.f;
    const float chartH = h >= 260.f ? 120.f : 42.f;
    const auto tempSeries = valid ? island::macos_telemetry::normalizeTemperatureHistory(s.cpuTempHistory)
                                  : island::macos_telemetry::NormalizedSeries{};
    root->add(UiNode::custom(chartW, chartH, [tempSeries, valid, accent, divCol = p.divider, muted = p.textMuted](SkCanvas& c, float x, float y, float cw, float ch) {
        c.drawLine(x, y + ch * 0.52f, x + cw, y + ch * 0.52f, strokePaint(divCol, 0.6f));
        if (!tempSeries.hasCurve) {
            drawLabel(c, valid ? "采样中" : "无传感器读数", x + cw * 0.5f, y + ch * 0.52f, 10.5f, 500, muted, TextAlign::Center);
            return;
        }
        SkPathBuilder linePb, areaPb;
        const size_t n = tempSeries.points.size();
        float lastX = x;
        for (size_t i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n - 1u);
            const float px = x + cw * t;
            const float py = y + ch - 3.f - tempSeries.points[i] * (ch - 8.f);
            if (i == 0) {
                linePb.moveTo(px, py);
                areaPb.moveTo(px, y + ch);
                areaPb.lineTo(px, py);
            } else {
                linePb.lineTo(px, py);
                areaPb.lineTo(px, py);
            }
            lastX = px;
        }
        areaPb.lineTo(lastX, y + ch);
        areaPb.close();
        SkColor4f cols[2] = {SkColor4f::FromColor(withAlpha(accent, 0.22f)), SkColor4f::FromColor(withAlpha(accent, 0.0f))};
        SkPoint pts[2] = {{x, y}, {x, y + ch}};
        SkPaint ap;
        ap.setAntiAlias(true);
        ap.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        c.drawPath(areaPb.detach(), ap);
        c.drawPath(linePb.detach(), strokePaint(accent, 1.8f));
    })->setShrink(0.f));

    auto foot = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::End);
    foot->add(UiNode::label(valid ? (tStr + "C") : "—", wide ? 36.f : 32.f, 400, p.textPrimary)->setLineHeight(0.96f));
    if (s.gpuTempC >= 0.f) {
        foot->add(UiNode::label("GPU " + std::to_string(static_cast<int>(std::lround(s.gpuTempC))) + "°C", 11.5f, 500, p.textSecondary, TextAlign::Right));
    }
    root->add(foot);
    return root;
}

/// 47. 磁盘读写（macOS 极简双行速率指标 + 纤细进度条）
Node buildDiskSpeed(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto fracOf = [](float kib) -> float {
        return kib < 0.f ? 0.f : std::clamp(kib / (1024.f * 120.f), 0.06f, 1.f);
    };
    const uint32_t readCol = p.macosClearGlass ? p.textPrimary : p.blue;
    const uint32_t writeCol = p.macosClearGlass ? withAlpha(p.textPrimary, 0.72f) : p.amber;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(12.f)->setAlign(Align::Center)->setJustify(Justify::SpaceEvenly);
        root->add(UiNode::label("读 " + rateText(s.diskReadKbps), 13.f, 600, p.textPrimary));
        if (w >= 220.f) root->add(UiNode::label("写 " + rateText(s.diskWriteKbps), 13.f, 600, p.textSecondary));
        return root;
    }

    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    head->add(iconNode(Icon::Disk, 13.5f, p.textPrimary, 1.8f));
    head->add(UiNode::label("磁盘读写", 13.f, 700, p.textPrimary));
    root->add(head);

    auto makeRow = [&](const char* label, float kib, uint32_t col) {
        auto colNode = UiNode::col()->setGap(5.f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::End);
        top->add(UiNode::label(label, 11.5f, 600, p.textSecondary));
        top->add(UiNode::label(rateText(kib), w >= 260.f ? 18.f : 15.f, 600, p.textPrimary, TextAlign::Right));
        colNode->add(top);
        colNode->add(slimProgressBar(w - 32.f, 4.5f, fracOf(kib), col, p.trackBg));
        return colNode;
    };
    root->add(makeRow("读取", s.diskReadKbps, readCol));
    root->add(UiNode::divider(p.divider));
    root->add(makeRow("写入", s.diskWriteKbps, writeCol));
    return root;
}

/// 48. 网络延迟监测（macOS 极简大毫秒读数 + 细竖信号条）
Node buildNetQuality(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const bool live = (s.netPingMs >= 0.f);
    const float ping = live ? s.netPingMs : 0.f;
    const uint32_t col = p.macosClearGlass ? p.textPrimary : (!live ? p.textMuted : (ping < 50.f ? p.green : (ping < 120.f ? p.amber : p.red)));
    const char* grade = !live ? "监测中" : (ping < 50.f ? "极佳" : (ping < 120.f ? "良好" : "波动"));
    const std::string msStr = live ? std::to_string(static_cast<int>(std::lround(ping))) : "—";

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(16.f, 0.f)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        root->add(iconNode(Icon::Wifi, 15.f, col, 1.9f));
        root->add(UiNode::label(live ? (msStr + " ms") : "—", 16.f, 600, p.textPrimary));
        return root;
    }

    const bool wide = w >= 260.f;
    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(5.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Wifi, 13.5f, col, 1.9f));
    hL->add(UiNode::label("网络延迟", 12.5f, 700, p.textPrimary));
    head->add(hL);
    head->add(UiNode::label(grade, 11.f, 600, p.textSecondary, TextAlign::Right));
    root->add(head);

    auto num = UiNode::row()->setGap(4.f)->setAlign(Align::End);
    num->add(UiNode::label(msStr, wide ? 36.f : 30.f, 400, p.textPrimary)->setLineHeight(0.95f));
    if (live) num->add(UiNode::label("ms", 12.5f, 500, p.textSecondary)->setLineHeight(1.38f));
    root->add(num);

    const float barW = w - 32.f;
    // 按真实 ping 值分级点亮信号阶梯格，绝不用静态假数组伪造延迟历史波纹
    const int litBars = !live ? 0 : (ping < 30.f ? 5 : (ping < 60.f ? 4 : (ping < 110.f ? 3 : (ping < 200.f ? 2 : 1))));
    root->add(UiNode::custom(barW, 22.f, [col, track = p.trackBg, litBars](SkCanvas& c, float x, float y, float cw, float ch) {
        constexpr int kSteps = 5;
        const float gap = 6.f;
        const float bw = (cw - gap * static_cast<float>(kSteps - 1)) / static_cast<float>(kSteps);
        for (int i = 0; i < kSteps; ++i) {
            const float frac = 0.28f + 0.18f * static_cast<float>(i);
            const float bh = std::max(5.f, ch * frac);
            const float bx = x + static_cast<float>(i) * (bw + gap);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(bx, y + ch - bh, bw, bh), 3.f, 3.f),
                        fillPaint(i < litBars ? withAlpha(col, 0.85f) : track));
        }
    })->setShrink(0.f));

    if (wide) {
        auto foot = UiNode::row()->setJustify(Justify::SpaceBetween);
        foot->add(UiNode::label("↓ " + rateText(s.netDownKbps), 11.f, 500, p.textSecondary));
        foot->add(UiNode::label("↑ " + rateText(s.netUpKbps), 11.f, 500, p.textSecondary));
        root->add(foot);
    }
    return root;
}

/// 49. 快捷启动（macOS Shortcuts 单卡/四格圆角玻璃瓷砖）
Node buildLauncher(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string title = s.widgetTitle.empty() ? "快捷启动" : s.widgetTitle;
    const std::string target = s.launcherTarget.empty() ? "待配置应用" : s.launcherTarget;
    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(UiNode::box()->setSize(32.f, 32.f)->setBg(p.subtleTileBg, 10.f)->setBorder(p.subtleBorder, 0.7f)->setShrink(0.f)
                      ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Play, 14.f, p.textPrimary, 1.9f)));
        root->add(UiNode::label(target, 13.f, 600, p.textPrimary)->setGrow(1.f));
        return root;
    }
    if (w < 260.f) {
        auto root = UiNode::col()->setPad(15.f)->setJustify(Justify::SpaceBetween);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Start);
        top->add(UiNode::box()->setSize(42.f, 42.f)->setBg(p.subtleTileBg, 13.f)->setBorder(p.subtleBorder, 0.7f)->setShrink(0.f)
                     ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(Icon::Play, 18.f, p.textPrimary, 1.9f)));
        top->add(UiNode::label("快捷", 10.8f, 500, p.textMuted));
        root->add(top);
        auto bot = UiNode::col()->setGap(2.f);
        bot->add(UiNode::label(target, 14.f, 700, p.textPrimary));
        bot->add(UiNode::label(title, 11.f, 500, p.textSecondary));
        root->add(bot);
        return root;
    }

    auto root = UiNode::row()->setPadXY(18.f, 15.f)->setGap(16.f)->setAlign(Align::Center);
    auto left = UiNode::col()->setGrow(1.f)->setHeight(h - 32.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(3.f);
    top->add(UiNode::label(title, 14.f, 700, p.textPrimary));
    top->add(UiNode::label(target, 12.f, 500, p.textSecondary));
    left->add(top);
    left->add(UiNode::label(s.launcherTarget.empty() ? "右键配置目标" : "一键直达", 11.f, 500, p.textMuted));
    root->add(left);

    const Icon icons[4] = {Icon::Play, Icon::Folder, Icon::Spark, Icon::Settings};
    auto grid = UiNode::col()->setGap(8.f)->setShrink(0.f);
    for (int r = 0; r < 2; ++r) {
        auto row = UiNode::row()->setGap(8.f);
        for (int c0 = 0; c0 < 2; ++c0) {
            row->add(UiNode::box()->setSize(52.f, 52.f)->setBg(p.subtleTileBg, 13.f)->setBorder(p.subtleBorder, 0.7f)->setShrink(0.f)
                         ->setAlign(Align::Center)->setJustify(Justify::Center)->add(iconNode(icons[r * 2 + c0], 18.f, p.textPrimary, 1.8f)));
        }
        grid->add(row);
    }
    root->add(grid);
    return root;
}

/// 50. 应用文件夹（复刻 macOS Shortcuts Folder 圆角玻璃格网矩阵）
Node buildAppFolder(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const int side = std::clamp(s.appFolderGridSide, 2, 3);
    const size_t count = s.appFolderItems.size();
    const Icon icons[4] = {Icon::Folder, Icon::Spark, Icon::Settings, Icon::Globe};

    auto makeCluster = [&](float boxSide) {
        const float gap = side >= 3 ? 5.f : 8.f;
        const float cell = (boxSide - gap * static_cast<float>(side - 1)) / static_cast<float>(side);
        const float rr = side >= 3 ? 9.f : 13.f;
        auto col = UiNode::col()->setGap(gap)->setShrink(0.f);
        for (int r = 0; r < side; ++r) {
            auto row = UiNode::row()->setGap(gap);
            for (int c0 = 0; c0 < side; ++c0) {
                const int i = r * side + c0;
                const bool filled = static_cast<size_t>(i) < count;
                row->add(UiNode::box()->setSize(cell, cell)->setBg(p.subtleTileBg, rr)->setBorder(p.subtleBorder, 0.7f)->setShrink(0.f)
                             ->setAlign(Align::Center)->setJustify(Justify::Center)
                             ->add(iconNode(icons[i % 4], cell * 0.40f, filled ? p.textPrimary : p.textMuted, 1.8f)));
            }
            col->add(row);
        }
        return col;
    };

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(iconNode(Icon::Folder, 18.f, p.textPrimary, 1.8f));
        root->add(UiNode::label(s.widgetTitle.empty() ? "应用文件夹" : s.widgetTitle, 13.f, 600, p.textPrimary));
        return root;
    }
    if (w < 260.f) {
        return UiNode::col()->setAlign(Align::Center)->setJustify(Justify::Center)->add(makeCluster(std::min(w, h) - 28.f));
    }
    if (h >= 260.f) {
        auto root = UiNode::col()->setPadXY(16.f, 14.f)->setGap(8.f);
        auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        head->add(UiNode::label(s.widgetTitle.empty() ? "应用文件夹" : s.widgetTitle, 14.f, 700, p.textPrimary));
        head->add(UiNode::label(std::to_string(count), 14.f, 600, p.textSecondary));
        root->add(head);
        if (count == 0) {
            root->add(UiNode::label("右键添加常用应用", 12.f, 500, p.textMuted));
        } else {
            for (size_t i = 0; i < std::min<size_t>(7u, count); ++i) {
                if (i > 0) root->add(UiNode::divider(p.divider));
                auto row = UiNode::row()->setGap(9.f)->setAlign(Align::Center);
                row->add(iconNode(icons[i % 4], 14.f, p.textSecondary, 1.8f));
                row->add(UiNode::label(s.appFolderItems[i], 13.f, 500, p.textPrimary)->setGrow(1.f));
                root->add(row);
            }
        }
        return root;
    }

    auto root = UiNode::row()->setPadXY(16.f, 15.f)->setGap(16.f)->setAlign(Align::Center);
    root->add(makeCluster(114.f));
    auto right = UiNode::col()->setGrow(1.f)->setHeight(h - 34.f)->setJustify(Justify::SpaceBetween);
    right->add(UiNode::label(s.widgetTitle.empty() ? "应用文件夹" : s.widgetTitle, 14.f, 700, p.textPrimary));
    auto num = UiNode::row()->setGap(4.f)->setAlign(Align::End);
    num->add(UiNode::label(std::to_string(count), 32.f, 400, p.textPrimary)->setLineHeight(0.98f));
    num->add(UiNode::label("个应用", 11.5f, 500, p.textSecondary)->setLineHeight(1.36f));
    right->add(num);
    right->add(UiNode::label(count > 0 ? "轻点快速启动" : "右键添加应用", 11.f, 500, p.textMuted));
    root->add(right);
    return root;
}

/// 51. 音量与亮度（严格复刻 macOS 控制中心竖向/紧凑滑块，未采集时诚实显示 "—"/0 填充，完整保留 slider:* 热区）
Node buildVolumeSlider(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const auto vol = island::macos_telemetry::resolveSliderReading(s.systemVolumePct, s.systemMuted);
    const auto bri = island::macos_telemetry::resolveSliderReading(s.systemBrightnessPct, false);

    if (h < 100.f) {
        const auto cl = island::macos_layout::computeCompactVolumeLayout(w, h);
        if (cl.isVertical) {
            auto root = UiNode::col()->setPadXY(cl.padX, cl.padY)->setAlign(Align::Center)->setJustify(Justify::Center);
            root->add(UiNode::custom(cl.trackWidth, cl.trackHeight, [vol, muted = s.systemMuted, p](SkCanvas& c, float x, float y, float bw, float bh) {
                const float rr = std::min(12.f, bw * 0.3f);
                const SkRRect clip = SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), rr, rr);
                c.save();
                c.clipRRect(clip, true);
                c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), fillPaint(p.subtleTileBg));
                const float fillH = bh * vol.fraction;
                if (fillH > 1.f) {
                    const uint32_t liquidCol = p.dark ? 0xE8FFFFFFu : (p.macosClearGlass ? 0xCC1C1F26u : withAlpha(p.blue, 0.88f));
                    c.drawRect(SkRect::MakeXYWH(x, y + bh - fillH, bw, fillH), fillPaint(liquidCol));
                }
                c.restore();
                c.drawRRect(clip, strokePaint(p.subtleBorder, 0.8f));
                const uint32_t onLiquidInk = p.dark ? 0xFF283546u : 0xFAFFFFFFu;
                const uint32_t ink = vol.fraction > 0.45f ? onLiquidInk : p.textPrimary;
                glyphs::drawIcon(c, muted ? Icon::Mute : Icon::Speaker, x + bw * 0.5f, y + bh * 0.34f, 14.f, ink, 1.8f);
                drawLabel(c, vol.label, x + bw * 0.5f, y + bh * 0.72f, 11.5f, 700, ink, TextAlign::Center);
            })->setShrink(0.f)->setHitTag(cl.hitTag));
            return root;
        }
        auto root = UiNode::row()->setPadXY(cl.padX, cl.padY)->setGap(8.f)->setAlign(Align::Center);
        root->add(iconNode(s.systemMuted ? Icon::Mute : Icon::Speaker, 16.f, p.textPrimary, 1.9f));
        auto track = UiNode::custom(cl.trackWidth, cl.trackHeight, [vol, p](SkCanvas& c, float x, float y, float bw, float bh) {
            const float barH = 7.f;
            const float by = y + (bh - barH) * 0.5f;
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, by, bw, barH), barH * 0.5f, barH * 0.5f), fillPaint(p.trackBg));
            const float fw = bw * vol.fraction;
            if (fw > 1.f) {
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, by, std::max(barH, fw), barH), barH * 0.5f, barH * 0.5f), fillPaint(p.textPrimary));
            }
        })->setGrow(1.f)->setShrink(1.f)->setHitTag(cl.hitTag);
        root->add(track);
        if (cl.showPercentText) {
            root->add(UiNode::label(vol.label, 12.f, 600, p.textPrimary, TextAlign::Right)->setWidth(36.f)->setShrink(0.f));
        }
        return root;
    }

    auto makeMacSlider = [&](float cw, float ch, const island::macos_telemetry::SliderReadingState& rd, Icon icon, const char* name, std::string tag) {
        return UiNode::custom(cw, ch, [=, clear = p.macosClearGlass, dark = p.dark](SkCanvas& c, float x, float y, float bw, float bh) {
            const float rr = std::min(16.f, bw * 0.34f);
            const SkRRect clip = SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bw, bh), rr, rr);
            c.save();
            c.clipRRect(clip, true);
            c.drawRect(SkRect::MakeXYWH(x, y, bw, bh), fillPaint(p.subtleTileBg));
            const float fillH = bh * std::clamp(rd.fraction, 0.f, 1.f);
            if (fillH > 1.f) {
                const uint32_t liquidCol = dark ? 0xE8FFFFFFu : (clear ? 0xCC1C1F26u : withAlpha(p.blue, 0.88f));
                c.drawRect(SkRect::MakeXYWH(x, y + bh - fillH, bw, fillH), fillPaint(liquidCol));
            }
            c.restore();
            c.drawRRect(clip, strokePaint(p.subtleBorder, 0.8f));
            const uint32_t onLiquidInk = dark ? 0xFF283546u : 0xFAFFFFFFu;
            const uint32_t botInk = rd.fraction > 0.24f ? onLiquidInk : p.textPrimary;
            const uint32_t midInk = rd.fraction > 0.56f ? onLiquidInk : p.textPrimary;
            drawLabel(c, rd.label, x + bw * 0.5f, y + bh * 0.46f, 16.5f, 600, midInk, TextAlign::Center);
            if (bw >= 92.f) {
                drawLabel(c, name, x + bw * 0.5f, y + bh * 0.62f, 10.8f, 500, withAlpha(botInk, 0.78f), TextAlign::Center);
            }
            glyphs::drawIcon(c, icon, x + bw * 0.5f, y + bh - 18.f, 16.f, botInk, 1.9f);
        })->setShrink(0.f)->setHitTag(std::move(tag));
    };

    const float capH = h - 26.f;
    const float capW = (w - 26.f - 10.f) * 0.5f;
    auto root = UiNode::row()->setPad(13.f)->setGap(10.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
    root->add(makeMacSlider(capW, capH, vol, s.systemMuted ? Icon::Mute : Icon::Speaker, "音量", "slider:volume:v"));
    root->add(makeMacSlider(capW, capH, bri, Icon::Sun, "亮度", "slider:brightness:v"));
    return root;
}

/// 52. 文件暂存台（macOS AirDrop / Files 极简细虚线玻璃拖放域）
Node buildDropzone(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    const std::string folder = s.dropzoneFolder.empty() ? "拖入文件暂存" : s.dropzoneFolder;
    const bool configured = !s.dropzoneFolder.empty();
    const uint32_t ink = p.macosClearGlass ? p.textPrimary : p.blue;

    if (h < 100.f) {
        auto root = UiNode::row()->setPadXY(14.f, 0.f)->setGap(10.f)->setAlign(Align::Center);
        root->add(iconNode(Icon::Folder, 17.f, ink, 1.8f));
        root->add(UiNode::label(folder, 13.f, 600, p.textPrimary));
        return root;
    }

    auto dashedBox = [&](float bw, float bh) {
        return UiNode::custom(bw, bh, [ink, p](SkCanvas& c, float x, float y, float dw, float dh) {
            drawDashedRoundRect(c, SkRect::MakeXYWH(x + 1.f, y + 1.f, dw - 2.f, dh - 2.f), 14.f, withAlpha(ink, 0.52f), 1.25f);
            glyphs::drawIcon(c, Icon::Folder, x + dw * 0.5f, y + dh * 0.42f, 24.f, ink, 1.8f);
            drawLabel(c, "拖放文件", x + dw * 0.5f, y + dh * 0.68f, 11.2f, 600, p.textSecondary, TextAlign::Center);
        })->setShrink(0.f);
    };

    if (w < 260.f) {
        return UiNode::col()->setPad(15.f)->setAlign(Align::Center)->setJustify(Justify::Center)->add(dashedBox(w - 30.f, h - 30.f));
    }

    auto root = UiNode::row()->setPadXY(16.f, 15.f)->setGap(16.f)->setAlign(Align::Center);
    root->add(dashedBox(118.f, h - 30.f));
    auto right = UiNode::col()->setGrow(1.f)->setHeight(h - 34.f)->setJustify(Justify::SpaceBetween);
    auto top = UiNode::col()->setGap(3.f);
    top->add(UiNode::label(s.widgetTitle.empty() ? "文件暂存台" : s.widgetTitle, 14.f, 700, p.textPrimary));
    top->add(UiNode::label(folder, 12.f, 500, p.textSecondary));
    right->add(top);
    right->add(UiNode::label(configured ? "目录已就绪" : "拖入文件即可暂存", 11.f, 500, p.textMuted));
    root->add(right);
    return root;
}

/// 53. AI Agent 实时看板（macOS Reminders 会话列表 + 玻璃胶囊审批钮，完整保留 ai:approve / ai:reject / ai:focus）
Node buildAiAgentBoard(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    auto statusLabel = [](const AiAgentEntry& a) -> std::string {
        if (a.waitingApproval) return "待审批";
        if (a.status == "thinking") return "思考中";
        if (a.status == "tool_use") return "执行工具";
        if (a.status == "running") return "运行中";
        return "待机";
    };

    const auto tier = island::macos_layout::classifyMacosWidgetTier(w, h);
    if (tier != island::macos_layout::MacosWidgetTier::Standard) {
        const auto cb = island::macos_layout::computeCompactHeightBudget(w, h);
        if (tier == island::macos_layout::MacosWidgetTier::CompactSquare) {
            auto root = UiNode::col()->setPadXY(cb.padX, cb.padY)->setAlign(Align::Center)->setJustify(Justify::Center)->setGap(3.f);
            root->add(iconNode(Icon::Spark, 16.f, p.textPrimary, 1.8f));
            root->add(UiNode::label(std::to_string(s.aiAgents.size()), 18.f, 700, p.textPrimary, TextAlign::Center));
            if (!s.aiAgents.empty()) root->setHitTag("ai:focus:" + s.aiAgents.front().id);
            return root;
        }
        auto root = UiNode::row()->setPadXY(cb.padX, cb.padY)->setGap(8.f)->setAlign(Align::Center)->setJustify(Justify::SpaceBetween);
        auto left = UiNode::row()->setGap(6.f)->setAlign(Align::Center)->setGrow(1.f);
        left->add(iconNode(Icon::Spark, 15.f, p.textPrimary, 1.8f));
        if (s.aiAgents.empty()) {
            left->add(UiNode::label("暂无活跃 Agent", 12.f, 600, p.textSecondary)->setGrow(1.f)->setShrink(1.f));
            root->add(left);
            root->add(UiNode::label("0", 14.f, 700, p.textMuted, TextAlign::Right)->setShrink(0.f));
        } else {
            const auto& first = s.aiAgents.front();
            const std::string name = first.displayName.empty() ? "AI Agent" : first.displayName;
            left->add(UiNode::label(name, 12.5f, 700, p.textPrimary)->setGrow(1.f)->setShrink(1.f));
            root->add(left);
            root->add(UiNode::label(statusLabel(first), 11.f, 600, first.waitingApproval ? (p.macosClearGlass ? p.textPrimary : p.amber) : p.textSecondary, TextAlign::Right)->setShrink(0.f));
            root->setHitTag("ai:focus:" + first.id);
        }
        return root;
    }

    auto root = UiNode::col()->setPadXY(16.f, 14.f)->setGap(8.f)->setJustify(Justify::SpaceBetween);
    auto head = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
    auto hL = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
    hL->add(iconNode(Icon::Spark, 14.f, p.textPrimary, 1.8f));
    hL->add(UiNode::label("AI Agent", 13.5f, 700, p.textPrimary));
    head->add(hL);
    head->add(UiNode::label(std::to_string(s.aiAgents.size()), 18.f, 600, p.textPrimary, TextAlign::Right));
    root->add(head);

    if (s.aiAgents.empty()) {
        auto empty = UiNode::col()->setGrow(1.f)->setJustify(Justify::Center)->setAlign(Align::Center)->setGap(4.f);
        empty->add(UiNode::label("暂无活跃 Agent", 12.5f, 600, p.textSecondary, TextAlign::Center));
        empty->add(UiNode::label("启动会话后自动同步状态", 11.f, 500, p.textMuted, TextAlign::Center));
        root->add(empty);
        return root;
    }

    const size_t maxRows = (h >= 260.f) ? 4u : (w >= 260.f ? 2u : 1u);
    auto list = UiNode::col()->setGap(6.f)->setGrow(1.f);
    for (size_t i = 0; i < std::min(maxRows, s.aiAgents.size()); ++i) {
        const auto& a = s.aiAgents[i];
        const uint32_t barCol = a.waitingApproval ? (p.macosClearGlass ? p.textPrimary : p.amber) : (p.macosClearGlass ? p.textSecondary : p.purple);
        auto card = UiNode::col()->setPadXY(10.f, 7.f)->setGap(4.f)
                        ->setBg(p.subtleTileBg, 10.f)->setBorder(p.subtleBorder, 0.7f);
        auto top = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center)->setGap(6.f);
        auto left = UiNode::row()->setGap(7.f)->setAlign(Align::Center)->setGrow(1.f);
        left->add(UiNode::box()->setSize(3.f, 14.f)->setBg(barCol, 1.5f)->setShrink(0.f));
        const std::string name = a.displayName.empty() ? "AI Agent" : a.displayName;
        left->add(UiNode::label(a.project.empty() ? name : (name + " · " + a.project), 12.f, 700, p.textPrimary)->setGrow(1.f));
        top->add(left);
        top->add(UiNode::label(statusLabel(a), 10.5f, 600, p.textSecondary, TextAlign::Right)->setShrink(0.f));
        card->add(top);

        if (!a.detail.empty()) {
            card->add(UiNode::label(a.detail, 10.8f, 500, p.textMuted));
        }

        if (a.waitingApproval && w >= 220.f) {
            auto btns = UiNode::row()->setGap(8.f);
            btns->add(UiNode::box()->setGrow(1.f)->setHeight(22.f)->setBg(p.pillBg, 99.f)->setBorder(p.subtleBorder, 0.7f)
                          ->setAlign(Align::Center)->setJustify(Justify::Center)
                          ->setHitTag("ai:approve:" + a.id)
                          ->add(UiNode::label("允许", 11.f, 700, p.macosClearGlass ? p.textPrimary : p.green)));
            btns->add(UiNode::box()->setGrow(1.f)->setHeight(22.f)->setBg(p.subtleTileBg, 99.f)->setBorder(p.subtleBorder, 0.7f)
                          ->setAlign(Align::Center)->setJustify(Justify::Center)
                          ->setHitTag("ai:reject:" + a.id)
                          ->add(UiNode::label("拒绝", 11.f, 600, p.macosClearGlass ? p.textSecondary : p.red)));
            card->add(btns);
        } else {
            card->setHitTag("ai:focus:" + a.id);
        }
        list->add(card);
    }
    root->add(list);
    return root;
}

/// 54. 声明式自定义组件（macOS 主题适配：自动映射单色玻璃色阶与胶囊圆角，完整保留全部 decl:* 热区）
Node buildDeclarative(const WidgetSnapshot& s, const WidgetPalette& p, float w, float h) {
    if (s.declarativeSpecJson.empty()) {
        auto root = UiNode::col()->setPad(16.f)->setJustify(Justify::SpaceBetween);
        auto head = UiNode::row()->setGap(6.f)->setAlign(Align::Center);
        head->add(iconNode(Icon::Spark, 14.f, p.textPrimary, 1.8f));
        head->add(UiNode::label("自定义组件", 13.5f, 700, p.textPrimary));
        root->add(head);
        root->add(UiNode::label("在组件工坊中创建", 11.5f, 500, p.textSecondary));
        return root;
    }
    WidgetPalette macP = p;
    if (p.macosClearGlass) {
        // 在 macOS 液态玻璃下将语义强调色收敛为单色高透白阶，确保自定义声明式组件视觉无缝融合
        macP.blue = p.textPrimary;
        macP.green = p.textPrimary;
        macP.amber = withAlpha(p.textPrimary, 0.88f);
        macP.red = withAlpha(p.textPrimary, 0.86f);
        macP.purple = withAlpha(p.textPrimary, 0.84f);
    }
    return buildDeclarativeWidget(s, macP, w, h);
}

} // namespace macos_theme
