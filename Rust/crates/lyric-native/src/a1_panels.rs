// A1 Acrylic tool/resident cards.
//
// These painters are intentionally separate from the original LightField
// expressive layouts. They share `layout::a1_*` with hit testing and only run
// when the Acrylic shell is active.

const A1_INK: u32 = 0xd9ffffff;
const A1_MUTED: u32 = 0x8cffffff;
const A1_DIM: u32 = 0x40ffffff;
const A1_BLUE: u32 = 0xff0091ff;
const A1_STATUS_BLUE: u32 = 0xff59c7fa;
const A1_BLUE_DEEP: u32 = 0xff2e9fe8;
const A1_GREEN: u32 = 0xff63d891;
const A1_PURPLE: u32 = 0xffb77cff;
const A1_ORANGE: u32 = 0xffffb35c;
const A1_PILL: u32 = 0x14ffffff;
const A1_PILL_DARK: u32 = 0xd91a1d24;
const A1_BUTTON: u32 = 0x1affffff;
const A1_STAGE: u32 = 0x14ffffff;
const A1_STAGE_EDGE: u32 = 0x14ffffff;
const A1_TRACK: u32 = 0x1affffff;

#[derive(Clone, Copy)]
enum A1Glyph {
    Timer,
    Todo,
    Update,
    Plugin,
}

impl Renderer {
    /// Reference tool headers are 19 DIP high, sit at y=16 and use measured
    /// fixed widths from 01: timer 84, todo 100, update 111, plugin 95 DIP.
    /// The label is painted clipped to the pill, so the layout never grows
    /// beyond the reference header band even for a long tool title.
    fn a1_header_pill(&mut self, label: &str, x: f64, width: f64, glyph: A1Glyph, chevron: bool, font: f32) -> Rect {
        let r = Rect::new(x, 16., width, 19.);
        self.fill(r, r.h / 2., A1_PILL);
        let icon = Rect::new(r.x + 9., r.y + 3.5, 12., 12.);
        self.a1_glyph(glyph, icon, A1_BLUE);
        let text_w = (r.w - if chevron { 40. } else { 16. }).max(8.);
        self.text_at(label, Rect::new(r.x + 26., r.y + 1.5, text_w, r.h - 3.), font as f64, 600, A1_INK, 0.);
        if chevron {
            self.a1_chevron(r.x + r.w - 9., r.y + r.h / 2. - 0.5, A1_MUTED);
        }
        r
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
                for (i, tint) in [A1_GREEN, A1_ORANGE, A1_BLUE].into_iter().enumerate() {
                    let y = r.y + 2.2 + i as f64 * 4.8;
                    self.fill(Rect::new(r.x + 1.2, y, 2.2, 2.2), 1.1, tint);
                    self.fill(Rect::new(r.x + 5.2, y + 0.6, 7.4, 1.1), 0.55, tint);
                }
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

    fn a1_chevron(&mut self, x: f64, y: f64, ink: u32) {
        self.line((x - 3.4, y - 1.5), (x, y + 1.9), ink, 1.25);
        self.line((x, y + 1.9), (x + 3.4, y - 1.5), ink, 1.25);
    }

    fn a1_close_button(&mut self, s: &Scene<'_>, id: i32, r: Rect) {
        let bg = if s.pressed == id { 0xf033363d } else if s.hover == id { 0xe62b2f36 } else { 0xcc1b1e24 };
        self.fill(r, r.w / 2., bg);
        let ink = if s.hover == id { 0xfff4f6f9 } else { 0xffd6dbe3 };
        let cx = r.x + r.w / 2.;
        let cy = r.y + r.h / 2.;
        self.line((cx - 4.6, cy - 4.6), (cx + 4.6, cy + 4.6), ink, 1.35);
        self.line((cx + 4.6, cy - 4.6), (cx - 4.6, cy + 4.6), ink, 1.35);
    }

    fn a1_stage(&mut self, r: Rect) {
        self.fill(r, 16., A1_STAGE);
        self.outline(r, 16., A1_STAGE_EDGE, 1.);
    }

    fn a1_progress(&mut self, track: Rect, progress: f64, time_ms: f64, animate: bool) {
        self.fill(track, track.h / 2., A1_TRACK);
        let (x, w) = if progress < 0. {
            let span = track.w * 0.30;
            let phase = if animate { (time_ms / 1500.).rem_euclid(1.) } else { 0.35 };
            (track.x + (track.w - span) * phase, span)
        } else {
            (track.x, track.w * progress.clamp(0., 1.))
        };
        if w <= 0.5 {
            return;
        }
        let bar = Rect::new(x, track.y, w, track.h);
        self.canvas.draw_blurred_rounded_rect(
            Affine::IDENTITY,
            vr(bar),
            color(0x4255baff),
            track.h / 2.,
            3.,
        );
        self.fill(bar, track.h / 2., A1_BLUE);
    }

    /// The reference status chips are solid accent fills with a dark dot and
    /// dark label: bright cyan-blue while running, muted dark when idle.
    fn a1_status_pill(&mut self, r: Rect, label: &str, _accent: u32, active: bool) {
        let bg = if active { A1_STATUS_BLUE } else { 0x241f252e };
        self.fill(r, r.h / 2., bg);
        let ink = if active { 0xff06131f } else { A1_MUTED };
        let dot = if active { 0xff06131f } else { A1_DIM };
        self.fill(Rect::new(r.x + 10., r.y + r.h / 2. - 2.75, 5.5, 5.5), 2.75, dot);
        self.text_at(
            label,
            Rect::new(r.x + 19., r.y + 3., r.w - 24., r.h - 6.),
            11.,
            600,
            ink,
            0.,
        );
    }

    fn a1_white_button(&mut self, s: &Scene<'_>, id: i32, r: Rect, label: &str) {
        let bg = if s.pressed == id { 0xffffffff } else if s.hover == id { 0xffffffff } else { 0xfff4f6f8 };
        self.fill(r, r.h / 2., bg);
        let text = self.elided_line(label, (r.w - 14.).max(8.), 11.5, 600);
        self.text_at(&text, Rect::new(r.x + 7., r.y + 3., r.w - 14., r.h - 6.), 11.5, 600, 0xff090b0f, 0.5);
    }

    fn a1_dark_button(&mut self, s: &Scene<'_>, id: i32, r: Rect, label: &str) {
        let bg = if s.pressed == id { 0xf032363d } else if s.hover == id { 0xf02a2e35 } else { A1_BUTTON };
        self.fill(r, r.h / 2., bg);
        let text = self.elided_line(label, (r.w - 12.).max(8.), 11., 500);
        self.text_at(&text, Rect::new(r.x + 6., r.y + 3., r.w - 12., r.h - 6.), 11., 500, 0xffd5dae2, 0.5);
    }

    fn a1_timer_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let title = if p.title.trim().is_empty() { "专注" } else { p.title.as_str() };
        self.a1_header_pill(title, 18., 84., A1Glyph::Timer, true, 10.);

        let segs = crate::layout::a1_timer_segments(w);
        self.fill(
            Rect::new(segs[0].x, segs[0].y, segs[0].w + segs[1].w, segs[0].h),
            12.5,
            A1_PILL_DARK,
        );
        let stopwatch = p.timer.as_ref().is_some_and(|timer| timer.indefinite);
        let tab = segs[usize::from(stopwatch)];
        let active = Rect::new(tab.x + 2., tab.y + 2., tab.w - 4., tab.h - 4.);
        self.fill(active, active.h / 2., 0xfff5f6f8);
        for (index, title) in ["倒计时", "秒表"].into_iter().enumerate() {
            let (weight, color) = if index == usize::from(stopwatch) { (600, 0xff0a0c10) } else { (500, 0xffb8c0cb) };
            self.text_at(title, segs[index], 10.5, weight, color, 0.5);
        }
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, crate::layout::a1_close(w));

