// ColorOS 17 流体设计与凝光视效展开卡片绘制器（Tier M 404×92 / Tier L 404×168）。
//
// 所有控件严格遵循 ColorOS 17 铁律：
// - 去盒化，直接呼吸在深色烟熏水晶表面，绝无嵌套厚重灰框；
// - 计时/秒表主控圆钮与主药丸锁定 OPPO 蓝 #1F6BFF，次控按钮锁定中性磨砂 rgba(255,255,255,0.16)；
// - 按钮按压统一 scale(0.89)；数字全量开启 OpenType tnum 等宽对齐；
// - 进度条统一采用纯白光学追光条，严禁青蓝楔形/激光。

const COS17_INK: u32 = dotisle_render::tokens::cos17::TEXT_PRIMARY;
const COS17_BODY: u32 = dotisle_render::tokens::cos17::TEXT_BODY;
const COS17_MUTED: u32 = dotisle_render::tokens::cos17::TEXT_SECONDARY;
const COS17_TIME: u32 = dotisle_render::tokens::cos17::TEXT_TIMESTAMP;
const COS17_EYEBROW: u32 = dotisle_render::tokens::cos17::TEXT_EYEBROW;
const COS17_BLUE: u32 = dotisle_render::tokens::cos17::OPPO_BLUE;
const COS17_BLUE_HOVER: u32 = dotisle_render::tokens::cos17::OPPO_BLUE_HOVER;
const COS17_BLUE_PRESS: u32 = dotisle_render::tokens::cos17::OPPO_BLUE_PRESSED;
const COS17_NEUTRAL: u32 = dotisle_render::tokens::cos17::BTN_NEUTRAL_BG;
const COS17_NEUTRAL_HOVER: u32 = dotisle_render::tokens::cos17::BTN_NEUTRAL_HOVER;
const COS17_NEUTRAL_PRESS: u32 = dotisle_render::tokens::cos17::BTN_NEUTRAL_PRESSED;
const COS17_TAG: u32 = dotisle_render::tokens::cos17::TAG_PILL_BG;
const COS17_SUBTLE: u32 = dotisle_render::tokens::cos17::BTN_SUBTLE_BG;
const COS17_TRACK: u32 = dotisle_render::tokens::cos17::PROGRESS_TRACK;
const COS17_DIVIDER: u32 = dotisle_render::tokens::cos17::DIVIDER_SUBTLE;
const COS17_GREEN: u32 = 0xff30d158;
const COS17_ORANGE: u32 = 0xffff9f0a;

#[derive(Clone, Copy)]
enum A1Glyph {
    Timer,
    Todo,
    Update,
    Plugin,
}

impl Renderer {
    /// 按 ColorOS 17 按压缩放铁律（0.89）缩放以原矩形中心为锚点的控件轮廓。
    fn cos17_pressed_rect(r: Rect, pressed: bool) -> Rect {
        if !pressed {
            return r;
        }
        let sc = dotisle_render::tokens::cos17::BUTTON_PRESS_SCALE;
        let nw = r.w * sc;
        let nh = r.h * sc;
        Rect::new(r.x + (r.w - nw) * 0.5, r.y + (r.h - nh) * 0.5, nw, nh)
    }

    fn a1_glyph(&mut self, glyph: A1Glyph, r: Rect, ink: u32) {
        let cx = r.x + r.w / 2.;
        let cy = r.y + r.h / 2.;
        match glyph {
            A1Glyph::Timer => {
                self.ring(cx, cy, 5.4, ink, 1.35);
                self.line((cx, cy - 2.8), (cx, cy + 0.4), ink, 1.35);
                self.line((cx, cy + 0.4), (cx + 2.6, cy + 1.7), ink, 1.35);
                self.line((cx - 2.2, cy - 7.2), (cx + 2.2, cy - 7.2), ink, 1.4);
            }
            A1Glyph::Todo => {
                self.ring(cx, cy, 5.5, ink, 1.5);
                self.line((cx - 2.4, cy + 0.2), (cx - 0.5, cy + 2.2), ink, 1.4);
                self.line((cx - 0.5, cy + 2.2), (cx + 3.0, cy - 2.2), ink, 1.4);
            }
            A1Glyph::Update => {
                self.line((cx, r.y + 1.2), (cx, r.y + 8.4), ink, 1.5);
                self.line((cx - 3.4, r.y + 5.3), (cx, r.y + 8.8), ink, 1.5);
                self.line((cx + 3.4, r.y + 5.3), (cx, r.y + 8.8), ink, 1.5);
                self.line((cx - 5.4, r.y + 12.1), (cx + 5.4, r.y + 12.1), ink, 1.35);
            }
            A1Glyph::Plugin => {
                let mut path = BezPath::new();
                for i in 0..6 {
                    let a = -std::f64::consts::FRAC_PI_2 + i as f64 * std::f64::consts::TAU / 6.;
                    let p = (cx + a.cos() * 5.6, cy + a.sin() * 5.6);
                    if i == 0 { path.move_to(p) } else { path.line_to(p) }
                }
                path.close_path();
                self.canvas.stroke(&Stroke::new(1.35), Affine::IDENTITY, color(ink), None, &path);
                self.line((cx - 5.6, cy), (cx, cy - 3.1), ink, 1.05);
                self.line((cx, cy - 3.1), (cx + 5.6, cy), ink, 1.05);
                self.line((cx, cy - 3.1), (cx, cy + 3.1), ink, 1.05);
            }
        }
    }

    fn a1_close_button(&mut self, s: &Scene<'_>, id: i32, r: Rect) {
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let bg = if s.pressed == id {
            COS17_NEUTRAL_PRESS
        } else if s.hover == id {
            COS17_NEUTRAL_HOVER
        } else {
            COS17_TAG
        };
        self.fill(vr_r, vr_r.w * 0.5, bg);
        let ink = if s.hover == id { COS17_INK } else { COS17_BODY };
        let cx = vr_r.x + vr_r.w * 0.5;
        let cy = vr_r.y + vr_r.h * 0.5;
        let d = (vr_r.w * 0.19).clamp(3.6, 5.2);
        self.line((cx - d, cy - d), (cx + d, cy + d), ink, 1.45);
        self.line((cx + d, cy - d), (cx - d, cy + d), ink, 1.45);
    }