        let stage = crate::layout::a1_stage(w, h);
        self.a1_stage(stage);
        let detail = p.timer.as_ref();
        let clock = detail.map(|d| d.expanded_value.as_str()).unwrap_or(&p.value);
        let clock_sz = if clock.len() > 8 { 30. } else if clock.len() > 6 { 34. } else if clock.len() >= 5 { 42. } else { 50. };
        if s.timer_mono {
            self.text_mono(clock, Rect::new(stage.x, stage.y + 9., stage.w, 60.), clock_sz, 600, A1_INK, 0.5);
        } else {
            self.text_at(clock, Rect::new(stage.x, stage.y + 9., stage.w, 60.), clock_sz, 600, A1_INK, 0.5);
        }
        let subtitle = if p.subtitle.trim().is_empty() { detail.map(|d| d.label.as_str()).unwrap_or("") } else { p.subtitle.as_str() };
        self.text_at(subtitle, Rect::new(stage.x + 8., stage.y + 70., stage.w - 16., 18.), 11., 400, A1_MUTED, 0.5);
        let track = Rect::new(stage.x + 14., stage.y + 89., stage.w - 28., 3.5);
        let frac = if detail.is_some_and(|d| d.indefinite) {
            -1.
        } else {
            p.progress.clamp(0., 1.)
        };
        self.a1_progress(track, frac, s.time_ms, s.animate && p.running);

        let state_label = if p.running {
            "进行中"
        } else if p.progress >= 0.999 {
            "已完成"
        } else {
            "已暂停"
        };
        let status_w = (self.text.measure_weighted(state_label, 11., 600) + 30.).max(62.);
        self.a1_status_pill(
            Rect::new(18., h - 40., status_w, 22.),
            state_label,
            A1_BLUE,
            p.running,
        );
        let primary = detail.map(|d| d.primary.as_str()).unwrap_or(if p.running { "暂停" } else { "继续" });
        for (id, r) in crate::layout::a1_timer_buttons(w, h) {
            if id == 30 {
                self.a1_white_button(s, id, r, primary);
            } else {
                self.a1_dark_button(s, id, r, if id == 31 { "重置" } else { "设置" });
            }
        }
    }

    fn a1_todo_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let pending = p.tasks.len();
        let title = if p.title.trim().is_empty() { "待办清单".to_owned() } else { p.title.clone() };
        let label = if pending > 0 { format!("{title} {pending} 项") } else { title };
        self.a1_header_pill(&label, 18., 100., A1Glyph::Todo, false, 10.);
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, crate::layout::a1_close(w));
        let stage = crate::layout::a1_todo_viewport(w, h);
        self.a1_stage(stage);
        match &s.todo_work.surface {
            crate::island_work::TodoSurface::Create => { self.a1_todo_create(s); return; }
            crate::island_work::TodoSurface::Snooze { id, .. } => { self.a1_todo_snooze(s, id); return; }
            crate::island_work::TodoSurface::List => {}
        }
        let new = crate::layout::a1_todo_new(w);
        self.a1_white_button(s, 80, new, "+ 新建");
        let total = p.tasks.len();
        if total == 0 {
            self.text_at("暂无待办事项", Rect::new(stage.x, stage.y + 30., stage.w, 24.), 14., 600, A1_INK, 0.5);
            self.text_at("点击右上角 + 新建", Rect::new(stage.x, stage.y + 54., stage.w, 18.), 11., 400, A1_MUTED, 0.5);
        } else {
            let max_scroll = crate::layout::a1_todo_max_scroll(h, total);
            let scroll = s.todo_scroll.clamp(0., max_scroll);
            self.clip(stage, 11., 1.);
            for (i, task) in p.tasks.iter().enumerate() {
                let row = crate::layout::a1_todo_row_rect(w, i, scroll);
                if row.y < stage.y + 11. || row.y + row.h > stage.y + stage.h { continue; }
                let completing = s.todo_work.mutation.as_ref().is_some_and(|m| m.id == task.id && m.error.is_none());
                let complete_rect = crate::layout::a1_todo_complete_hit(w, i, scroll, task.snooze);
                let hovered = s.hover == 1000 + i as i32;
                if hovered || s.pressed == 1000 + i as i32 { self.fill(complete_rect, 8., 0x18ffffff); }
                if task.snooze && (s.hover == crate::island_work::TODO_SNOOZE_BASE + i as i32 || s.pressed == crate::island_work::TODO_SNOOZE_BASE + i as i32) {
                    self.fill(crate::layout::a1_todo_time_hit(w, i, scroll), 8., 0x18ffffff);
                }
                if i + 1 < total { self.fill(Rect::new(row.x + 34., row.y + row.h - 0.5, row.w - 44., 0.6), 0.3, 0x18ffffff); }
                let ring_col = if task.color & 0xffffff != 0 { 0xff000000 | (task.color & 0xffffff) } else { A1_BLUE };
                let cx = row.x + 19.5;
                let cy = row.y + row.h / 2.;
                self.ring(cx, cy, 6.0, ring_col, 1.8);
                if hovered || completing {
                    self.line((cx - 3., cy), (cx - 0.8, cy + 2.6), A1_GREEN, 1.4);
                    self.line((cx - 0.8, cy + 2.6), (cx + 3.5, cy - 2.7), A1_GREEN, 1.4);
                }
                let text_w = (row.w - 132.).max(20.);
                let text = self.elided_line(&task.title, text_w, 12., 500);
                self.text_at(&text, Rect::new(row.x + 34., row.y + 6., text_w, 21.), 12., 500, if completing { A1_DIM } else { A1_INK }, 0.);
                let detail = self.elided_line(&task.detail, 78., 10., 500);
                let blue_ring = (task.color & 0xffffff) == 0 || ((task.color & 0xff) > 0xe0 && ((task.color >> 8) & 0xff) > 0x90);
                if blue_ring && task.detail.contains(':') {
                    let pw = (self.text.measure_weighted(&detail, 10., 600) + 16.).max(38.);
                    let pill = Rect::new(row.x + row.w - 18. - pw, row.y + 4., pw, 21.);
                    self.fill(pill, 10.5, 0x332e9fe8);
                    self.text_at(&detail, pill, 10., 600, A1_BLUE, 0.5);
                } else {
                    self.text_at(&detail, Rect::new(row.x + row.w - 96., row.y + 6., 78., 19.), 10., 500, A1_MUTED, 1.);
                }
            }
            self.canvas.pop_layer();
            if max_scroll > 0.5 {
                let track_h = (stage.h - 12.).max(14.);
                let ratio = (stage.h / (stage.h + max_scroll)).clamp(0.18, 0.9);
                let thumb_h = (track_h * ratio).max(18.);
                let thumb_y = stage.y + 6. + (track_h - thumb_h) * (scroll / max_scroll);
                self.fill(Rect::new(stage.x + stage.w - 5., thumb_y, 2.5, thumb_h), 1.25, 0x5affffff);
            }
        }
        self.a1_todo_footer(s, p);
    }
    fn a1_todo_footer(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        let now = Instant::now();
        if let Some(error) = s.todo_work.mutation.as_ref().and_then(|m| m.error.as_deref()) {
            let error = self.elided_line(&format!("撤销失败：{error}"), 212., 10.5, 500);
            self.text_at(&error, Rect::new(18., h - 33., 212., 20.), 10.5, 500, A1_ORANGE, 0.);
            self.a1_dark_button(s, crate::island_work::TODO_RETRY, crate::layout::a1_todo_retry(w, h), "管理");
        } else if let Some(mutation) = s.todo_work.mutation.as_ref().filter(|m| m.may_undo(&s.todos, now)) {
            let prefix = match mutation.action { crate::island_work::TodoAction::Complete => "已勾掉", crate::island_work::TodoAction::Snooze => "已延后" };
            let text = self.elided_line(&format!("{prefix}「{}」", mutation.before.title), 148., 11., 500);
            self.text_at(&text, Rect::new(18., h - 33., 148., 20.), 11., 500, A1_GREEN, 0.);
            self.a1_dark_button(s, crate::island_work::TODO_UNDO, crate::layout::a1_todo_undo(w, h), "撤销");
        } else if let Some((text, _)) = s.todo_work.feedback.as_ref().filter(|(_, until)| *until > now) {
            let text = self.elided_line(text, 310., 10.5, 500);
            self.text_at(&text, Rect::new(18., h - 33., 310., 20.), 10.5, 500, A1_ORANGE, 0.);
        } else {
            let done = p.completed.min(p.total_items.max(p.completed));
            let total_items = p.total_items.max(p.completed);
            let footer_text = if total_items > 0 { format!("{done} / {total_items} 已完成") } else { format!("{} 项待办", p.tasks.len()) };
            self.text_at(&footer_text, Rect::new(18., h - 33., 150., 20.), 11., 500, A1_MUTED, 0.);
        }
        self.a1_dark_button(s, 7, crate::layout::a1_todo_footer(w, h), "管理待办清单");
    }
    fn a1_todo_create(&mut self, s: &Scene<'_>) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        let stage = crate::layout::a1_todo_viewport(w, h);
        self.text_at("从剪贴板记下一件事", Rect::new(stage.x + 16., stage.y + 10., stage.w - 32., 22.), 13., 600, A1_INK, 0.);
        if let Some(preview) = &s.todo_work.preview {
            let raw = self.elided_line(&format!("「{}」", preview.raw), stage.w - 32., 10.5, 400);
            self.text_at(&raw, Rect::new(stage.x + 16., stage.y + 36., stage.w - 32., 18.), 10.5, 400, A1_MUTED, 0.);
            if let Some(draft) = &preview.draft {
                let title = self.elided_line(&format!("标题：{}", draft.title), 210., 11., 500);
                self.text_at(&title, Rect::new(stage.x + 16., stage.y + 62., 210., 20.), 11., 500, A1_INK, 0.);
                self.text_at(&format!("提醒：{} {}", draft.date, draft.time), Rect::new(stage.x + 218., stage.y + 62., 172., 20.), 10., 500, A1_BLUE, 1.);
            }
            if let Some(message) = &preview.message {
                let message = self.elided_line(message, stage.w - 32., 10.5, 500);
                self.text_at(&message, Rect::new(stage.x + 16., stage.y + 62., stage.w - 32., 20.), 10.5, 500, A1_ORANGE, 0.);
            }
        } else {
            self.text_at("不会自动读取剪贴板，也不会在岛内打开输入法", Rect::new(stage.x + 16., stage.y + 46., stage.w - 32., 20.), 11., 400, A1_MUTED, 0.);
        }
        self.a1_dark_button(s, crate::island_work::TODO_PASTE, crate::layout::a1_todo_paste(w, h), "粘贴并预览");
        self.a1_dark_button(s, crate::island_work::TODO_EDIT, crate::layout::a1_todo_edit(w, h), "完整编辑");
        self.a1_dark_button(s, crate::island_work::TODO_BACK, crate::layout::a1_todo_back(w, h), "返回");
        self.text_at("支持：N分钟后 / 明天H:mm / 日期时间", Rect::new(96., h - 36., 205., 20.), 10., 400, A1_DIM, 0.);
        let ready = s.todo_work.preview.as_ref().is_some_and(|p| p.draft.is_some() && !p.busy);
        self.a1_white_button(s, crate::island_work::TODO_CREATE, crate::layout::a1_todo_create(w, h), if ready { "创建提醒" } else if s.todo_work.preview.as_ref().is_some_and(|p| p.busy) { "保存中" } else { "请先预览" });
    }
    fn a1_todo_snooze(&mut self, s: &Scene<'_>, id: &str) {
        let (w, h) = (s.layout.card.w, s.layout.card.h);
        let stage = crate::layout::a1_todo_viewport(w, h);
        let title = s.todos.iter().find(|todo| todo.id == id).map(|todo| todo.title.as_str()).unwrap_or("此待办已更新");
        self.text_at("稍后提醒", Rect::new(stage.x + 16., stage.y + 8., 100., 20.), 12., 600, A1_INK, 0.);
        let title = self.elided_line(title, stage.w - 140., 11., 500);
        self.text_at(&title, Rect::new(stage.x + 100., stage.y + 8., stage.w - 116., 20.), 11., 500, A1_MUTED, 1.);
        for (id, rect) in crate::layout::a1_todo_snooze_options(w, h) {
            self.a1_dark_button(s, id, rect, match id { 1110 => "10 分钟后", 1111 => "1 小时后", _ => "明天 09:00" });
        }
        self.a1_dark_button(s, crate::island_work::TODO_BACK, crate::layout::a1_todo_back(w, h), "返回");
        self.text_at("仅调整本次提醒；每日 / 无提醒 / 已过期请管理", Rect::new(96., h - 36., 230., 20.), 10., 400, A1_DIM, 0.);
    }
    /// The queue layer. Two shapes only: a real list when a provider returned one,
    /// otherwise a single empty state. There is no third "explaining" state — the
    /// old card stacked a sub-heading, two centred paragraphs, a white button and a
    /// reviewer footnote, which is why it read as clutter instead of a queue.
    fn music_queue_expanded(&mut self, s: &Scene<'_>) {
        let g = crate::island_work::music_queue_geometry();
        let q = s.music_queue;
        self.a1_header_pill("播放队列", 18., 100., A1Glyph::Plugin, false, 12.);
        self.a1_dark_button(s, crate::island_work::MUSIC_QUEUE_BACK, g.back, "返回");
        self.a1_stage(g.viewport);
        if q.status == crate::island_work::MusicQueueStatus::Ready && !q.items.is_empty() {
            self.a1_queue_rows(s, &g, q);
        } else {
            self.a1_queue_empty(s, &g, q);
        }
        // The only action on the card. Disabled, not hidden, when there is no
        // source to open: the slot keeps its place so the layout never jumps.
        let has_source = !q.source_id.is_empty();
        if has_source {
            self.a1_white_button(s, crate::island_work::MUSIC_QUEUE_OPEN, g.open, "打开播放器");
        } else {
            self.fill(g.open, g.open.h / 2., 0x24ffffff);
            self.text_at("打开播放器", Rect::new(g.open.x + 7., g.open.y + 3., g.open.w - 14., g.open.h - 6.), 11.5, 600, A1_DIM, 0.5);
        }
    }
    /// Empty state: one line of copy, vertically centred in the stage. Nothing else.
    fn a1_queue_empty(&mut self, s: &Scene<'_>, g: &crate::island_work::QueueGeometry, q: &crate::island_work::MusicQueue) {
        let mid = g.viewport.y + g.viewport.h / 2.;
        let line = if q.message.is_some() { "打开播放器失败，请重试" } else { "此播放器不提供播放队列" };
        self.text_at(line, Rect::new(g.viewport.x, mid - 11., g.viewport.w, 22.), 13., 600, A1_INK, 0.5);
        if let Some(message) = q.message.as_deref() {
            let message = self.elided_line(message, g.viewport.w - 48., 10.5, 400);
            self.text_at(&message, Rect::new(g.viewport.x + 24., mid + 13., g.viewport.w - 48., 18.), 10.5, 400, A1_ORANGE, 0.5);
        } else {
            self.text_at("请在播放器里查看接下来播放", Rect::new(g.viewport.x, mid + 13., g.viewport.w, 18.), 10.5, 400, A1_MUTED, 0.5);
        }
        let _ = s;
    }
    /// Real rows only. The current track is marked with an accent bar and full ink;
    /// every other row stays muted, so the list has one focal point.
    fn a1_queue_rows(&mut self, s: &Scene<'_>, g: &crate::island_work::QueueGeometry, q: &crate::island_work::MusicQueue) {
        let scroll = q.scroll.clamp(0., crate::island_work::music_queue_max_scroll(q.items.len()));
        self.clip(g.viewport, 11., 1.);
        for i in crate::island_work::music_queue_visible_rows(scroll) {
            let Some(item) = q.items.get(i) else { break };
            let row = crate::island_work::music_queue_row(i, scroll);
            if item.current {
                self.fill(Rect::new(row.x + 6., row.y + 6., 3., row.h - 12.), 1.5, A1_BLUE);
            }
            let title_x = row.x + 22.;
            let title_w = (row.w - if item.current { 112. } else { 44. }).max(40.);
            let title = self.elided_line(&item.title, title_w, 12.5, if item.current { 600 } else { 500 });
            self.text_at(&title, Rect::new(title_x, row.y + 5., title_w, 18.), 12.5, if item.current { 600 } else { 500 }, if item.current { A1_INK } else { 0xffe1e5ea }, 0.);
            let artist = self.elided_line(&item.artist, title_w, 10.5, 400);
            self.text_at(&artist, Rect::new(title_x, row.y + 23., title_w, 16.), 10.5, 400, A1_MUTED, 0.);
            if item.current {
                self.text_at("正在播放", Rect::new(row.x + row.w - 88., row.y + 13., 70., 18.), 10., 600, A1_BLUE, 1.);
            }
        }
        self.canvas.pop_layer();
        let max = crate::island_work::music_queue_max_scroll(q.items.len());
        if max > 0.5 {
            let track_h = (g.viewport.h - 12.).max(14.);
            let ratio = (g.viewport.h / (g.viewport.h + max)).clamp(0.18, 0.9);
            let thumb_h = (track_h * ratio).max(18.);
            let thumb_y = g.viewport.y + 6. + (track_h - thumb_h) * (scroll / max);
            self.fill(Rect::new(g.viewport.x + g.viewport.w - 5., thumb_y, 2.5, thumb_h), 1.25, 0x5affffff);
        }
        let _ = s;
    }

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
        self.a1_header_pill(&title, 18., 111., A1Glyph::Update, false, 10.);
        let source = match p.source.to_ascii_lowercase().as_str() {
            "gitcode" => "GitCode 源".to_owned(),
            "github" => "GitHub 源".to_owned(),
            "gitee" => "Gitee 源".to_owned(),
            "" => String::new(),
            other => format!("{other} 源"),
        };
        let close = crate::layout::a1_close(w);
        if !source.is_empty() {
            let tw = self.text.measure_weighted(&source, 10.5, 500);
            let sr = Rect::new(close.x - 8. - (tw + 24.).max(54.), 15., (tw + 24.).max(54.), 30.);
            self.fill(sr, 15., A1_PILL_DARK);
            self.text_at(&source, Rect::new(sr.x + 12., sr.y + 5., sr.w - 24., 20.), 10.5, 500, 0xffc6ccd6, 0.5);
        }
        self.a1_close_button(s, 51, close);

        let stage = crate::layout::a1_stage(w, h);
        self.a1_stage(stage);
        let has_percent = !p.value.trim().is_empty();
        let percent = if has_percent {
            p.value.clone()
        } else if matches!(s.update_phase, "downloading" | "ready" | "completed") && p.progress >= 0. {
            format!("{:.0}%", p.progress.clamp(0., 1.) * 100.)
        } else {
            "—".into()
        };
        self.text_at(&percent, Rect::new(stage.x + 16., stage.y + 7., 190., 48.), 29., 600, A1_INK, 0.);
        let mut right = String::new();
        if !p.speed.trim().is_empty() {
            right.push_str(p.speed.trim());
        }
        if !p.received.trim().is_empty() {
            if !right.is_empty() {
                right.push_str("   ");
            }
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
            let line = self.elided_line(&right, (stage.w - 220.).max(70.), 10.5, 500);
            self.text_at(&line, Rect::new(stage.x + 190., stage.y + 28., stage.w - 206., 16.), 10.5, 500, A1_MUTED, 1.);
        }
        let track = Rect::new(stage.x + 14., stage.y + 61., stage.w - 28., 3.5);
        self.a1_progress(track, p.progress, s.time_ms, s.animate && p.running);
        let note = if !p.note.trim().is_empty() { p.note.as_str() } else { p.subtitle.as_str() };
        let note = self.elided_line(note, stage.w - 32., 10.5, 400);
        self.text_at(&note, Rect::new(stage.x + 16., stage.y + 78., stage.w - 32., 18.), 10.5, 400, A1_MUTED, 0.);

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
            "available" => "可更新",
            _ => "更新",
        };
        let status_w = (self.text.measure_weighted(phase_label, 11., 600) + 30.).max(62.);
        self.a1_status_pill(
            Rect::new(18., h - 40., status_w, 22.),
            phase_label,
            if p.running { A1_BLUE } else { A1_GREEN },
            p.running,
        );
        if let Some(action) = p.tasks.first() {
            self.a1_white_button(s, 50, crate::layout::a1_update_primary(w, h), &action.title);
        }
        if let Some((id, rect, label)) = crate::layout::a1_update_secondary(w, h, s.update_phase) {
            self.a1_dark_button(s, id, rect, label);
        }
    }

    fn a1_plugin_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let title = if p.title.trim().is_empty() { "插件" } else { p.title.as_str() };
        self.a1_header_pill(title, 18., 95., A1Glyph::Plugin, true, 10.);
        let close = crate::layout::a1_close(w);
        if !p.badge.trim().is_empty() {
            let tw = self.text.measure_weighted(&p.badge, 10.5, 500);
            let br = Rect::new(close.x - 8. - (tw + 24.).max(54.), 15., (tw + 24.).max(54.), 30.);
            self.fill(br, 15., A1_PILL_DARK);
            self.text_at(&p.badge, Rect::new(br.x + 12., br.y + 5., br.w - 24., 20.), 10.5, 500, 0xffc6ccd6, 0.5);
        }
        self.a1_close_button(s, crate::layout::ACTIVITY_CLOSE, close);

        let stage = crate::layout::a1_stage(w, h);
        self.a1_stage(stage);
        let metrics: Vec<_> = p.blocks.iter().filter(|b| b.kind == "metric").take(2).collect();
        if metrics.is_empty() {
            self.text_at(&p.value, Rect::new(stage.x + 10., stage.y + 10., stage.w - 20., 40.), 28., 600, A1_INK, 0.);
        } else {
            let col_w = (stage.w - 42.) / 2.;
            for (i, block) in metrics.iter().enumerate() {
                let x = stage.x + 16. + i as f64 * (col_w + 14.);
                let tint = if i == 0 { A1_GREEN } else { A1_BLUE };
                let text = self.elided_line(&block.text, col_w, 19., 600);
                self.text_at(&text, Rect::new(x, stage.y + 7., col_w, 31.), 19., 600, tint, 0.);
                let label = self.elided_line(&block.label, col_w, 10., 500);
                self.text_at(&label, Rect::new(x, stage.y + 32., col_w, 16.), 10., 500, A1_MUTED, 0.);
            }
        }
        self.fill(Rect::new(stage.x + 10., stage.y + 53., stage.w - 20., 0.7), 0.35, 0x1affffff);
        let mut y = stage.y + 56.;
        if let Some(block) = p.blocks.iter().find(|b| b.kind == "progress") {
            let label = self.elided_line(&block.label, stage.w - 160., 10.5, 500);
            self.text_at(&label, Rect::new(stage.x + 16., y, stage.w - 160., 18.), 10.5, 500, A1_INK, 0.);
            let value = self.elided_line(&block.text, 130., 10., 500);
            self.text_at(&value, Rect::new(stage.x + stage.w - 140., y + 1., 130., 17.), 10., 500, A1_MUTED, 1.);
            y += 20.;
            self.a1_progress(Rect::new(stage.x + 14., y, stage.w - 28., 3.5), block.value, s.time_ms, s.animate);
            y += 10.;
        }
        for block in p.blocks.iter().filter(|b| b.kind == "text").take(1) {
            let text = self.elided_line(&block.text, stage.w - 32., 10., 400);
            self.text_at(&text, Rect::new(stage.x + 16., y.max(stage.y + 78.), stage.w - 32., 18.), 10., 400, A1_MUTED, 0.);
        }
        let footer = if p.subtitle.trim().is_empty() { "本地插件 · 数据来自插件自身" } else { p.subtitle.as_str() };
        self.text_at(footer, Rect::new(18., h - 39., w - 160., 20.), 10., 500, A1_MUTED, 0.);
        let refresh = crate::layout::a1_plugin_refresh(w, h);
        self.a1_white_button(s, 81, refresh, "立即刷新");
    }

    fn a1_resident_expanded(&mut self, s: &Scene<'_>) {
        let v = s.resident;
        let w = s.layout.card.w;
        let h = s.layout.card.h;
        let clock = if v.clock.is_empty() { &v.label } else { &v.clock };
        let clock_w = self.text.measure_weighted(clock, 24., 600);
        self.text_at(clock, Rect::new(21., 9., (clock_w + 8.).max(80.), 34.), 24., 600, A1_INK, 0.);
        let st = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
        let week = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][(st.wDayOfWeek as usize).min(6)];
        let date = format!("{}月{}日 {}", st.wMonth, st.wDay, week);
        self.text_at(&date, Rect::new(21. + clock_w + 10., 21., 150., 18.), 10.5, 500, A1_MUTED, 0.);
        self.a1_close_button(s, crate::resident::COLLAPSE, crate::layout::a1_close(w));

        let well = crate::layout::a1_stage(w, h);
        self.a1_stage(well);
        let gap = 8.;
        let metric_w = (well.w - 32. - gap) / 2.;
        for (i, (label, value, tint)) in [
            ("CPU", v.cpu.as_str(), A1_BLUE),
            ("内存", v.memory.as_str(), A1_PURPLE),
        ].into_iter().enumerate() {
            let r = Rect::new(well.x + 16. + i as f64 * (metric_w + gap), well.y + 12., metric_w, 38.);
            self.fill(r, 10., A1_STAGE);
            self.text_at(label, Rect::new(r.x + 12., r.y + 3., 60., 22.), 12., 500, A1_MUTED, 0.);
            self.text_at(value, Rect::new(r.x + r.w - 92., r.y + 3., 80., 22.), 13., 600, tint, 1.);
            self.fill(Rect::new(r.x + 12., r.y + 29., r.w - 24., 4.), 2., A1_TRACK);
            if let Ok(percent) = value.trim().trim_end_matches('%').parse::<f64>() {
                self.fill(Rect::new(r.x + 12., r.y + 29., (r.w - 24.) * (percent / 100.).clamp(0., 1.), 4.), 2., tint);
            }
        }
        for (id, r, label) in crate::layout::a1_resident_buttons(w) {
            if id == crate::resident::FOCUS {
                self.a1_white_button(s, id, r, label);
            } else {
                self.a1_dark_button(s, id, r, label);
            }
        }
        let panel = Rect::new(well.x + 16., well.y + 56., well.w - 32., well.h - 56.);
        if panel.h > 8. {
            for (i, row) in v.devices.iter().take(2).enumerate() {
                let y = panel.y + i as f64 * 18.;
                let icon = Rect::new(panel.x + 12., y + 4., 16., 16.);
                if i == 0 {
                    self.headphones(icon, 0xffd7dce4);
                } else {
                    let body = Rect::new(icon.x + 4., icon.y + 2., 8., 12.);
                    self.outline(body, 4., 0xffd7dce4, 1.2);
                    self.line((icon.x + 8., icon.y + 4.), (icon.x + 8., icon.y + 8.), 0xffd7dce4, 1.);
                }
                let name = self.elided_line(&row.name, panel.w - 90., 12., 500);
                self.text_at(&name, Rect::new(panel.x + 36., y + 2., panel.w - 100., 20.), 12., 500, A1_INK, 0.);
                self.text_at(&row.battery, Rect::new(panel.x + panel.w - 60., y + 2., 48., 20.), 11., 600, A1_GREEN, 1.);
            }
            if v.devices.len() > 2 {
                self.text_at(
                    &format!("另有 {} 台已连接设备", v.devices.len() - 2 + v.more_devices),
                    Rect::new(panel.x + 12., panel.y + 36., panel.w - 24., 14.),
                    9.5,
                    400,
                    A1_DIM,
                    0.,
                );
            }
        }
    }

    fn a1_panel_compact(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        let c = s.layout.capsule;
        let cy = c.y + c.h / 2.;
        match p.kind {
            1 => {
                let frac = p.progress.clamp(0., 1.);
                if frac > 0.001 {
                    self.clip(c, c.h / 2., 1.);
                    let grad = Gradient::new_linear((c.x, c.y), (c.x + c.w * frac, c.y)).with_stops([
                        (0., color(0xF0092B4E)),
                        (1., color(0xE627566F)),
                    ]);
                    self.canvas.fill(
                        Fill::NonZero,
                        Affine::IDENTITY,
                        &grad,
                        None,
                        &RoundedRect::from_rect(vr(Rect::new(c.x, c.y, c.w * frac, c.h)), 0.),
                    );
                    self.canvas.pop_layer();
                }
                self.a1_glyph(A1Glyph::Timer, Rect::new(c.x + 22., cy - 7., 14., 14.), 0xffeaf7ff);
                let title = self.elided_line(&p.title, (c.w - 172.).max(20.), 12., 600);
                self.text_at(&title, Rect::new(c.x + 43., c.y, c.w - 164., c.h), 12., 600, A1_INK, 0.);
                self.text_at(&p.value, Rect::new(c.x + c.w - 88., c.y, 78., c.h), 13., 600, 0xffffffff, 1.);
            }
            2 => {
                self.ring(c.x + 22., cy, 6.2, A1_BLUE, 1.8);
                self.fill(Rect::new(c.x + 19.5, cy - 2.5, 5., 5.), 2.5, A1_BLUE);
                let source = p.tasks.first().map(|t| t.title.as_str()).unwrap_or(&p.title);
                let title = self.elided_line(source, (c.w - 154.).max(20.), 11.5, 600);
                self.text_at(&title, Rect::new(c.x + 39., c.y, c.w - 146., c.h), 11.5, 600, A1_INK, 0.);
                let done = p.completed;
                let total = p.total_items.max(done);
                let badge = if total > 0 { format!("{done} / {total}") } else { format!("{} 项", p.tasks.len()) };
                let tw = self.text.measure_weighted(&badge, 11.5, 600);
                let br = Rect::new(c.x + c.w - 14. - (tw + 22.), cy - 11., tw + 22., 22.);
                self.fill(br, 11., 0x332e9fe8);
                self.text_at(&badge, Rect::new(br.x + 11., br.y + 3., br.w - 22., 16.), 11.5, 600, 0xff8bdaff, 0.5);
            }
            3 => {
                let accent = if p.running { A1_BLUE } else { A1_GREEN };
                self.a1_ring(c.x + 22., cy, 8., p.progress, s.time_ms, s.animate && p.running, accent);
                let title = self.elided_line(&p.title, (c.w - 110.).max(20.), 12.5, 600);
                self.text_at(&title, Rect::new(c.x + 40., c.y, c.w - 108., c.h), 12.5, 600, A1_INK, 0.);
                if !p.value.is_empty() {
                    self.text_at(&p.value, Rect::new(c.x + c.w - 74., c.y, 62., c.h), 12.5, 600, A1_BLUE, 1.);
                }
            }
            _ => {
                self.a1_glyph(A1Glyph::Plugin, Rect::new(c.x + 14., cy - 7., 14., 14.), A1_BLUE);
                let title = self.elided_line(&p.title, (c.w - 150.).max(20.), 12.5, 600);
                self.text_at(&title, Rect::new(c.x + 36., c.y, c.w - 146., c.h), 12.5, 600, A1_INK, 0.);
                let metrics: Vec<_> = p.blocks.iter().filter(|b| b.kind == "metric").take(2).collect();
                let mut right = 6.;
                for (i, block) in metrics.iter().enumerate().rev() {
                    let text = self.elided_line(&block.text, 64., 13., 600);
                    let tw = self.text.measure_weighted(&text, 13., 600);
                    let x = c.x + c.w - right - tw;
                    self.text_at(&text, Rect::new(x, c.y, tw, c.h), 13., 600, if i == 0 { A1_GREEN } else { A1_BLUE }, 0.);
                    right += tw + 12.;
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
                let total = 11. + 9. + clock_w;
                let start = c.x + (c.w - total).max(12.) / 2.;
                let toggle = Rect::new(start, cy - 3.5, 11., 7.);
                self.fill(toggle, 3.5, A1_BLUE);
                self.fill(Rect::new(toggle.x + 2., toggle.y + 1.75, 3.5, 3.5), 1.75, 0xff07161f);
                self.text_at(clock, Rect::new(toggle.x + 20., c.y, clock_w + 4., c.h), 14., 600, A1_INK, 0.);
            }
            crate::resident::Page::System => {
                let cpu = format!("CPU {}", v.cpu);
                let mem = format!("内存 {}", v.memory);
                let cpu_w = self.text.measure_weighted(&cpu, 12., 600);
                let mem_w = self.text.measure_weighted(&mem, 12., 600);
                let total = 14. + 10. + cpu_w + 13. + 1. + 13. + mem_w;
                let start = c.x + (c.w - total).max(12.) / 2.;
                let icon = Rect::new(start, cy - 5.5, 11., 11.);
                self.outline(icon, 1.5, 0xffd7dce4, 1.1);
                for i in 0..3 {
                    let o = 2.2 + i as f64 * 3.2;
                    self.line((icon.x + o, icon.y - 1.5), (icon.x + o, icon.y), 0xffd7dce4, 0.9);
                    self.line((icon.x + o, icon.y + icon.h), (icon.x + o, icon.y + icon.h + 1.5), 0xffd7dce4, 0.9);
                    self.line((icon.x - 1.5, icon.y + o), (icon.x, icon.y + o), 0xffd7dce4, 0.9);
                    self.line((icon.x + icon.w, icon.y + o), (icon.x + icon.w + 1.5, icon.y + o), 0xffd7dce4, 0.9);
                }
                let cpu_x = start + 24.;
                self.text_at(&cpu, Rect::new(cpu_x, c.y, cpu_w + 4., c.h), 12., 600, A1_BLUE, 0.);
                let sep_x = cpu_x + cpu_w + 13.;
                self.fill(Rect::new(sep_x, cy - 8., 1., 16.), 0.5, 0x66ffffff);
                self.text_at(&mem, Rect::new(sep_x + 14., c.y, mem_w + 4., c.h), 12., 600, A1_PURPLE, 0.);
            }
            crate::resident::Page::Device(_) => {
                self.headphones(Rect::new(c.x + 13., cy - 8., 16., 16.), 0xffd7dce4);
                let name = self.elided_line(&v.label, c.w - 96., 12.5, 500);
                self.text_at(&name, Rect::new(c.x + 36., c.y, c.w - 94., c.h), 12.5, 500, A1_INK, 0.);
                self.text_at(&v.battery, Rect::new(c.x + c.w - 54., c.y, 42., c.h), 11.5, 600, A1_GREEN, 1.);
            }
        }
    }

    fn a1_ring(&mut self, x: f64, y: f64, radius: f64, progress: f64, time: f64, animate: bool, accent: u32) {
        self.ring(x, y, radius, A1_TRACK, 2.6);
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