    /// ColorOS 17 纯白光学追光进度条（用于更新、插件、系统指标等）。
    fn a1_progress(&mut self, track: Rect, progress: f64, time_ms: f64, animate: bool) {
        self.fill(track, track.h * 0.5, COS17_TRACK);
        let (x, w) = if progress < 0. {
            let span = track.w * 0.30;
            let phase = if animate { (time_ms / 1500.).rem_euclid(1.) } else { 0.35 };
            (track.x + (track.w - span) * phase, span)
        } else {
            (track.x, track.w * progress.clamp(0., 1.))
        };
        if w <= 0.8 {
            return;
        }
        let bar = Rect::new(x, track.y, w, track.h);
        let bar_grad = Gradient::new_linear((bar.x, bar.y), (bar.x + bar.w, bar.y)).with_stops([
            (0.0, color(0x9EFFFFFF)),
            (0.7, color(0xEBFFFFFF)),
            (1.0, color(0xFFFFFFFF)),
        ]);
        self.canvas.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            &bar_grad,
            None,
            &RoundedRect::from_rect(vr(bar), track.h * 0.5),
        );
        // 纯白追光头椭圆光核
        let hx = bar.x + bar.w;
        let hy = bar.y + bar.h * 0.5;
        let core = Gradient::new_radial((hx, hy), 7.5).with_stops([
            (0.0, color(0xD8FFFFFF)),
            (0.5, color(0x4CFFFFFF)),
            (1.0, color(0x00FFFFFF)),
        ]);
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &core, None, &Circle::new((hx, hy), 7.5));
    }

    /// OPPO 蓝主操作药丸钮（#1F6BFF 实心 + 纯白粗体字 + 0.89 按压缩放）。
    fn a1_primary_pill(&mut self, s: &Scene<'_>, id: i32, r: Rect, label: &str) {
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let bg = if s.pressed == id {
            COS17_BLUE_PRESS
        } else if s.hover == id {
            COS17_BLUE_HOVER
        } else {
            COS17_BLUE
        };
        self.fill(vr_r, vr_r.h * 0.5, bg);
        let text = self.elided_line(label, (vr_r.w - 14.).max(8.), 12.5, 600);
        self.text_at(&text, Rect::new(vr_r.x + 7., vr_r.y, vr_r.w - 14., vr_r.h), 12.5, 600, COS17_INK, 0.5);
    }

    /// 中性磨砂次级药丸钮（rgba(255,255,255,0.16) + 纯白字 + 0.89 按压缩放）。
    fn a1_neutral_pill(&mut self, s: &Scene<'_>, id: i32, r: Rect, label: &str) {
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let bg = if s.pressed == id {
            COS17_NEUTRAL_PRESS
        } else if s.hover == id {
            COS17_NEUTRAL_HOVER
        } else {
            COS17_NEUTRAL
        };
        self.fill(vr_r, vr_r.h * 0.5, bg);
        let text = self.elided_line(label, (vr_r.w - 12.).max(8.), 12., 500);
        self.text_at(&text, Rect::new(vr_r.x + 6., vr_r.y, vr_r.w - 12., vr_r.h), 12., 500, COS17_INK, 0.5);
    }

    /// 绘制 46×46px 3D 磨砂沙漏图标（ColorOS 17 倒计时活动卡左槽）。
    fn paint_cos17_hourglass(&mut self, r: Rect, progress: f64) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5;
        // 中性磨砂微透圆角底座
        self.fill(r, 14., COS17_SUBTLE);
        let rim = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
            (0.0, color(0x28FFFFFF)),
            (1.0, color(0x0AFFFFFF)),
        ]);
        self.canvas.stroke(
            &Stroke::new(0.9),
            Affine::IDENTITY,
            &rim,
            None,
            &RoundedRect::from_rect(vr(Rect::new(r.x + 0.5, r.y + 0.5, r.w - 1., r.h - 1.)), 13.5),
        );
        // 上下金属横盖
        self.fill(Rect::new(cx - 10., cy - 13.5, 20., 2.4), 1.2, 0xE6FFFFFF);
        self.fill(Rect::new(cx - 10., cy + 11.1, 20., 2.4), 1.2, 0xE6FFFFFF);
        // 沙漏玻璃腔体轮廓
        let mut glass = BezPath::new();
        glass.move_to((cx - 8., cy - 11.));
        glass.line_to((cx + 8., cy - 11.));
        glass.curve_to((cx + 8., cy - 3.5), (cx + 1.8, cy - 1.5), (cx + 1.4, cy));
        glass.curve_to((cx + 1.8, cy + 1.5), (cx + 8., cy + 3.5), (cx + 8., cy + 11.));
        glass.line_to((cx - 8., cy + 11.));
        glass.curve_to((cx - 8., cy + 3.5), (cx - 1.8, cy + 1.5), (cx - 1.4, cy));
        glass.curve_to((cx - 1.8, cy - 1.5), (cx - 8., cy - 3.5), (cx - 8., cy - 11.));
        glass.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0x20FFFFFF), None, &glass);
        self.canvas.stroke(&Stroke::new(1.2), Affine::IDENTITY, color(0x88FFFFFF), None, &glass);
        // 沙流指示（下半腔随进度积沙，上半腔渐减）
        let p = progress.clamp(0.08, 0.96);
        let bot_h = 8.0 * p;
        let mut sand = BezPath::new();
        sand.move_to((cx - 6.2, cy + 10.2));
        sand.line_to((cx + 6.2, cy + 10.2));
        sand.line_to((cx, cy + 10.2 - bot_h));
        sand.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(COS17_BLUE), None, &sand);
        let top_h = 7.5 * (1. - p * 0.85);
        let mut top_sand = BezPath::new();
        top_sand.move_to((cx - 5.2 * (1. - p * 0.45), cy - 1.8 - top_h));
        top_sand.line_to((cx + 5.2 * (1. - p * 0.45), cy - 1.8 - top_h));
        top_sand.line_to((cx, cy - 1.5));
        top_sand.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0xCCFFFFFF), None, &top_sand);
    }

    /// 绘制 46×46px 暗透微光秒表盘图标（顶部 OPPO 蓝按柄 + 动态旋转纯白指针）。
    fn paint_cos17_stopwatch(&mut self, r: Rect, elapsed_ms: u64, running: bool) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5 + 2.0;
        self.fill(r, 14., COS17_SUBTLE);
        // 顶部 OPPO 蓝按柄
        self.fill(Rect::new(cx - 4.5, r.y + 5.0, 9.0, 3.2), 1.6, COS17_BLUE);
        self.fill(Rect::new(cx - 1.4, r.y + 8.0, 2.8, 2.8), 0.8, 0xCCFFFFFF);
        // 秒表表盘环
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0x16FFFFFF), None, &Circle::new((cx, cy), 13.0));
        self.ring(cx, cy, 13.0, 0x80FFFFFF, 1.5);
        // 刻度点（12/3/6/9 点）
        for i in 0..4 {
            let a = i as f64 * std::f64::consts::FRAC_PI_2;
            let px = cx + a.cos() * 9.8;
            let py = cy + a.sin() * 9.8;
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0x66FFFFFF), None, &Circle::new((px, py), 1.0));
        }
        // 动态旋转纯白指针（每 60 秒转一圈）
        let secs = (elapsed_ms as f64) / 1000.0;
        let angle = -std::f64::consts::FRAC_PI_2 + (secs % 60.0) / 60.0 * std::f64::consts::TAU;
        let tip = (cx + angle.cos() * 8.6, cy + angle.sin() * 8.6);
        self.line((cx, cy), tip, if running { COS17_INK } else { COS17_BODY }, 1.8);
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(COS17_BLUE), None, &Circle::new((cx, cy), 2.1));
    }

    /// 绘制 46×46px 计时/秒表主控 OPPO 蓝圆钮（播放/暂停纯白图标）。
    fn paint_cos17_timer_primary_circle(&mut self, s: &Scene<'_>, id: i32, r: Rect, running: bool) {
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let bg = if s.pressed == id {
            COS17_BLUE_PRESS
        } else if s.hover == id {
            COS17_BLUE_HOVER
        } else {
            COS17_BLUE
        };
        self.fill(vr_r, vr_r.w * 0.5, bg);
        let sz = 18. * if s.pressed == id { dotisle_render::tokens::cos17::BUTTON_PRESS_SCALE } else { 1. };
        let icon = Rect::new(vr_r.x + (vr_r.w - sz) * 0.5, vr_r.y + (vr_r.h - sz) * 0.5, sz, sz);
        use dotisle_render::transport_icons::{paint_icon, Glyph};
        paint_icon(
            &mut self.canvas,
            if running { Glyph::Pause } else { Glyph::Play },
            dotisle_render::transport::TransportTheme::Layered,
            vr(icon),
            COS17_INK,
        );
    }

    /// 绘制 46×46px 计时/秒表次控中性磨砂圆钮（秒表运行态显示计次旗帜 ⚑，否则显示关闭 ×）。
    fn paint_cos17_timer_secondary_circle(&mut self, s: &Scene<'_>, id: i32, r: Rect, lap_flag: bool) {
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let bg = if s.pressed == id {
            COS17_NEUTRAL_PRESS
        } else if s.hover == id {
            COS17_NEUTRAL_HOVER
        } else {
            COS17_NEUTRAL
        };
        self.fill(vr_r, vr_r.w * 0.5, bg);
        let cx = vr_r.x + vr_r.w * 0.5;
        let cy = vr_r.y + vr_r.h * 0.5;
        if lap_flag {
            // 计次旗帜 ⚑ 矢量图标
            self.line((cx - 4.2, cy - 6.8), (cx - 4.2, cy + 7.2), COS17_INK, 1.7);
            let mut flag = BezPath::new();
            flag.move_to((cx - 3.6, cy - 6.5));
            flag.line_to((cx + 6.4, cy - 3.4));
            flag.line_to((cx - 3.6, cy + 0.4));
            flag.close_path();
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(COS17_INK), None, &flag);
        } else {
            // 简洁纯白关闭/重置 ×
            self.line((cx - 5.4, cy - 5.4), (cx + 5.4, cy + 5.4), COS17_INK, 1.8);
            self.line((cx + 5.4, cy - 5.4), (cx - 5.4, cy + 5.4), COS17_INK, 1.8);
        }
    }

    /// 计时 / 秒表 / 番茄专注展开卡：
    /// - Tier M (404 × 92px)：倒计时卡（3D 沙漏 + 29px 等宽大数字 + 46×46 #1F6BFF 主圆钮 + 46×46 中性次圆钮）与秒表卡（动态表盘 + ⚑/× 次钮）
    /// - Tier L (404 × 168px)：番茄专注展开卡（左 108×108 凝光进度环 + 右槽微标签/任务名/34px 药丸操作行）
    fn a1_timer_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let detail = p.timer.as_ref();
        let stopwatch = detail.is_some_and(|d| d.indefinite);
        let clock = detail.map(|d| d.expanded_value.as_str()).unwrap_or(&p.value);

        // Tier M：倒计时 / 秒表活动卡（404 × 92px，r = 30px，padding: 0 18px 0 20px）
        if h <= lyric_core::island_layout::CARD_HEIGHT_ACTIVITY + 4. {
            let cy = h * 0.5;
            let icon_rect = Rect::new(20., cy - 23., 46., 46.);
            if stopwatch {
                let elapsed = detail.map(|d| d.elapsed_ms).unwrap_or(0);
                self.paint_cos17_stopwatch(icon_rect, elapsed, p.running);
            } else {
                self.paint_cos17_hourglass(icon_rect, p.progress);
            }
            let (primary_btn, secondary_btn) = crate::layout::a1_compact_timer_circles(w, h);
            let text_x = 20. + 46. + 16.; // 82
            let text_w = (primary_btn.x - 12. - text_x).max(80.);
            let clock_sz = if clock.len() > 8 { 24. } else { 29. };
            // L1 Hero 数值：29px / 600 / tabular-nums / #FFFFFF
            let num_rect = Rect::new(text_x, cy - 24., text_w, 32.);
            if s.timer_mono {
                self.text_mono(clock, num_rect, clock_sz, 600, COS17_INK, 0.);
            } else {
                self.text_at(clock, num_rect, clock_sz, 600, COS17_INK, 0.);
            }
            // 状态副标：13px / 400 / 56% 白，gap = 3px
            let status_sub = if stopwatch {
                if p.running {
                    if !p.subtitle.trim().is_empty() { p.subtitle.as_str() } else { "秒表" }
                } else {
                    "秒表 · 已暂停"
                }
            } else if p.running {
                "计时"
            } else if p.progress >= 0.999 {
                "计时完成"
            } else {
                "已暂停"
            };
            let sub_drawn = self.elided_line(status_sub, text_w, 13., 400);
            self.text_at(&sub_drawn, Rect::new(text_x, cy + 11., text_w, 17.), 13., 400, COS17_MUTED, 0.);

            // 右侧两枚 46×46 圆钮：实心 OPPO 蓝 #1F6BFF 主控圆 + 中性磨砂次控圆
            self.paint_cos17_timer_primary_circle(s, 30, primary_btn, p.running);
            let sec_id = if stopwatch && p.running { 31 } else { crate::layout::ACTIVITY_CLOSE };
            self.paint_cos17_timer_secondary_circle(s, sec_id, secondary_btn, stopwatch && p.running);
            return;
        }

        // Tier L：番茄专注展开卡（404 × 168px，r = 30px，padding: 16px 20px，gap: 18px）
        let ring_size = 108.0;
        let ring_x = 20.0;
        let ring_y = (h - ring_size) * 0.5;
        let cx = ring_x + ring_size * 0.5;
        let cy = ring_y + ring_size * 0.5;
        let radius = 50.0;
        // 108×108 凝光进度环（外环 4.6px + 纯白/OPPO 蓝弧 + 柔光）
        self.ring(cx, cy, radius, COS17_TRACK, 4.6);
        // 秒表没有总进度：用「当前分钟内的秒数」驱动环，环每分钟走一圈；
        // 倒计时沿用剩余进度，番茄专注沿用专注进度。
        let frac = if stopwatch {
            let ms = detail.map(|d| d.elapsed_ms).unwrap_or(0) as f64;
            (ms % 60_000.) / 60_000.
        } else {
            p.progress.clamp(0., 1.)
        };
        if frac > 0.002 {
            let start = -std::f64::consts::FRAC_PI_2;
            let mut arc = BezPath::new();
            let steps = (frac * 120.).ceil().max(4.) as usize;
            for i in 0..=steps {
                let a = start + frac * std::f64::consts::TAU * i as f64 / steps as f64;
                let pt = (cx + radius * a.cos(), cy + radius * a.sin());
                if i == 0 { arc.move_to(pt) } else { arc.line_to(pt) }
            }
            // 柔和凝光底层弧
            self.canvas.stroke(
                &Stroke::new(8.5).with_caps(Cap::Round),
                Affine::IDENTITY,
                color(0x2EFFFFFF),
                None,
                &arc,
            );
            // 清晰纯白主环
            self.canvas.stroke(
                &Stroke::new(4.6).with_caps(Cap::Round),
                Affine::IDENTITY,
                color(COS17_INK),
                None,
                &arc,
            );
            // 终点纯白微光核
            let end_a = start + frac * std::f64::consts::TAU;
            let tip = (cx + radius * end_a.cos(), cy + radius * end_a.sin());
            let tip_glow = Gradient::new_radial(tip, 8.0).with_stops([
                (0.0, color(0xE6FFFFFF)),
                (0.5, color(0x4CFFFFFF)),
                (1.0, color(0x00FFFFFF)),
            ]);
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &tip_glow, None, &Circle::new(tip, 8.0));
        }
        // 环心 23px 等宽倒计时 + 10.5px 状态词
        let inner_sz = if clock.len() > 6 { 18.5 } else { 23.0 };
        let inner_rect = Rect::new(ring_x + 8., cy - 19., ring_size - 16., 26.);
        if s.timer_mono {
            self.text_mono(clock, inner_rect, inner_sz, 600, COS17_INK, 0.5);
        } else {
            self.text_at(clock, inner_rect, inner_sz, 600, COS17_INK, 0.5);
        }
        // 计时/秒表统一到 Tier L 外壳后沿用原活动卡语义：倒计时显示「计时」，
        // 秒表显示「秒表」，只有番茄专注卡才使用「专注」措辞。
        let compact_timer = crate::layout::is_compact_timer_card(p);
        let state_word = if stopwatch {
            if p.running {
                "计时中"
            } else if p.progress >= 0.999 {
                "计时完成"
            } else {
                "已暂停"
            }
        } else if compact_timer {
            if p.running {
                "计时中"
            } else if p.progress >= 0.999 {
                "计时完成"
            } else {
                "已暂停"
            }
        } else if p.running {
            "专注中"
        } else if p.progress >= 0.999 {
            "已完成"
        } else {
            "已暂停"
        };
        self.text_at(state_word, Rect::new(ring_x + 10., cy + 10., ring_size - 20., 16.), 10.5, 500, COS17_TIME, 0.5);

        // 右槽（x=146..w-20，与左环间距 18px，高 108px 纵向均分）
        let rx = ring_x + ring_size + 18.; // 146
        let rw = (w - 20. - rx).max(120.);
        // 顶部微标签：11px 药丸（rgba(255,255,255,0.12) 底 + 82% 白字）+ 右上关闭钮
        let tag_label = if stopwatch {
            if p.running { "秒表 · 计时中" } else { "秒表 · 已暂停" }.to_owned()
        } else if compact_timer {
            if !p.subtitle.trim().is_empty() {
                format!("计时 · {}", p.subtitle.trim())
            } else if p.running {
                "计时 · 倒计时".to_owned()
            } else if p.progress >= 0.999 {
                "计时 · 完成".to_owned()
            } else {
                "计时 · 已暂停".to_owned()
            }
        } else if !p.subtitle.trim().is_empty() {
            format!("番茄钟 · {}", p.subtitle.trim())
        } else {
            "番茄钟 · 专注".to_owned()
        };
        let tag_text = self.elided_line(&tag_label, (rw - 42.).max(60.), 11., 500);
        let tag_w = (self.text.measure_weighted(&tag_text, 11., 500) + 18.).min(rw - 32.);
        let tag_rect = Rect::new(rx, ring_y + 2., tag_w, 22.);
        self.fill(tag_rect, 11., COS17_TAG);
        self.text_at(&tag_text, Rect::new(tag_rect.x + 9., tag_rect.y, tag_rect.w - 18., tag_rect.h), 11., 500, 0xD1FFFFFF, 0.);
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, crate::layout::a1_close(w));

        // 中部任务名：16px / 600 / #FFFFFF 单行省略
        let task_title = if p.title.trim().is_empty() { "番茄专注" } else { p.title.trim() };
        let shown_title = self.elided_line(task_title, rw, 16., 600);
        self.text_at(&shown_title, Rect::new(rx, ring_y + 34., rw, 24.), 16., 600, COS17_INK, 0.);

        // 底部 34px 操作药丸行：[暂停/继续 #1F6BFF] + [重置 中性] + [设置 中性]
        let primary = detail.map(|d| d.primary.as_str()).unwrap_or(if p.running { "暂停" } else { "继续" });
        for (id, r) in crate::layout::a1_timer_buttons(w, h) {
            if id == 30 {
                self.a1_primary_pill(s, id, r, primary);
            } else {
                self.a1_neutral_pill(s, id, r, if id == 31 { "重置" } else { "设置" });
            }
        }
    }

    /// 待办提醒展开卡（ColorOS 17 Tier L：404 × 168px，r = 30px，padding: 12px 18px）：
    /// - 去盒化直接呼吸在烟熏水晶表面；
    /// - 顶行眉标：11.5px / 48% 白（左 待办提醒，右 done / total 已完成 tabular-nums）；
    /// - 列表区：每行严格 32px（单屏 3 行），16×16px 勾选圈 + 10px 间距 + 13.5px 标题 + 右侧 11.5px 截止时间。
    fn a1_todo_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let title = if p.title.trim().is_empty() { "待办提醒" } else { p.title.trim() };
        self.text_at(title, Rect::new(18., 12., 120., 22.), 11.5, 500, COS17_EYEBROW, 0.);

        let done = p.completed.min(p.total_items.max(p.completed));
        let total_items = p.total_items.max(p.completed).max(p.tasks.len());
        let progress_label = if total_items > 0 {
            format!("{done} / {total_items} 已完成")
        } else {
            "0 项待办".to_owned()
        };
        let new_btn = crate::layout::a1_todo_new(w);
        self.text_at(
            &progress_label,
            Rect::new(130., 12., (new_btn.x - 138.).max(60.), 22.),
            11.5,
            500,
            COS17_TIME,
            1.0,
        );
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, crate::layout::a1_close(w));

        match &s.todo_work.surface {
            crate::island_work::TodoSurface::Create => { self.a1_todo_create(s); return; }
            crate::island_work::TodoSurface::Snooze { id, .. } => { self.a1_todo_snooze(s, id); return; }
            crate::island_work::TodoSurface::List => {}
        }

        // 右上紧凑 "+ 新建" 中性药丸
        let new_r = Self::cos17_pressed_rect(new_btn, s.pressed == 80);
        let new_bg = if s.pressed == 80 { COS17_NEUTRAL_PRESS } else if s.hover == 80 { COS17_NEUTRAL_HOVER } else { COS17_TAG };
        self.fill(new_r, new_r.h * 0.5, new_bg);
        self.text_at("+ 新建", new_r, 11., 600, COS17_INK, 0.5);

        let stage = crate::layout::a1_todo_viewport(w, h);
        let total = p.tasks.len();
        if total == 0 {
            self.text_at("暂无待办提醒", Rect::new(stage.x, stage.y + 24., stage.w, 22.), 14.5, 600, COS17_INK, 0.5);
            self.text_at("点击右上角 + 新建一条提醒", Rect::new(stage.x, stage.y + 50., stage.w, 18.), 12., 400, COS17_MUTED, 0.5);
        } else {
            let max_scroll = crate::layout::a1_todo_max_scroll(h, total);
            let scroll = s.todo_scroll.clamp(0., max_scroll);
            self.clip(stage, 0., 1.);
            for (i, task) in p.tasks.iter().enumerate() {
                let row = crate::layout::a1_todo_row_rect(w, i, scroll);
                if row.y + row.h < stage.y - 1. || row.y > stage.y + stage.h + 1. {
                    continue;
                }
                let completing = s.todo_work.mutation.as_ref().is_some_and(|m| m.id == task.id && m.error.is_none());
                let complete_rect = crate::layout::a1_todo_complete_hit(w, i, scroll, task.snooze);
                let hovered = s.hover == 1000 + i as i32;
                let pressed = s.pressed == 1000 + i as i32;
                if hovered || pressed {
                    self.fill(complete_rect, 10., if pressed { 0x22FFFFFF } else { 0x14FFFFFF });
                }
                if task.snooze && (s.hover == crate::island_work::TODO_SNOOZE_BASE + i as i32 || s.pressed == crate::island_work::TODO_SNOOZE_BASE + i as i32) {
                    self.fill(crate::layout::a1_todo_time_hit(w, i, scroll), 10., 0x1AFFFFFF);
                }
                if i + 1 < total {
                    self.fill(Rect::new(row.x + 26., row.y + row.h - 0.6, row.w - 26., 0.6), 0.3, COS17_DIVIDER);
                }
                // 16×16px 圆形勾选框（1.8px 55% 白描边；悬停/勾选变 #1F6BFF 实心勾）
                let cx = row.x + 8.;
                let cy = row.y + row.h * 0.5;
                if hovered || completing {
                    self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(COS17_BLUE), None, &Circle::new((cx, cy), 8.0));
                    self.line((cx - 3.2, cy + 0.1), (cx - 0.8, cy + 2.6), COS17_INK, 1.6);
                    self.line((cx - 0.8, cy + 2.6), (cx + 3.6, cy - 2.6), COS17_INK, 1.6);
                } else {
                    self.ring(cx, cy, 7.1, dotisle_render::tokens::cos17::CHECKBOX_STROKE, 1.8);
                }
                // 10px 间距后：13.5px 单行标题 + 右侧 11.5px 截止时间
                let title_x = row.x + 26.;
                let detail_w = 78.;
                let title_w = (row.w - 26. - detail_w - 8.).max(40.);
                let text = self.elided_line(&task.title, title_w, 13.5, 500);
                self.text_at(
                    &text,
                    Rect::new(title_x, row.y, title_w, row.h),
                    13.5,
                    500,
                    if completing { COS17_EYEBROW } else { COS17_INK },
                    0.,
                );
                let detail = self.elided_line(&task.detail, detail_w, 11.5, 400);
                self.text_at(
                    &detail,
                    Rect::new(row.x + row.w - detail_w, row.y, detail_w, row.h),
                    11.5,
                    400,
                    COS17_TIME,
                    1.,
                );
            }
            self.canvas.pop_layer();
            if max_scroll > 0.5 {
                let track_h = (stage.h - 8.).max(14.);
                let ratio = (stage.h / (stage.h + max_scroll)).clamp(0.18, 0.9);
                let thumb_h = (track_h * ratio).max(16.);
                let thumb_y = stage.y + 4. + (track_h - thumb_h) * (scroll / max_scroll);
                self.fill(Rect::new(w - 8., thumb_y, 2.5, thumb_h), 1.25, 0x48FFFFFF);
            }
        }
        self.a1_todo_footer(s, p);
    }

    fn a1_todo_footer(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        let now = Instant::now();
        let fy = h - 28.;
        if let Some(error) = s.todo_work.mutation.as_ref().and_then(|m| m.error.as_deref()) {
            let error = self.elided_line(&format!("撤销失败：{error}"), 208., 11., 500);
            self.text_at(&error, Rect::new(18., fy, 208., 20.), 11., 500, COS17_ORANGE, 0.);
            self.a1_neutral_pill(s, crate::island_work::TODO_RETRY, crate::layout::a1_todo_retry(w, h), "管理");
        } else if let Some(mutation) = s.todo_work.mutation.as_ref().filter(|m| m.may_undo(&s.todos, now)) {
            let prefix = match mutation.action {
                crate::island_work::TodoAction::Complete => "已完成",
                crate::island_work::TodoAction::Snooze => "已延后",
            };
            let text = self.elided_line(&format!("{prefix}「{}」", mutation.before.title), 152., 11., 500);
            self.text_at(&text, Rect::new(18., fy, 152., 20.), 11., 500, COS17_GREEN, 0.);
            self.a1_neutral_pill(s, crate::island_work::TODO_UNDO, crate::layout::a1_todo_undo(w, h), "撤销");
        } else if let Some((text, _)) = s.todo_work.feedback.as_ref().filter(|(_, until)| *until > now) {
            let text = self.elided_line(text, 276., 11., 500);
            self.text_at(&text, Rect::new(18., fy, 276., 20.), 11., 500, COS17_ORANGE, 0.);
        } else if p.tasks.len() > 3 {
            self.text_at(&format!("共 {} 项 · 滚轮查看更多", p.tasks.len()), Rect::new(18., fy, 220., 20.), 11., 400, COS17_EYEBROW, 0.);
        }
        let footer = crate::layout::a1_todo_footer(w, h);
        let hot = s.hover == 7 || s.pressed == 7;
        if hot {
            self.fill(footer, footer.h * 0.5, COS17_TAG);
        }
        self.text_at("管理清单 ›", footer, 11.5, 500, if hot { COS17_INK } else { COS17_MUTED }, 1.0);
    }

    fn a1_todo_create(&mut self, s: &Scene<'_>) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        self.text_at("从剪贴板记下一件事", Rect::new(18., 40., w - 36., 20.), 14., 600, COS17_INK, 0.);
        if let Some(preview) = &s.todo_work.preview {
            let raw = self.elided_line(&format!("「{}」", preview.raw), w - 36., 11.5, 400);
            self.text_at(&raw, Rect::new(18., 62., w - 36., 16.), 11.5, 400, COS17_MUTED, 0.);
            if let Some(draft) = &preview.draft {
                let title = self.elided_line(&draft.title, 200., 12., 500);
                self.text_at(&title, Rect::new(18., 78., 200., 18.), 12., 500, COS17_INK, 0.);
                self.text_at(&format!("{} {}", draft.date, draft.time), Rect::new(220., 78., w - 238., 18.), 11.5, 500, COS17_BLUE, 1.);
            } else if let Some(message) = &preview.message {
                let message = self.elided_line(message, w - 36., 11.5, 500);
                self.text_at(&message, Rect::new(18., 78., w - 36., 18.), 11.5, 500, COS17_ORANGE, 0.);
            }
        } else {
            self.text_at("点击下方按钮读取剪贴板并自动解析时间", Rect::new(18., 64., w - 36., 18.), 12., 400, COS17_MUTED, 0.);
        }
        self.a1_neutral_pill(s, crate::island_work::TODO_PASTE, crate::layout::a1_todo_paste(w, h), "粘贴预览");
        self.a1_neutral_pill(s, crate::island_work::TODO_EDIT, crate::layout::a1_todo_edit(w, h), "完整编辑");
        self.a1_neutral_pill(s, crate::island_work::TODO_BACK, crate::layout::a1_todo_back(w, h), "返回");
        let ready = s.todo_work.preview.as_ref().is_some_and(|p| p.draft.is_some() && !p.busy);
        let create_label = if ready {
            "创建提醒"
        } else if s.todo_work.preview.as_ref().is_some_and(|p| p.busy) {
            "保存中"
        } else {
            "请先预览"
        };
        if ready {
            self.a1_primary_pill(s, crate::island_work::TODO_CREATE, crate::layout::a1_todo_create(w, h), create_label);
        } else {
            self.a1_neutral_pill(s, crate::island_work::TODO_CREATE, crate::layout::a1_todo_create(w, h), create_label);
        }
    }

    fn a1_todo_snooze(&mut self, s: &Scene<'_>, id: &str) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        let title = s.todos.iter().find(|todo| todo.id == id).map(|todo| todo.title.as_str()).unwrap_or("此待办已更新");
        self.text_at("稍后提醒", Rect::new(18., 44., 90., 22.), 15., 600, COS17_INK, 0.);
        let title = self.elided_line(title, w - 130., 12.5, 400);
        self.text_at(&title, Rect::new(108., 44., w - 126., 22.), 12.5, 400, COS17_MUTED, 1.);
        for (id, rect) in crate::layout::a1_todo_snooze_options(w, h) {
            self.a1_neutral_pill(s, id, rect, match id { 1110 => "10 分钟后", 1111 => "1 小时后", _ => "明天 09:00" });
        }
        self.a1_neutral_pill(s, crate::island_work::TODO_BACK, crate::layout::a1_todo_back(w, h), "返回");
        self.text_at("仅延后本次提醒", Rect::new(92., h - 35., w - 110., 20.), 11., 400, COS17_EYEBROW, 0.);
    }

    /// 音乐播放队列展开卡（ColorOS 17 Tier L：404 × 168px，r = 30px）。
    fn music_queue_expanded(&mut self, s: &Scene<'_>) {
        let g = crate::island_work::music_queue_geometry();
        let q = s.music_queue;
        self.text_at("播放队列", Rect::new(18., 12., 120., 22.), 11.5, 500, COS17_EYEBROW, 0.);
        self.a1_neutral_pill(s, crate::island_work::MUSIC_QUEUE_BACK, g.back, "返回");
        if q.status == crate::island_work::MusicQueueStatus::Ready && !q.items.is_empty() {
            self.a1_queue_rows(s, &g, q);
        } else {
            self.a1_queue_empty(s, &g, q);
        }
        let has_source = !q.source_id.is_empty();
        if has_source {
            self.a1_primary_pill(s, crate::island_work::MUSIC_QUEUE_OPEN, g.open, "打开播放器");
        } else {
            self.fill(g.open, g.open.h * 0.5, COS17_TAG);
            self.text_at("打开播放器", g.open, 12., 500, COS17_EYEBROW, 0.5);
        }
    }

    fn a1_queue_empty(&mut self, _s: &Scene<'_>, g: &crate::island_work::QueueGeometry, q: &crate::island_work::MusicQueue) {
        let mid = g.viewport.y + g.viewport.h * 0.5;
        let line = if q.message.is_some() { "打开播放器失败，请重试" } else { "此播放器不提供播放队列" };
        self.text_at(line, Rect::new(g.viewport.x, mid - 14., g.viewport.w, 22.), 14., 600, COS17_INK, 0.5);
        if let Some(message) = q.message.as_deref() {
            let message = self.elided_line(message, g.viewport.w - 24., 11.5, 400);
            self.text_at(&message, Rect::new(g.viewport.x + 12., mid + 10., g.viewport.w - 24., 18.), 11.5, 400, COS17_ORANGE, 0.5);
        } else {
            self.text_at("请在播放器内查看接下来播放", Rect::new(g.viewport.x, mid + 10., g.viewport.w, 18.), 11.5, 400, COS17_MUTED, 0.5);
        }
    }

    fn a1_queue_rows(&mut self, _s: &Scene<'_>, g: &crate::island_work::QueueGeometry, q: &crate::island_work::MusicQueue) {
        let scroll = q.scroll.clamp(0., crate::island_work::music_queue_max_scroll(q.items.len()));
        self.clip(g.viewport, 0., 1.);
        for i in crate::island_work::music_queue_visible_rows(scroll) {
            let Some(item) = q.items.get(i) else { break };
            let row = crate::island_work::music_queue_row(i, scroll);
            if item.current {
                self.fill(Rect::new(row.x + 2., row.y + 7., 3., row.h - 14.), 1.5, COS17_BLUE);
            }
            let title_x = row.x + 14.;
            let title_w = (row.w - if item.current { 88. } else { 20. }).max(40.);
            let title = self.elided_line(&item.title, title_w, 13., if item.current { 600 } else { 500 });
            self.text_at(&title, Rect::new(title_x, row.y + 2., title_w, 18.), 13., if item.current { 600 } else { 500 }, if item.current { COS17_INK } else { COS17_BODY }, 0.);
            let artist = self.elided_line(&item.artist, title_w, 11., 400);
            self.text_at(&artist, Rect::new(title_x, row.y + 20., title_w, 14.), 11., 400, COS17_MUTED, 0.);
            if item.current {
                self.text_at("正在播放", Rect::new(row.x + row.w - 68., row.y + 10., 64., 16.), 11., 600, COS17_BLUE, 1.);
            }
        }
        self.canvas.pop_layer();
        let max = crate::island_work::music_queue_max_scroll(q.items.len());
        if max > 0.5 {
            let track_h = (g.viewport.h - 8.).max(14.);
            let ratio = (g.viewport.h / (g.viewport.h + max)).clamp(0.18, 0.9);
            let thumb_h = (track_h * ratio).max(16.);
            let thumb_y = g.viewport.y + 4. + (track_h - thumb_h) * (scroll / max);
            self.fill(Rect::new(g.viewport.x + g.viewport.w - 3., thumb_y, 2.5, thumb_h), 1.25, 0x48FFFFFF);
        }
    }

    /// 软件更新展开卡（ColorOS 17 Tier L：404 × 168px，r = 30px）：
    /// 去盒化 + L1 29px 等宽百分比 + 纯白光学追光进度条 + #1F6BFF 主操作药丸。
    fn a1_update_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let title = if p.title.trim().is_empty() {
            "软件更新".to_owned()
        } else if let Some(rest) = p.title.strip_prefix("正在下载更新") {
            format!("软件更新{rest}")
        } else if let Some(rest) = p.title.strip_prefix("正在检查更新") {
            format!("软件更新{rest}")
        } else if let Some(rest) = p.title.strip_prefix("正在校验更新包") {
            format!("软件更新{rest}")
        } else {
            p.title.clone()
        };
        let title_shown = self.elided_line(&title, 180., 11.5, 500);
        self.text_at(&title_shown, Rect::new(18., 13., 180., 20.), 11.5, 500, COS17_EYEBROW, 0.);
        let close = crate::layout::a1_close(w);
        let source_lower = p.source.to_ascii_lowercase();
        let source = match source_lower.as_str() {
            "gitcode" => "GitCode",
            "github" => "GitHub",
            "gitee" => "Gitee",
            other => other,
        };
        if !source.is_empty() {
            let tw = self.text.measure_weighted(source, 11., 500);
            let sw = (tw + 16.).max(48.);
            let sr = Rect::new(close.x - 8. - sw, 12., sw, 22.);
            self.fill(sr, 11., COS17_TAG);
            self.text_at(source, sr, 11., 500, COS17_BODY, 0.5);
        }
        self.a1_close_button(s, 51, close);

        // L1 29px 等宽进度读数 + 右侧速率/容量
        let percent = if !p.value.trim().is_empty() {
            p.value.clone()
        } else if matches!(s.update_phase, "downloading" | "ready" | "completed") && p.progress >= 0. {
            format!("{:.0}%", p.progress.clamp(0., 1.) * 100.)
        } else {
            "—".into()
        };
        self.text_at(&percent, Rect::new(18., 40., 170., 36.), 29., 600, COS17_INK, 0.);
        let mut right = String::new();
        if !p.speed.trim().is_empty() {
            right.push_str(p.speed.trim());
        }
        if !p.received.trim().is_empty() {
            if !right.is_empty() { right.push_str(" · "); }
            right.push_str(p.received.trim());
            if !p.total.trim().is_empty() {
                right.push_str(" / ");
                right.push_str(p.total.trim());
            }
        }
        if right.is_empty() && !p.subtitle.is_empty() {
            right = p.subtitle.clone();
        }
        if !right.is_empty() {
            let line = self.elided_line(&right, (w - 208.).max(80.), 12., 400);
            self.text_at(&line, Rect::new(190., 52., (w - 208.).max(80.), 18.), 12., 400, COS17_TIME, 1.);
        }

        // 中部纯白光学追光进度条
        self.a1_progress(Rect::new(18., 86., w - 36., 4.2), p.progress, s.time_ms, s.animate && p.running);

        let note = if !p.note.trim().is_empty() { p.note.as_str() } else { p.subtitle.as_str() };
        if !note.trim().is_empty() {
            let note = self.elided_line(note, w - 36., 12., 400);
            self.text_at(&note, Rect::new(18., 98., w - 36., 18.), 12., 400, COS17_MUTED, 0.);
        }

        // 底部状态标签与操作药丸
        let phase_label = match s.update_phase {
            "checking" => "检查中",
            "downloading" => "下载中",
            "switching" => "切换源",
            "verifying" => "校验中",
            "ready" => "已就绪",
            "applying" => "安装中",
            "restarting" => "重启中",
            "completed" => "已完成",
            "failed" => "未完成",
            "available" => "发现新版本",
            _ => "软件更新",
        };
        let status_w = (self.text.measure_weighted(phase_label, 11.5, 500) + 22.).max(64.);
        let sp = Rect::new(18., h - 41., status_w, 24.);
        self.fill(sp, 12., COS17_TAG);
        let dot_col = if p.running { COS17_BLUE } else { COS17_GREEN };
        self.fill(Rect::new(sp.x + 8., sp.y + 9.25, 5.5, 5.5), 2.75, dot_col);
        self.text_at(phase_label, Rect::new(sp.x + 17., sp.y, sp.w - 22., sp.h), 11.5, 500, COS17_INK, 0.);

        if let Some(action) = p.tasks.first() {
            self.a1_primary_pill(s, 50, crate::layout::a1_update_primary(w, h), &action.title);
        }
        if let Some((id, rect, label)) = crate::layout::a1_update_secondary(w, h, s.update_phase) {
            self.a1_neutral_pill(s, id, rect, label);
        }
    }

    /// 本地插件展开卡（ColorOS 17 Tier L：404 × 168px，r = 30px）。
    fn a1_plugin_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let title = if p.title.trim().is_empty() { "插件" } else { p.title.trim() };
        let title_shown = self.elided_line(title, 180., 11.5, 500);
        self.text_at(&title_shown, Rect::new(18., 13., 180., 20.), 11.5, 500, COS17_EYEBROW, 0.);
        let close = crate::layout::a1_close(w);
        if !p.badge.trim().is_empty() {
            let tw = self.text.measure_weighted(&p.badge, 11., 500);
            let bw = (tw + 16.).max(44.);
            let br = Rect::new(close.x - 8. - bw, 12., bw, 22.);
            self.fill(br, 11., COS17_TAG);
            self.text_at(&p.badge, br, 11., 500, COS17_BODY, 0.5);
        }
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, close);

        let metrics: Vec<_> = p.blocks.iter().filter(|b| b.kind == "metric").take(2).collect();
        if metrics.is_empty() {
            self.text_at(&p.value, Rect::new(18., 40., w - 36., 36.), 29., 600, COS17_INK, 0.);
        } else {
            let col_w = (w - 48.) / 2.;
            for (i, block) in metrics.iter().enumerate() {
                let x = 18. + i as f64 * (col_w + 12.);
                let text = self.elided_line(&block.text, col_w, 22., 600);
                self.text_at(&text, Rect::new(x, 38., col_w, 28.), 22., 600, COS17_INK, 0.);
                let label = self.elided_line(&block.label, col_w, 12., 400);
                self.text_at(&label, Rect::new(x, 66., col_w, 16.), 12., 400, COS17_MUTED, 0.);
            }
        }
        if let Some(block) = p.blocks.iter().find(|b| b.kind == "progress") {
            let label = self.elided_line(&block.label, w - 150., 12., 500);
            self.text_at(&label, Rect::new(18., 88., w - 150., 18.), 12., 500, COS17_BODY, 0.);
            let value = self.elided_line(&block.text, 108., 11.5, 500);
            self.text_at(&value, Rect::new(w - 126., 88., 108., 18.), 11.5, 500, COS17_TIME, 1.);
            self.a1_progress(Rect::new(18., 110., w - 36., 4.0), block.value, s.time_ms, s.animate);
        } else if let Some(block) = p.blocks.iter().find(|b| b.kind == "text") {
            let text = self.elided_line(&block.text, w - 36., 12.5, 400);
            self.text_at(&text, Rect::new(18., 92., w - 36., 20.), 12.5, 400, COS17_MUTED, 0.);
        }
        let footer = if p.subtitle.trim().is_empty() { "本地插件" } else { p.subtitle.trim() };
        let footer_shown = self.elided_line(footer, w - 126., 11.5, 400);
        self.text_at(&footer_shown, Rect::new(18., h - 38., w - 126., 20.), 11.5, 400, COS17_EYEBROW, 0.);
        self.a1_primary_pill(s, 81, crate::layout::a1_plugin_refresh(w, h), "刷新");
    }

    /// 常驻面板展开卡（ColorOS 17 Tier L：404 × 168px，r = 30px）：
    /// 顶栏 29px 等宽时钟 + 日期星期；中部中性微透 CPU/内存与无线设备电量；底部 3 枚 34px 药丸钮。
    fn a1_resident_expanded(&mut self, s: &Scene<'_>) {
        let v = s.resident;
        let w = s.layout.card.w;
        let clock = if v.clock.is_empty() { &v.label } else { &v.clock };
        let clock_w = self.text.measure_weighted(clock, 26., 600);
        self.text_at(clock, Rect::new(18., 10., (clock_w + 8.).max(76.), 32.), 26., 600, COS17_INK, 0.);
        let st = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
        let week = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][(st.wDayOfWeek as usize).min(6)];
        let date = format!("{}月{}日 {}", st.wMonth, st.wDay, week);
        self.text_at(&date, Rect::new(28. + clock_w, 19., 140., 18.), 12.5, 400, COS17_MUTED, 0.);
        self.a1_close_button(s, crate::resident::COLLAPSE, crate::layout::a1_close(w));

        // 中部 CPU / 内存两列轻量卡片 + 纯白追光微轨
        let gap = 10.;
        let metric_w = (w - 36. - gap) / 2.;
        for (i, (label, value)) in [("CPU", v.cpu.as_str()), ("内存", v.memory.as_str())].into_iter().enumerate() {
            let r = Rect::new(18. + i as f64 * (metric_w + gap), 48., metric_w, 36.);
            self.fill(r, 12., COS17_SUBTLE);
            self.text_at(label, Rect::new(r.x + 12., r.y + 4., 54., 18.), 11.5, 500, COS17_MUTED, 0.);
            self.text_at(value, Rect::new(r.x + r.w - 76., r.y + 4., 64., 18.), 13., 600, COS17_INK, 1.);
            let track = Rect::new(r.x + 12., r.y + 26., r.w - 24., 3.5);
            self.fill(track, 1.75, COS17_TRACK);
            if let Ok(percent) = value.trim().trim_end_matches('%').parse::<f64>() {
                let fw = track.w * (percent / 100.).clamp(0., 1.);
                if fw > 0.5 {
                    self.fill(Rect::new(track.x, track.y, fw, track.h), 1.75, COS17_INK);
                }
            }
        }

        // 单行无线设备电量概要（若已连接）
        if let Some(row) = v.devices.first() {
            let dy = 92.;
            self.headphones(Rect::new(20., dy + 3., 14., 14.), COS17_BODY);
            let extra = if v.devices.len() + v.more_devices > 1 {
                format!("{} 等 {} 台设备", row.name, v.devices.len() + v.more_devices)
            } else {
                row.name.clone()
            };
            let shown = self.elided_line(&extra, w - 116., 12.5, 500);
            self.text_at(&shown, Rect::new(40., dy, w - 116., 20.), 12.5, 500, COS17_INK, 0.);
            self.text_at(&row.battery, Rect::new(w - 72., dy, 54., 20.), 12.5, 600, COS17_TIME, 1.);
        } else {
            self.text_at("暂无已连接无线外设", Rect::new(20., 92., w - 40., 20.), 12., 400, COS17_EYEBROW, 0.);
        }

        // 底部 3 枚 34px 药丸钮：主操作 #1F6BFF，其余中性磨砂
        for (id, r, label) in crate::layout::a1_resident_buttons(w) {
            if id == crate::resident::FOCUS {
                self.a1_primary_pill(s, id, r, label);
            } else {
                self.a1_neutral_pill(s, id, r, label);
            }
        }
    }

    fn a1_panel_compact(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let c = s.layout.capsule;
        let cy = c.y + c.h / 2.;
        match p.kind {
            1 => {
                // 计时/秒表收起胶囊：左 22×22 图标 + 状态，右 14px tabular-nums 读数，底 2px 纯白追光条
                let frac = p.progress.clamp(0., 1.);
                let stopwatch = p.timer.as_ref().is_some_and(|t| t.indefinite);
                if !stopwatch && frac > 0.005 {
                    let bar_w = (c.w - 36.) * frac;
                    self.fill(Rect::new(c.x + 18., c.y + c.h - 4., bar_w, 2.), 1., COS17_INK);
                }
                self.a1_glyph(A1Glyph::Timer, Rect::new(c.x + 14., cy - 7., 14., 14.), COS17_INK);
                let title = self.elided_line(&p.title, (c.w - 132.).max(20.), 13., 500);
                self.text_at(&title, Rect::new(c.x + 35., c.y, (c.w - 126.).max(20.), c.h), 13., 500, COS17_INK, 0.);
                self.text_at(&p.value, Rect::new(c.x + c.w - 86., c.y, 73., c.h), 14., 600, COS17_INK, 1.);
            }
            2 => {
                self.ring(c.x + 19., cy, 6.2, COS17_BLUE, 1.8);
                let source = p.tasks.first().map(|t| t.title.as_str()).unwrap_or(&p.title);
                let title = self.elided_line(source, (c.w - 118.).max(20.), 13., 500);
                self.text_at(&title, Rect::new(c.x + 33., c.y, (c.w - 112.).max(20.), c.h), 13., 500, COS17_INK, 0.);
                let badge = p
                    .tasks
                    .first()
                    .map(|t| t.detail.as_str())
                    .filter(|d| !d.trim().is_empty())
                    .map(str::to_owned)
                    .unwrap_or_else(|| format!("{} 项", p.tasks.len()));
                let shown = self.elided_line(&badge, 68., 12., 500);
                self.text_at(&shown, Rect::new(c.x + c.w - 78., c.y, 65., c.h), 12., 500, COS17_TIME, 1.);
            }
            3 => {
                self.a1_ring(c.x + 20., cy, 7.5, p.progress, s.time_ms, s.animate && p.running, COS17_INK);
                let title = self.elided_line(&p.title, (c.w - 108.).max(20.), 13., 500);
                self.text_at(&title, Rect::new(c.x + 36., c.y, (c.w - 104.).max(20.), c.h), 13., 500, COS17_INK, 0.);
                if !p.value.is_empty() {
                    self.text_at(&p.value, Rect::new(c.x + c.w - 70., c.y, 58., c.h), 13., 600, COS17_INK, 1.);
                }
            }
            _ => {
                self.a1_glyph(A1Glyph::Plugin, Rect::new(c.x + 14., cy - 7., 14., 14.), COS17_INK);
                let title = self.elided_line(&p.title, (c.w - 136.).max(20.), 13., 500);
                self.text_at(&title, Rect::new(c.x + 34., c.y, (c.w - 132.).max(20.), c.h), 13., 500, COS17_INK, 0.);
                let metrics: Vec<_> = p.blocks.iter().filter(|b| b.kind == "metric").take(2).collect();
                let mut right = 12.;
                for block in metrics.iter().rev() {
                    let text = self.elided_line(&block.text, 60., 13., 600);
                    let tw = self.text.measure_weighted(&text, 13., 600);
                    let x = c.x + c.w - right - tw;
                    self.text_at(&text, Rect::new(x, c.y, tw, c.h), 13., 600, COS17_INK, 0.);
                    right += tw + 10.;
                }
            }
        }
    }

    fn a1_resident_compact(&mut self, s: &Scene<'_>) {
        let c = s.layout.capsule;
        let v = s.resident;
        let cy = c.y + c.h / 2.;
        match v.page {
            crate::resident::Page::Time => {
                let clock = if v.clock.is_empty() { &v.label } else { &v.clock };
                let clock_w = self.text.measure_weighted(clock, 14., 600);
                let total = 10. + 8. + clock_w;
                let start = c.x + (c.w - total).max(12.) / 2.;
                self.fill(Rect::new(start, cy - 3.5, 7., 7.), 3.5, COS17_BLUE);
                self.text_at(clock, Rect::new(start + 15., c.y, clock_w + 4., c.h), 14., 600, COS17_INK, 0.);
            }
            crate::resident::Page::System => {
                let text = format!("CPU {} · 内存 {}", v.cpu, v.memory);
                self.text_at(&text, Rect::new(c.x + 12., c.y, c.w - 24., c.h), 12.5, 500, COS17_INK, 0.5);
            }
            crate::resident::Page::Device(_) => {
                self.headphones(Rect::new(c.x + 13., cy - 8., 16., 16.), COS17_BODY);
                let name = self.elided_line(&v.label, c.w - 92., 13., 500);
                self.text_at(&name, Rect::new(c.x + 36., c.y, c.w - 90., c.h), 13., 500, COS17_INK, 0.);
                self.text_at(&v.battery, Rect::new(c.x + c.w - 54., c.y, 41., c.h), 13., 600, COS17_INK, 1.);
            }
        }
    }

    fn a1_ring(&mut self, x: f64, y: f64, radius: f64, progress: f64, time: f64, animate: bool, accent: u32) {
        self.ring(x, y, radius, COS17_TRACK, 2.6);
        let fraction = if progress < 0. { 0.24 } else { progress.clamp(0., 1.) };
        if fraction <= 0. {
            return;
        }
        let start = if progress < 0. && animate {
            time / 1100. * std::f64::consts::TAU
        } else {
            -std::f64::consts::FRAC_PI_2
        };
        let mut path = BezPath::new();
        let steps = (fraction * 120.).ceil().max(2.) as usize;
        for i in 0..=steps {
            let angle = start + fraction * std::f64::consts::TAU * i as f64 / steps as f64;
            let p = (x + radius * angle.cos(), y + radius * angle.sin());
            if i == 0 { path.move_to(p) } else { path.line_to(p) }
        }
        self.canvas.stroke(&Stroke::new(2.6).with_caps(Cap::Round), Affine::IDENTITY, color(accent), None, &path);
    }
}
