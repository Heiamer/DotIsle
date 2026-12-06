//! macOS27 card-size layouts for the two existing solid materials.
use crate::{
    apple_desktop::{self, CardExtras},
    draw::{self, Icon, rect},
    model::{Action, Model, Page},
    views::ViewState,
    widgets::Ui,
};
use dotisle_domain::{
    desktop_widgets::{Date, Kind, Metrics, Placement, Size},
    todos::{Now, Todo},
    widget_config,
};
use serde_json::Value;
use vello::{
    kurbo::{Affine, BezPath, Rect, RoundedRect, Stroke},
    peniko::Fill,
};

const BLUE: u32 = 0x0091FF;
const GREEN: u32 = 0x30D158;
const ORANGE: u32 = 0xFF9230;
const RED: u32 = 0xFF4245;
const PURPLE: u32 = 0xDB34F2;
const FONT: &str = "Noto Sans SC";
const DAYS: [&str; 7] = ["一", "二", "三", "四", "五", "六", "日"];

pub(crate) fn supports(
    p: &Placement,
    bounds: Rect,
    state: &ViewState,
    extras: &CardExtras<'_>,
) -> bool {
    p.kind != Kind::Plugin
        && bounds.width() >= 120. && bounds.height() >= 120.
        && state.editor.is_none()
        && extras.note_edit.is_none()
        && !(p.kind == Kind::AppFolder && p.config.caption.trim() == "9")
}

pub(crate) fn standard_bounds(size: Size, w: f64, h: f64) -> bool {
    let (width, height) = size.dimensions();
    (w - width).abs() < 1. && (h - height).abs() < 1.
}

struct Card<'a, 'b> {
    ui: &'a mut Ui<'b>,
    dark: bool,
    bounds: Rect,
    pad: f64,
    ink: u32,
    secondary: u32,
    muted: u32,
    track: u32,
    accent: u32,
}

impl Card<'_, '_> {
    fn width(&self) -> f64 {
        self.bounds.width() - 2. * self.pad
    }

    fn text(&mut self, value: &str, x: f64, y: f64, width: f64, size: f32, weight: u16, ink: u32) {
        self.ui
            .text
            .draw_face_fixed(self.ui.scene, FONT, value, x, y, size, ink, weight, width);
    }

    fn label(&mut self, value: &str, y: f64, size: f32) {
        self.text(value, self.pad, y, self.width(), size, 600, self.ink);
    }

    fn footer(&mut self, value: &str, y: f64) {
        self.text(value, self.pad, y, self.width(), 11., 400, self.secondary);
    }

    fn aligned(&mut self, value: &str, r: Rect, size: f32, weight: u16, ink: u32, align: f64) {
        let width = self
            .ui
            .text
            .face_width(FONT, value, size, weight)
            .min(r.width());
        self.text(
            value,
            r.x0 + (r.width() - width) * align,
            r.y0,
            width + 0.75,
            size,
            weight,
            ink,
        );
    }

    fn bar(&mut self, r: Rect, fraction: f64, tint: u32) {
        let radius = (r.height() / 2.).min(6.);
        fill(self.ui, r, radius, self.track);
        let width = r.width() * fraction.clamp(0., 1.);
        if width > 0. {
            fill(self.ui, rect(r.x0, r.y0, width, r.height()), radius, tint);
        }
    }
}

pub(crate) fn render(
    ui: &mut Ui,
    model: &Model,
    placement: &Placement,
    bounds: Rect,
    state: &ViewState,
    extras: &CardExtras<'_>,
    dark: bool,
) {
    let p = placement;
    let base = if dark { 0x1E1F20 } else { 0xFFFFFF };
    let opacity = extras.appearance.opacity.clamp(0.15, 1.);
    let rim = if dark { 0x14FFFFFF } else { 0x1A000000 };
    let shadow = if dark { 0x59000000 } else { 0x14000000 };
    if let Some((_, count)) = extras.stack_info.filter(|(_, count)| *count > 1) {
        allegro::stack::paint_stack_depth_layers(
            ui.scene,
            allegro::snap::Rect2D::new(0., 0., bounds.width(), bounds.height()),
            count,
            dark,
        );
    }
    ui.scene.draw_blurred_rounded_rect(
        Affine::IDENTITY,
        rect(bounds.x0, bounds.y0 + 1., bounds.width(), bounds.height()),
        draw::alpha(0, ((shadow >> 24) as f32 / 255.) * opacity),
        24.,
        1.5,
    );
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        draw::alpha(base, opacity),
        None,
        &RoundedRect::from_rect(bounds, 24.),
    );
    ui.scene.stroke(
        &Stroke::new(1.),
        Affine::IDENTITY,
        paint(rim),
        None,
        &RoundedRect::from_rect(bounds.inflate(-0.5, -0.5), 23.5),
    );

    let mut card = Card {
        ui,
        bounds,
        dark,
        pad: if p.size == Size::Small { 17. } else { 21. },
        ink: if dark { 0xD9FFFFFF } else { 0xD9000000 },
        secondary: if dark { 0x8CFFFFFF } else { 0x80000000 },
        muted: if dark { 0x40FFFFFF } else { 0x42000000 },
        track: if dark { 0x1AFFFFFF } else { 0x1A000000 },
        accent: extras.appearance.accent.unwrap_or(BLUE),
    };
    let date = crate::desktop_cards::date();
    let data = &model.native_state["widgetData"][&p.id];
    let stats = &model.native_state["widgetData"]["focusStats"];
    let metrics: Metrics =
        serde_json::from_value(model.native_state["systemMetrics"].clone()).unwrap_or_default();
    let title = if p.config.title.is_empty() {
        kind_label(p.kind)
    } else {
        p.config.title.as_str()
    };
    if p.kind != Kind::Calendar && p.kind != Kind::Weather {
        card.label(title, card.pad, 13.);
    }
    match p.kind {
        Kind::Clock => clock(&mut card, date, p.size),
        Kind::Focus => focus(&mut card, model, stats),
        Kind::Music => music(&mut card, model, state),
        Kind::System => system(&mut card, &metrics, model),
        Kind::Battery => battery(&mut card, &metrics),
        Kind::FocusStats => week(&mut card, stats, true),
        Kind::ScreenTime => week(&mut card, &model.native_state["screenTime"], false),
        Kind::Todos => todos(&mut card, model, date, state),
        Kind::Today => today(&mut card, model, date),
        Kind::Calendar => calendar(&mut card, model, date),
        Kind::ActivityRings => activity(&mut card, model, stats, date),
        Kind::AnalogClock => analog(&mut card, date),
        Kind::Note => note(&mut card, p),
        Kind::Anniversary => anniversary(&mut card, p, date),
        Kind::Schedule => schedule(&mut card, p, date),
        Kind::Storage => storage(&mut card, data),
        Kind::WorldClock => world(&mut card, data, date),
        Kind::Weather => weather(&mut card, p, data),
        Kind::Wireless => wireless(&mut card, &metrics),
        Kind::Dropzone => dropzone(&mut card, p, extras),
        Kind::SystemPro => pro(&mut card, &metrics, extras),
        Kind::Launcher | Kind::AppFolder => launchers(&mut card, p, extras),
        Kind::QuickDock => dock(&mut card, model, date),
        Kind::Quote => quote(&mut card, p, extras.quote_index),
        Kind::PhotoFrame => photo(&mut card, p, date, extras),
        Kind::Plugin => unreachable!("plugin layouts are supplied by the plugin renderer"),
    }
    if let Some((index, count)) = extras.stack_info.filter(|(_, count)| *count > 1) {
        stack_chrome(&mut card, &p.id, index, count);
    }
    if matches!(
        p.kind,
        Kind::Anniversary | Kind::Schedule | Kind::Weather | Kind::Storage | Kind::WorldClock
    ) || (p.kind == Kind::PhotoFrame && extras.photo_image.is_none())
    {
        card.ui.hit(
            rect(0., 36., bounds.width(), bounds.height() - 36.),
            "编辑组件内容",
            Action::WidgetConfigure(p.id.clone()),
            true,
        );
    }
}

fn kind_label(kind: Kind) -> &'static str {
    match kind {
        Kind::Clock | Kind::AnalogClock => "本地时间",
        Kind::Focus => "专注中",
        Kind::Todos => "今日待办",
        Kind::Music => "正在播放",
        Kind::System => "系统",
        Kind::Wireless => "无线设备",
        Kind::Anniversary => "纪念日",
        Kind::Today => "今日",
        Kind::Schedule => "下一日程",
        Kind::Dropzone => "暂存台",
        Kind::SystemPro => "性能",
        Kind::Quote => "今日一句",
        Kind::PhotoFrame => "相框",
        Kind::ActivityRings => "今日目标",
        Kind::AppFolder => "效率工具",
        _ => kind.label(),
    }
}

fn date_label(date: Date) -> String {
    format!("{}月{}日", date.month, date.day)
}

fn time_label(date: Date) -> String {
    format!("{:02}:{:02}", date.hour, date.minute)
}

fn weekday(date: Date) -> String {
    format!("周{}", DAYS[date.weekday()])
}

fn percent(value: Option<f64>) -> String {
    value
        .map(|value| format!("{value:.0}%"))
        .unwrap_or_else(|| "—".into())
}

fn clock(c: &mut Card<'_, '_>, date: Date, size: Size) {
    let small = size == Size::Small;
    let x = c.pad;
    let w = c.width();
    let minute = date.hour * 60 + date.minute;
    c.label(&time_label(date), x + 24., 34.);
    if !small {
        let half = if date.hour < 12 { "上午" } else { "下午" };
        c.aligned(
            &format!("{half} · {}", date_label(date)),
            rect(x + 120., 49., w - 120., 16.),
            13.,
            600,
            c.ink,
            1.,
        );
        c.aligned(
            &weekday(date),
            rect(x + 120., 68., w - 120., 14.),
            11.,
            400,
            c.secondary,
            1.,
        );
    }
    day_bars(
        c,
        rect(x, x + 72., w, if small { 48. } else { 40. }),
        minute,
    );
    let remain = 1440 - minute;
    let detail = if small {
        format!(
            "已过 {:.0}% · {} {}",
            f64::from(minute) / 14.4,
            date_label(date),
            weekday(date)
        )
    } else {
        format!(
            "已过 {} 小时 {} 分 · 剩余 {} 小时 {} 分",
            minute / 60,
            minute % 60,
            remain / 60,
            remain % 60
        )
    };
    c.footer(&detail, if small { 145. } else { 141. });
}

fn day_bars(c: &mut Card<'_, '_>, r: Rect, minute: u32) {
    // Reference hour profile, with the elapsed section derived from the local clock.
    const HEIGHTS: [f64; 24] = [
        0.30, 0.18, 0.15, 0.13, 0.17, 0.23, 0.31, 0.52, 0.74, 1., 0.80, 0.64, 0.53, 0.49, 0.58,
        0.64, 0.54, 0.48, 0.43, 0.52, 0.58, 0.48, 0.37, 0.24,
    ];
    let pitch = r.width() / HEIGHTS.len() as f64;
    for (i, amount) in HEIGHTS.into_iter().enumerate() {
        let h = r.height() * amount;
        let color = if (i as u32) * 60 < minute {
            c.accent
        } else {
            c.track
        };
        fill(
            c.ui,
            rect(r.x0 + i as f64 * pitch, r.y1 - h, pitch * 0.72, h),
            2.5,
            color,
        );
    }
}

fn focus(c: &mut Card<'_, '_>, model: &Model, stats: &Value) {
    let timer = model.current_timer();
    let value = timer
        .map(|t| t.clock())
        .filter(|v| !v.is_empty())
        .unwrap_or_else(|| "25:00".into());
    let rounds = timer
        .filter(|t| t.mode == "pomodoro")
        .map(|t| t.rounds.max(1))
        .unwrap_or(4);
    let round = timer.map(|t| t.round).unwrap_or(1);
    let progress = timer.map(|t| t.progress()).unwrap_or(0.);
    let x = c.pad;
    let w = c.width();
    c.label(&value, 45., 34.);
    c.aligned(
        &format!("第 {round} 轮 / {rounds}"),
        rect(x + 116., 48., w - 116., 16.),
        13.,
        600,
        c.ink,
        1.,
    );
    c.aligned(
        &format!(
            "今日累计 {} 分钟",
            stats["todayMs"].as_u64().unwrap_or_default() / 60_000
        ),
        rect(x + 116., 66., w - 116., 14.),
        11.,
        400,
        c.secondary,
        1.,
    );
    let slots = rounds.clamp(1, 8) as usize;
    let width = (w - 2. * (slots - 1) as f64) / slots as f64;
    let focus_s = timer.filter(|t| t.focus > 0).map_or(1500, |t| t.focus);
    let rest_s = timer.filter(|t| t.rest > 0).map_or(300, |t| t.rest);
    for i in 0..slots {
        let left = x + i as f64 * (width + 2.);
        let fill = if (i as u32) + 1 < round {
            1.
        } else if (i as u32) + 1 == round {
            progress
        } else {
            0.
        };
        c.bar(rect(left, 93., width, 12.), fill, ORANGE);
        c.text(
            &format!("{}:00", i as u64 * focus_s / 60),
            left,
            110.,
            width,
            10.,
            400,
            c.muted,
        );
    }
    c.aligned(
        &format!("{}:00", slots as u64 * focus_s / 60),
        rect(x + w - 55., 110., 55., 13.),
        10.,
        400,
        c.muted,
        1.,
    );
    c.footer(
        &format!("{} 分钟专注 · {} 分钟休息", focus_s / 60, rest_s / 60),
        131.,
    );
    let action = timer
        .map(|t| Action::Timer(t.id.clone(), t.primary_action()))
        .unwrap_or(Action::QuickFocus);
    c.ui.hit(rect(x, 43., w, 91.), "开始或暂停专注", action, true);
}

fn music(c: &mut Card<'_, '_>, model: &Model, state: &ViewState) {
    let x = c.pad;
    let w = c.width();
    let duration = model.snapshot["track"]["durationSeconds"]
        .as_f64()
        .unwrap_or(0.);
    let position = state.media_position.unwrap_or(0.);
    let progress = if duration > 0. {
        (position / duration).clamp(0., 1.)
    } else {
        0.
    };
    c.label(model.title(), 45., 15.);
    // Decorative waveform profile. Its fill, rather than the amplitude, represents playback progress.
    const WAVE: [f64; 32] = [
        0.56, 0.42, 0.52, 0.35, 0.62, 0.90, 0.74, 0.96, 0.78, 0.57, 0.42, 0.64, 0.90, 1., 0.80,
        0.60, 0.37, 0.26, 0.44, 0.62, 0.75, 0.53, 0.46, 0.35, 0.60, 0.92, 0.76, 0.58, 0.52, 0.80,
        0.64, 0.33,
    ];
    let pitch = (w - 8.) / 64.;
    for i in 0..64 {
        let h = WAVE[i % WAVE.len()] * 40.;
        let ink = if (i as f64) / 64. < progress {
            c.accent
        } else {
            c.track
        };
        fill(
            c.ui,
            rect(x + 4. + i as f64 * pitch, 95. - h / 2., pitch * 0.60, h),
            0.8,
            ink,
        );
    }
    let stamp = |time: f64| format!("{}:{:02}", time as u64 / 60, time as u64 % 60);
    c.footer(&format!("{} / {}", stamp(position), stamp(duration)), 130.);
    for (i, (glyph, action, label)) in [
        (Icon::Prev, "previous", "上一首"),
        (
            if model.playing() {
                Icon::Pause
            } else {
                Icon::Play
            },
            "toggle",
            "播放或暂停",
        ),
        (Icon::Next, "next", "下一首"),
    ]
    .into_iter()
    .enumerate()
    {
        let left = x + w - 71. + i as f64 * 24.;
        let hit = rect(left, 122., 23., 31.);
        if hit.contains(c.ui.pointer) {
            fill(c.ui, hit, 7., c.track);
        }
        draw::apple_transport(c.ui.scene, glyph, left + 2.5, 126., 18., c.ink & 0xFFFFFF);
        c.ui.hit(hit, label, Action::Media(action), true);
    }
}

fn system(c: &mut Card<'_, '_>, m: &Metrics, model: &Model) {
    let x = c.pad;
    let w = c.width();
    let storage = model.native_state["widgetData"]
        .as_object()
        .and_then(|data| data.values().find_map(used_storage));
    for (i, (label, value, color)) in [
        ("CPU", m.cpu_percent, c.accent),
        ("内存", m.memory_percent, GREEN),
        ("磁盘", storage.map(|f| f * 100.), ORANGE),
    ]
    .into_iter()
    .enumerate()
    {
        let column = x + i as f64 * w / 3.;
        c.text(label, column, 45., w / 3., 10., 400, c.muted);
        c.text(&percent(value), column, 58., w / 3., 26., 700, c.ink);
        c.bar(
            rect(x, 98. + i as f64 * 14., w, 8.),
            value.unwrap_or(0.) / 100.,
            color,
        );
    }
    let memory = match (m.memory_used_gib, m.memory_total_gib) {
        (Some(used), Some(total)) => format!("内存 {used:.1} / {total:.1} GiB"),
        _ => "等待系统读数".into(),
    };
    c.footer(&memory, 140.);
}

fn battery(c: &mut Card<'_, '_>, metrics: &Metrics) {
    c.label(&percent(metrics.battery_percent.map(f64::from)), 45., 15.);
    let level = metrics.battery_percent.unwrap_or_default();
    let tint = if level < 20 { ORANGE } else { GREEN };
    c.bar(
        rect(c.pad, 73., c.width(), 12.),
        f64::from(level) / 100.,
        tint,
    );
    let status = match (metrics.battery_percent, metrics.external_power) {
        (None, _) => "未检测到电池",
        (_, Some(true)) => "已连接电源",
        (_, Some(false)) => "正在使用电池",
        _ => "供电状态未知",
    };
    c.footer(status, 91.);
}

fn week(c: &mut Card<'_, '_>, stats: &Value, focus: bool) {
    let values = stats["week"].as_array();
    let count = values.map_or(0, Vec::len).min(7);
    let mut amounts = [0.; 7];
    if let Some(values) = values {
        for (i, value) in values.iter().take(count).enumerate() {
            amounts[i] = value.as_f64().unwrap_or_default();
        }
    }
    let sum = amounts.iter().sum::<f64>();
    let peak = amounts.iter().copied().fold(1., f64::max);
    let today = stats["todayMs"].as_f64();
    let value = if focus {
        format!("近七日 {:.1} 小时", sum / 3_600_000.)
    } else {
        today
            .map(apple_desktop::usage_duration)
            .unwrap_or_else(|| "等待用机数据".into())
    };
    c.label(&value, 45., 15.);
    let x = c.pad;
    let w = c.width();
    let bar_w = w * 40. / 326.;
    let pitch = (w - bar_w) / 6.;
    let day = crate::desktop_cards::date().weekday();
    for (i, amount) in amounts.into_iter().enumerate() {
        let left = x + i as f64 * pitch;
        let h = (amount / peak * 38.).clamp(0., 38.);
        let color = if !focus {
            PURPLE
        } else if i % 2 == 0 {
            c.accent
        } else {
            GREEN
        };
        fill(
            c.ui,
            rect(left, 111. - h.max(1.), bar_w, h.max(1.)),
            4.,
            if h > 0. { color } else { c.track },
        );
        c.aligned(
            DAYS[(day + 1 + i) % 7],
            rect(left, 116., bar_w, 13.),
            10.,
            400,
            c.muted,
            0.5,
        );
    }
    let detail = if focus {
        format!("日均 {:.1} 小时", sum / 7. / 3_600_000.)
    } else if let (Some(a), Some(b)) = (today, stats["yesterdayMs"].as_f64().filter(|v| *v > 0.)) {
        format!("较昨日 {:+.0}%", (a / b - 1.) * 100.)
    } else {
        "近 7 天 · 点屿运行期间".into()
    };
    c.footer(&detail, 137.);
}

fn today_items(model: &Model, date: Date) -> (Now, Vec<&Todo>) {
    let now = Now {
        date: format!("{:04}-{:02}-{:02}", date.year, date.month, date.day),
        time: time_label(date),
    };
    let mut todos = model
        .todos
        .items
        .iter()
        .filter(|t| t.daily || t.date == now.date)
        .collect::<Vec<_>>();
    todos.sort_by(|a, b| a.time.cmp(&b.time));
    (now, todos)
}

fn todos(c: &mut Card<'_, '_>, model: &Model, date: Date, state: &ViewState) {
    let (now, mut list) = today_items(model, date);
    let mut done = 0;
    let mut items = list
        .drain(..)
        .map(|todo| {
            let completed = todo.done(&now);
            done += usize::from(completed);
            (todo, completed)
        })
        .collect::<Vec<_>>();
    // Keep pending tasks on other dates reachable in the desktop card.
    items.extend(
        model
            .todos
            .items
            .iter()
            .filter(|t| !t.daily && t.date != now.date && !t.done(&now))
            .map(|t| (t, false)),
    );
    items.sort_by_key(|(todo, complete)| (*complete, &todo.date, &todo.time));
    let total = items.len();
    let x = c.pad;
    let w = c.width();
    c.label(&format!("{total} 项 · 还剩 {}", total - done), 45., 15.);
    let start = ((state.scroll / 18.).round() as usize).min(total.saturating_sub(3));
    for (i, (todo, completed)) in items.iter().skip(start).take(3).enumerate() {
        let y = 73. + i as f64 * 18.;
        if *completed {
            draw::circle(c.ui.scene, x + 8., y + 9., 7.5, c.accent);
        } else {
            c.ui.scene.stroke(
                &Stroke::new(1.),
                Affine::IDENTITY,
                draw::color(c.accent),
                None,
                &vello::kurbo::Circle::new((x + 8., y + 9.), 7.5),
            );
        }
        c.text(
            &todo.title,
            x + 24.,
            y,
            w - 24.,
            12.,
            400,
            if *completed { c.secondary } else { c.ink },
        );
        c.ui.hit(
            rect(x, y, 21., 18.),
            "切换完成状态",
            Action::ToggleTodo(todo.id.clone()),
            true,
        );
        c.ui.hit(
            rect(x + 21., y, w - 21., 18.),
            "编辑待办",
            Action::EditTodo(Some(todo.id.clone())),
            true,
        );
    }
    if total == 0 {
        c.text("今天没有待办", x, 75., w, 12., 400, c.secondary);
        c.text("+ 新建", x, 101., 70., 12., 600, c.accent);
        c.ui.hit(
            rect(x, 96., 75., 29.),
            "新建待办",
            Action::EditTodo(None),
            true,
        );
    }
    c.footer(&format!("已完成 {done} / {total}"), 137.);
    c.bar(
        rect(x + w - 120., 143., 120., 6.),
        if total > 0 {
            done as f64 / total as f64
        } else {
            0.
        },
        c.accent,
    );
}

fn today(c: &mut Card<'_, '_>, model: &Model, date: Date) {
    let (now, rows) = today_items(model, date);
    let x = c.pad;
    c.label(&format!("{} {}", date_label(date), weekday(date)), 45., 15.);
    for (i, todo) in rows.iter().take(3).enumerate() {
        let y = 73. + i as f64 * 18.;
        c.text(
            if todo.time.is_empty() {
                "全天"
            } else {
                &todo.time
            },
            x,
            y + 2.,
            36.,
            10.,
            400,
            c.muted,
        );
        draw::fill_rounded(
            c.ui.scene,
            rect(x + 38., y + 2., 3., 14.),
            1.5,
            [c.accent, GREEN, ORANGE][i],
        );
        c.text(&todo.title, x + 49., y, c.width() - 49., 13., 400, c.ink);
    }
    let next = rows.into_iter().find(|todo| !todo.done(&now));
    let detail = next.map_or_else(
        || "暂无待办日程".into(),
        |t| format!("下一件：{} {}", t.time, t.title),
    );
    c.footer(&detail, 135.);
}

fn calendar(c: &mut Card<'_, '_>, model: &Model, date: Date) {
    let (_, rows) = today_items(model, date);
    let x = c.pad;
    let w = c.width();
    c.label(&format!("{}月", date.month), 17., 13.);
    c.aligned(
        &weekday(date),
        rect(x + 60., 17., w - 60., 16.),
        13.,
        600,
        c.ink,
        1.,
    );
    c.label(&date.day.to_string(), 41., 34.);
    let column = if date.day >= 10 { 57. } else { 40. };
    for (i, todo) in rows.iter().take(3).enumerate() {
        let y = 38. + i as f64 * 15.;
        draw::fill_rounded(
            c.ui.scene,
            rect(column, y, 2., 13.),
            1.,
            [c.accent, GREEN, ORANGE][i],
        );
        c.text(
            &format!("{} {}", todo.time, todo.title),
            column + 8.,
            y - 1.,
            x + w - column - 8.,
            11.,
            400,
            c.secondary,
        );
    }
    let pitch = w / 7.;
    let first = i64::from(date.day) - date.weekday() as i64;
    let previous = if date.month == 1 {
        Date {
            year: date.year - 1,
            month: 12,
            ..date
        }
    } else {
        Date {
            month: date.month - 1,
            ..date
        }
    };
    for (i, day) in DAYS.into_iter().enumerate() {
        let left = x + i as f64 * pitch;
        c.aligned(day, rect(left, 95., pitch, 13.), 10., 400, c.muted, 0.5);
        let number = first + i as i64;
        let day_number = if number < 1 {
            number + i64::from(previous.days())
        } else if number > i64::from(date.days()) {
            number - i64::from(date.days())
        } else {
            number
        };
        let today = number == i64::from(date.day);
        if today {
            draw::circle(c.ui.scene, left + pitch / 2., 122., 9., RED);
        }
        c.aligned(
            &day_number.to_string(),
            rect(left, 114., pitch, 15.),
            11.,
            if today { 600 } else { 400 },
            if today { 0xFFFFFFFF } else { c.secondary },
            0.5,
        );
    }
    c.footer(&format!("今日 {} 个日程", rows.len()), 139.);
}

fn activity(c: &mut Card<'_, '_>, model: &Model, stats: &Value, date: Date) {
    let (now, list) = today_items(model, date);
    let ratio = |v: f64, goal: f64| (v / goal).clamp(0., 1.);
    let focus = ratio(stats["todayMs"].as_f64().unwrap_or_default(), 3_600_000.);
    let done = if list.is_empty() {
        0.
    } else {
        ratio(
            list.iter().filter(|todo| todo.done(&now)).count() as f64,
            list.len() as f64,
        )
    };
    let active = ratio(
        model.native_state["screenTime"]["todayMs"]
            .as_f64()
            .unwrap_or_default(),
        14_400_000.,
    );
    let x = c.pad;
    let w = c.width();
    c.label(
        &percent(Some((focus + done + active) * 100. / 3.)),
        40.,
        26.,
    );
    for (i, (label, value, color)) in [
        ("专注", focus, ORANGE),
        ("待办", done, c.accent),
        ("活跃", active, GREEN),
    ]
    .into_iter()
    .enumerate()
    {
        let y = 80. + i as f64 * 22.;
        c.text(label, x, y, 64., 10., 400, c.secondary);
        c.aligned(
            &percent(Some(value * 100.)),
            rect(x + w - 40., y, 40., 13.),
            10.,
            400,
            c.secondary,
            1.,
        );
        c.bar(rect(x, y + 16., w - 22., 1.5), value, color);
    }
    let remaining = [focus, done, active].iter().filter(|f| **f < 1.).count();
    c.footer(&format!("还差 {remaining} 项达标"), 146.);
}

fn analog(c: &mut Card<'_, '_>, date: Date) {
    let (cx, cy, radius) = (88., 89., 49.);
    fill(
        c.ui,
        rect(cx - radius, cy - radius, 2. * radius, 2. * radius),
        radius,
        c.track,
    );
    for i in 0..12 {
        let angle = i as f64 * std::f64::consts::TAU / 12.;
        let point = |r: f64| (cx + angle.sin() * r, cy - angle.cos() * r);
        draw::line(c.ui.scene, point(43.), point(47.), c.secondary, 1.);
    }
    for (label, x, y) in [
        ("12", 73., 53.),
        ("3", 108., 81.),
        ("6", 73., 108.),
        ("9", 40., 81.),
    ] {
        c.aligned(label, rect(x, y, 30., 14.), 11., 400, c.ink, 0.5);
    }
    let minute = f64::from(date.minute) + f64::from(date.second) / 60.;
    let hour = f64::from(date.hour % 12) + minute / 60.;
    for (fraction, len, width, ink) in [
        (hour / 12., 25., 3., c.ink),
        (minute / 60., 34., 2.4, c.ink),
        (f64::from(date.second) / 60., 33., 1., ORANGE),
    ] {
        let a = fraction * std::f64::consts::TAU;
        draw::line(
            c.ui.scene,
            (cx, cy),
            (cx + len * a.sin(), cy - len * a.cos()),
            ink,
            width,
        );
    }
    draw::circle(c.ui.scene, cx, cy, 2.7, ORANGE);
    c.aligned(
        &format!(
            "{} · {} {}",
            time_label(date),
            date_label(date),
            weekday(date)
        ),
        rect(9., 144., 158., 14.),
        11.,
        400,
        c.secondary,
        0.5,
    );
}

fn note(c: &mut Card<'_, '_>, p: &Placement) {
    let x = c.pad;
    let w = c.width();
    let value = p.config.text.trim();
    let checkboxes = value.lines().any(|line| {
        ["- [ ] ", "- [x] ", "- [X] "]
            .iter()
            .any(|prefix| line.trim_start().starts_with(prefix))
    });
    if checkboxes {
        for (i, raw) in p.config.text.lines().take(3).enumerate() {
            let top = 45. + i as f64 * 22.;
            let line = raw.trim_start();
            let rest = ["- [ ] ", "- [x] ", "- [X] "]
                .iter()
                .find_map(|prefix| line.strip_prefix(prefix));
            if let Some(rest) = rest {
                let completed = !line.starts_with("- [ ] ");
                if completed {
                    draw::circle(c.ui.scene, x + 7., top + 9., 7., GREEN);
                } else {
                    draw::outline_rounded(c.ui.scene, rect(x, top + 2., 14., 14.), 7., ORANGE, 1.);
                }
                c.text(rest, x + 23., top, w - 23., 13., 400, c.ink);
                c.ui.hit(
                    rect(x, top, w, 22.),
                    "切换便签待办",
                    Action::NoteToggleCheck(p.id.clone(), i),
                    true,
                );
            } else {
                c.text(line, x, top, w, 13., 400, c.ink);
            }
        }
    } else {
        let body = if value.is_empty() {
            "点击这里写便签"
        } else {
            value
        };
        body_lines(c, body, 45., 15., 20., 600);
        let tags = value
            .split_whitespace()
            .filter(|word| word.starts_with('#'))
            .take(3);
        let mut left = x;
        for tag in tags {
            let tag_w = (c.ui.text.face_width(FONT, tag, 11., 400) + 16.).min(75.);
            fill(c.ui, rect(left, 97., tag_w, 20.), 10., c.track);
            c.text(tag, left + 8., 99., tag_w - 16., 11., 400, c.secondary);
            left += tag_w + 6.;
        }
        c.aligned(
            &format!("{} 字", value.chars().count()),
            rect(left, 97., x + w - left, 14.),
            11.,
            400,
            c.muted,
            1.,
        );
    }
    c.text("编辑便签", x, 127., w, 11., 400, c.secondary);
    c.ui.hit(
        rect(
            x,
            if checkboxes { 111. } else { 44. },
            w,
            if checkboxes { 42. } else { 109. },
        ),
        "原地编辑便签",
        Action::NoteInlineEdit(p.id.clone()),
        true,
    );
}

fn body_lines(
    c: &mut Card<'_, '_>,
    text: &str,
    top: f64,
    size: f32,
    line_height: f64,
    weight: u16,
) {
    let mut row = String::new();
    let w = c.width();
    let mut chars = text.chars();
    for ch in chars.by_ref() {
        if ch == '\n' {
            break;
        }
        row.push(ch);
        if c.ui.text.face_width(FONT, &row, size, weight) > w {
            row.pop();
            c.text(&row, c.pad, top, w, size, weight, c.ink);
            let second = std::iter::once(ch).chain(chars).collect::<String>();
            c.text(
                second.lines().next().unwrap_or_default(),
                c.pad,
                top + line_height,
                w,
                size,
                weight,
                c.ink,
            );
            return;
        }
    }
    c.text(&row, c.pad, top, w, size, weight, c.ink);
    let second = chars.collect::<String>();
    c.text(
        second.lines().next().unwrap_or_default(),
        c.pad,
        top + line_height,
        w,
        size,
        weight,
        c.ink,
    );
}

fn anniversary(c: &mut Card<'_, '_>, p: &Placement, date: Date) {
    let x = c.pad;
    let w = c.width();
    let target = widget_config::date_ordinal(&p.config.date);
    let now = widget_config::ordinal(date);
    let remaining = target.map(|at| at - now);
    let value = match remaining {
        Some(0) => "就是今天".into(),
        Some(d) if d > 0 => format!("还有 {d} 天"),
        Some(d) => format!("已经 {} 天", -d),
        None => "设置重要日期".into(),
    };
    c.label(&value, 45., 26.);
    let fraction = remaining
        .map(|d| (1. - d as f64 / 90.).clamp(0., 1.))
        .unwrap_or_default();
    c.bar(rect(x + 7., 97., w - 14., 8.), fraction, c.accent);
    for (left, color) in [
        (x + 7., c.accent),
        (x + 7. + (w - 14.) * fraction, c.accent),
        (x + w - 7., c.secondary),
    ] {
        c.ui.scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            paint(color),
            None,
            &vello::kurbo::Circle::new((left, 101.), 6.5),
        );
    }
    c.text("90 天", x, 113., 65., 10., 400, c.muted);
    c.aligned(
        "今天",
        rect(x + w * fraction - 20., 113., 40., 13.),
        10.,
        400,
        c.secondary,
        0.5,
    );
    c.aligned(
        &p.config.date,
        rect(x + w - 80., 113., 80., 13.),
        10.,
        400,
        c.muted,
        1.,
    );
    c.footer(
        if p.config.caption.is_empty() {
            "纪念日倒数"
        } else {
            &p.config.caption
        },
        136.,
    );
}

fn schedule(c: &mut Card<'_, '_>, p: &Placement, date: Date) {
    let now =
        widget_config::ordinal(date) * 1440 + i64::from(date.hour) * 60 + i64::from(date.minute);
    let at = widget_config::deadline_minutes(&p.config.deadline);
    let time = p.config.deadline.split_whitespace().nth(1).unwrap_or("—");
    let x = c.pad;
    let w = c.width();
    let left = at.map_or(0, |at| (at - now).max(0));
    let value = if at.is_none() {
        "设置日程时间".into()
    } else if left < 60 {
        format!("还有 {left} 分钟")
    } else {
        format!("还有 {} 小时 {} 分钟", left / 60, left % 60)
    };
    c.text(&value, x, 45., w - 90., 13., 400, c.secondary);
    c.label(
        if p.config.title.is_empty() {
            "日程倒计时"
        } else {
            &p.config.title
        },
        63.,
        15.,
    );
    c.aligned(time, rect(x + w - 80., 47., 80., 22.), 17., 600, c.ink, 1.);
    let scale = if at.is_some() {
        (1. - left as f64 / 60.).clamp(0., 1.)
    } else {
        0.
    };
    c.bar(rect(x, 99., w, 4.), scale, c.accent);
    draw::circle(c.ui.scene, x + w - 3., 101., 4.5, c.accent);
    c.text("现在", x, 117., 80., 10., 400, c.muted);
    c.aligned(
        time,
        rect(x + w - 80., 117., 80., 13.),
        10.,
        400,
        c.accent | 0xFF000000,
        1.,
    );
    if !p.config.caption.is_empty() {
        c.footer(&p.config.caption, 142.);
    }
}

fn used_storage(data: &Value) -> Option<f64> {
    let total = data["total"].as_f64().filter(|v| *v > 0.)?;
    Some((1. - data["free"].as_f64()? / total).clamp(0., 1.))
}

fn storage(c: &mut Card<'_, '_>, data: &Value) {
    let x = c.pad;
    let w = c.width();
    let free = data["free"].as_f64();
    let value = free
        .map(|v| format!("{:.0} GB 可用", v / 1e9))
        .unwrap_or_else(|| "暂无磁盘读数".into());
    c.label(&value, 45., 15.);
    c.bar(
        rect(x, 83., w, 12.),
        used_storage(data).unwrap_or_default(),
        c.accent,
    );
    if let (Some(free), Some(total)) = (free, data["total"].as_f64()) {
        c.text(
            &format!(
                "已用 {:.0} GB / 共 {:.0} GB",
                (total - free).max(0.) / 1e9,
                total / 1e9
            ),
            x,
            103.,
            w,
            10.,
            400,
            c.muted,
        );
    }
    for (i, (label, color)) in [("已用", c.accent), ("可用", c.track)]
        .into_iter()
        .enumerate()
    {
        let left = x + i as f64 * 54.;
        c.ui.scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            paint(color),
            None,
            &vello::kurbo::Circle::new((left + 4., 135.), 4.),
        );
        c.text(label, left + 12., 126., 42., 11., 400, c.secondary);
    }
}

fn world(c: &mut Card<'_, '_>, data: &Value, date: Date) {
    let local_time = time_label(date);
    let remote = data["clock"].as_str().unwrap_or("—");
    let city = data["city"].as_str().unwrap_or("选择城市");
    let x = c.pad;
    let w = c.width();
    let fields = [
        (
            data["clocks"][0]["city"].as_str().unwrap_or("本地"),
            data["clocks"][0]["clock"].as_str().unwrap_or(&local_time),
        ),
        (
            data["clocks"][1]["city"].as_str().unwrap_or(city),
            data["clocks"][1]["clock"].as_str().unwrap_or(remote),
        ),
        (
            data["clocks"][2]["city"].as_str().unwrap_or("伦敦"),
            data["clocks"][2]["clock"].as_str().unwrap_or("—"),
        ),
    ];
    for (i, (label, value)) in fields.into_iter().enumerate() {
        let left = x + i as f64 * w / 3.;
        c.text(label, left, 45., w / 3., 10., 400, c.muted);
        c.text(value, left, 58., w / 3., 22., 600, c.ink);
    }
    day_bars(c, rect(x, 92., w, 40.), date.hour * 60 + date.minute);
    c.footer(
        &format!(
            "{} {} · {} {} · {} {}",
            fields[0].0, fields[0].1, fields[1].0, fields[1].1, fields[2].0, fields[2].1
        ),
        142.,
    );
}

fn weather(c: &mut Card<'_, '_>, p: &Placement, data: &Value) {
    let x = c.pad;
    let w = c.width();
    let city = data["city"]
        .as_str()
        .unwrap_or(if p.config.city.is_empty() {
            "天气"
        } else {
            &p.config.city
        });
    c.label(city, 21., 13.);
    if let (Some(high), Some(low)) = (data["high"].as_f64(), data["low"].as_f64()) {
        c.aligned(
            &format!("最高 {high:.0}° / 最低 {low:.0}°"),
            rect(x + 120., 21., w - 120., 15.),
            11.,
            400,
            c.secondary,
            1.,
        );
    }
    let temp = data["temperature"]
        .as_f64()
        .map(|v| format!("{v:.0}°"))
        .unwrap_or_else(|| "—".into());
    c.label(&temp, 49., 34.);
    let symbol = if data["day"] == false {
        Icon::Moon
    } else {
        Icon::Sun
    };
    c.ui.icon(symbol, x + w - 24., 57., 24., c.ink & 0xFFFFFF);
    fill(c.ui, rect(x, 139., w, 1.), 0., c.track);
    if let Some(hours) = data["hourlyTemperature"].as_array().filter(|a| a.len() > 1) {
        let values = hours
            .iter()
            .take(7)
            .filter_map(|v| v["value"].as_f64())
            .collect::<Vec<_>>();
        let min = values.iter().copied().fold(f64::INFINITY, f64::min);
        let max = values.iter().copied().fold(f64::NEG_INFINITY, f64::max);
        let pitch = (w - 26.) / (hours.len().min(7) - 1) as f64;
        let mut path = BezPath::new();
        for (i, value) in values.iter().enumerate() {
            let left = x + 13. + i as f64 * pitch;
            let y = 134. - (value - min) / (max - min).max(1.) * 32.;
            if i == 0 {
                path.move_to((left, y));
            } else {
                path.line_to((left, y));
            }
            c.aligned(
                hours[i]["hour"].as_str().unwrap_or(""),
                rect(left - 12., 143., 24., 13.),
                10.,
                400,
                c.muted,
                0.5,
            );
        }
        c.ui.scene.stroke(
            &Stroke::new(1.6),
            Affine::IDENTITY,
            paint(c.accent),
            None,
            &path,
        );
    } else {
        let status = if p.config.city.is_empty() {
            "选择城市"
        } else if data["loading"] == true {
            "正在更新天气"
        } else {
            "暂无逐小时气温"
        };
        c.footer(status, 143.);
    }
}

fn wireless(c: &mut Card<'_, '_>, m: &Metrics) {
    let x = c.pad;
    let w = c.width();
    let devices = m
        .wireless_devices
        .iter()
        .filter(|d| d.connected)
        .collect::<Vec<_>>();
    for (i, d) in devices.iter().take(3).enumerate() {
        let y = 45. + i as f64 * 32.;
        fill(c.ui, rect(x, y, 26., 26.), 6., c.track);
        apple_desktop::device_icon(c.ui, (x + 1., y + 1.), &d.kind, c.ink & 0xFFFFFF);
        c.text(&d.name, x + 38., y + 4., w - 169., 13., 400, c.ink);
        let level = d.battery_percent;
        c.bar(
            rect(x + w - 120., y + 8., 80., 8.),
            f64::from(level.unwrap_or_default()) / 100.,
            if level.is_some_and(|v| v < 40) {
                ORANGE
            } else {
                GREEN
            },
        );
        c.aligned(
            &percent(level.map(f64::from)),
            rect(x + w - 35., y + 5., 35., 14.),
            11.,
            400,
            c.secondary,
            1.,
        );
    }
    let status = if devices.is_empty() {
        "暂无已连接无线设备".into()
    } else {
        format!("已连接 {} 台设备", devices.len())
    };
    c.footer(&status, 141.);
}

fn dropzone(c: &mut Card<'_, '_>, p: &Placement, extras: &CardExtras<'_>) {
    let x = c.pad;
    let w = c.width();
    let files = extras.dropzone_items;
    for (i, file) in files.iter().take(3).enumerate() {
        let y = 45. + i as f64 * 30.;
        let color = [c.accent, GREEN, PURPLE][i];
        fill(c.ui, rect(x, y, 24., 24.), 6., color);
        c.ui.icon(Icon::Folder, x + 4., y + 4., 16., 0xFFFFFF);
        c.text(&file.name, x + 32., y + 4., w - 104., 11., 400, c.ink);
        c.ui.hit(
            rect(x, y, w, 24.),
            "打开暂存文件",
            Action::DropzoneOpen(p.id.clone(), i),
            true,
        );
    }
    if files.is_empty() {
        c.label("拖入文件以暂存", 54., 15.);
    } else {
        c.aligned(
            "清空",
            rect(x + w - 66., 137., 66., 16.),
            11.,
            600,
            c.secondary,
            1.,
        );
        c.ui.hit(
            rect(x + w - 72., 133., 72., 24.),
            "清空暂存文件",
            Action::DropzoneClear(p.id.clone()),
            true,
        );
    }
    c.footer(&format!("当前 {} 个文件", files.len()), 137.);
}

fn pro(c: &mut Card<'_, '_>, metrics: &Metrics, extras: &CardExtras<'_>) {
    let w = c.width();
    let x = c.pad;
    let pro = extras.pro;
    let gpu = pro.and_then(|p| p.gpu_percent).or(metrics.gpu_percent);
    for (i, (label, v)) in [
        ("CPU", metrics.cpu_percent),
        ("GPU", gpu),
        ("内存", metrics.memory_percent),
    ]
    .into_iter()
    .enumerate()
    {
        c.aligned(
            &format!("{label} {}", percent(v)),
            rect(x + i as f64 * w / 3., 45., w / 3., 20.),
            15.,
            600,
            c.ink,
            i as f64 / 2.,
        );
    }
    let histories = [
        pro.map(|p| &p.cpu_history),
        pro.map(|p| &p.gpu_history),
        None,
        pro.map(|p| &p.net_rx_history),
    ];
    for (i, (label, value, color)) in [
        ("CPU", metrics.cpu_percent, c.accent),
        ("GPU", gpu, PURPLE),
        ("内存", metrics.memory_percent, ORANGE),
        ("网速", None, GREEN),
    ]
    .into_iter()
    .enumerate()
    {
        let y = 73. + i as f64 * 17.;
        c.text(label, x, y, 27., 10., 400, c.muted);
        let chart = rect(x + 28., y + 2., w - 28., 10.);
        fill(c.ui, chart, 1., c.track);
        let Some(history) = histories[i].filter(|h| h.samples.len() > 1) else {
            if let Some(v) = value {
                c.bar(chart, v / 100., color);
            }
            continue;
        };
        let peak = history.peak(if i == 3 { 1. } else { 100. });
        let mut path = BezPath::new();
        path.move_to((chart.x0, chart.y1));
        for (j, sample) in history.samples.iter().enumerate() {
            let left = chart.x0 + j as f64 * chart.width() / (history.samples.len() - 1) as f64;
            path.line_to((left, chart.y1 - sample / peak * chart.height()));
        }
        path.line_to((chart.x1, chart.y1));
        path.close_path();
        c.ui.scene
            .fill(Fill::NonZero, Affine::IDENTITY, paint(color), None, &path);
    }
    let rate = |v: Option<f64>| {
        v.map(|v| format!("{v:.0} KB/s"))
            .unwrap_or_else(|| "—".into())
    };
    c.footer(
        &format!(
            "↑ {}   ↓ {}",
            rate(pro.and_then(|p| p.net_tx_kbps)),
            rate(pro.and_then(|p| p.net_rx_kbps))
        ),
        142.,
    );
}

fn launchers(c: &mut Card<'_, '_>, p: &Placement, extras: &CardExtras<'_>) {
    let x = c.pad;
    let w = c.width();
    let folder = p.kind == Kind::AppFolder;
    let count = if folder {
        4
    } else if p.config.target.is_empty() {
        0
    } else {
        1
    };
    c.label(
        &format!("{count} 个{}", if folder { "应用" } else { "快捷方式" }),
        c.pad + 24.,
        15.,
    );
    let entries = apple_desktop::app_folder_entries(&p.config);
    let colors = [GREEN, BLUE, ORANGE, PURPLE, RED, BLUE, GREEN, ORANGE];
    let icons = [
        Icon::Folder,
        Icon::Arrow,
        Icon::Home,
        Icon::Settings,
        Icon::Music,
        Icon::Todo,
        Icon::Focus,
        Icon::Settings,
    ];
    for i in 0..if folder { 4 } else { 8 } {
        let active = i < count;
        let label = if folder {
            entries[i].name.as_str()
        } else if i == 0 && active {
            if p.config.title.is_empty() {
                "打开"
            } else {
                &p.config.title
            }
        } else {
            ""
        };
        let size = if folder { 30. } else { 24. };
        let pitch = if folder { w / 4. } else { (w - size) / 3. };
        let left = x + (i % 4) as f64 * pitch + if folder { (pitch - size) / 2. } else { 0. };
        let y = if folder {
            69.
        } else {
            73. + (i / 4) as f64 * 45.
        };
        let tile = rect(left, y, size, size);
        if folder && matches!(entries[i].glyph, apple_desktop::AppGlyph::Initial(_)) {
            let hovered = tile.contains(c.ui.pointer);
            apple_desktop::paint_app_squircle(c.ui, tile, 8., &entries[i], hovered, extras.app_folder_icons);
        } else {
            fill(c.ui, tile, size / 2., if active { colors[i] } else { c.track });
            if active {
                c.ui.icon(icons[i], left + 3., y + 3., size - 6., 0xFFFFFF);
            }
        }
        if active {
            let action = if folder {
                Action::AppFolderLaunch(p.id.clone(), i)
            } else {
                Action::WidgetLaunch(p.id.clone())
            };
            c.aligned(
                label,
                rect(left - 4., y + size + 4., size + 8., 13.),
                10.,
                400,
                c.secondary,
                0.5,
            );
            c.ui.hit(
                rect(left - 3., y - 2., size + 6., size + 20.),
                label,
                action,
                true,
            );
        }
    }
    if folder {
        c.footer("切换为九宫格", 145.);
        c.ui.hit(
            rect(x, 141., w, 24.),
            "切换为 9 宫格",
            Action::AppFolderToggleGrid(p.id.clone()),
            true,
        );
    }
    if !folder && count == 0 {
        c.footer("右键编辑快捷方式", 144.);
    }
}

fn dock(c: &mut Card<'_, '_>, model: &Model, date: Date) {
    let (now, todos) = today_items(model, date);
    let pending = todos.iter().filter(|todo| !todo.done(&now)).count();
    let time = model
        .current_timer()
        .map(|t| t.clock())
        .filter(|v| !v.is_empty())
        .unwrap_or_else(|| "25:00".into());
    let tiles = [
        ("专注", time, Icon::Focus, ORANGE, Action::QuickFocus),
        (
            "播控",
            if model.playing() {
                "播放中"
            } else {
                "已暂停"
            }
            .into(),
            if model.playing() {
                Icon::Pause
            } else {
                Icon::Play
            },
            c.accent,
            Action::Media("playPause"),
        ),
        (
            "待办",
            format!("{pending} 项"),
            Icon::Check,
            GREEN,
            Action::Navigate(Page::Todos),
        ),
        (
            "播控",
            "下一曲".into(),
            Icon::Next,
            c.accent,
            Action::Media("next"),
        ),
    ];
    let w = (c.width() - 8.) / 2.;
    for (i, (label, value, icon, color, action)) in tiles.into_iter().enumerate() {
        let x = c.pad + (i % 2) as f64 * (w + 8.);
        let y = 45. + (i / 2) as f64 * 60.;
        let plate = rect(x, y, w, 52.);
        fill(
            c.ui,
            plate,
            17.,
            if plate.contains(c.ui.pointer) {
                c.secondary
            } else {
                c.track
            },
        );
        c.ui.icon(icon, x + 12., y + 8., 17., color);
        c.aligned(
            &value,
            rect(x + 38., y + 9., w - 50., 16.),
            13.,
            600,
            c.ink,
            1.,
        );
        let detail = if i == 1 && !model.artist().is_empty() {
            format!("{label} · {}", model.title())
        } else {
            label.into()
        };
        c.text(&detail, x + 12., y + 29., w - 24., 11., 400, c.secondary);
        c.ui.hit(plate, label, action, true);
    }
}

fn quote(c: &mut Card<'_, '_>, p: &Placement, index: usize) {
    const QUOTES: [(&str, &str); 6] = [
        ("把复杂留给自己，把简单交给时间。", "佚名"),
        ("把注意留给创造，琐碎交由顺手的工具。", "点屿"),
        ("好的界面隐于背景之中，只在需要时亮起。", "点屿"),
        ("慢慢来，稳稳做完今天最重要的一件事。", "点屿"),
        ("光线穿过透明的边缘，时间也有了形状。", "点屿"),
        ("整齐的桌面，是清醒思绪的起点。", "点屿"),
    ];
    let (text, author) = if p.config.text.trim().is_empty() {
        QUOTES[index % QUOTES.len()]
    } else {
        (p.config.text.as_str(), "个人日签")
    };
    body_lines(c, text, 45., 22., 26., 400);
    c.aligned(
        &format!("— {author}"),
        rect(c.pad, 117., c.width(), 15.),
        11.,
        400,
        c.muted,
        1.,
    );
    c.ui.hit(
        rect(c.pad, 43., c.width(), 101.),
        "切换日签语录",
        Action::QuoteNext(p.id.clone()),
        true,
    );
}

fn photo(c: &mut Card<'_, '_>, p: &Placement, date: Date, extras: &CardExtras<'_>) {
    c.label(&date_label(date), 41., 26.);
    let r = rect(c.pad, 82., c.width(), 61.);
    if let Some(image) = extras.photo_image {
        draw::image(c.ui.scene, image, r, 11.);
        c.ui.hit(r, "切换下一张照片", Action::PhotoNext(p.id.clone()), true);
    } else {
        let shape = RoundedRect::from_rect(r, 11.);
        c.ui.scene.push_clip_layer(Affine::IDENTITY, &shape);
        fill(c.ui, r, 11., if c.dark { 0x405062 } else { 0x394657 });
        for (height, color, points) in [
            (37., 0x93A3C9, [0.32, 0.65, 0.48, 0.94, 0.53, 0.72, 0.40]),
            (27., 0x405062, [0.15, 0.79, 0.35, 0.88, 0.40, 0.70, 0.45]),
        ] {
            let mut hills = BezPath::new();
            hills.move_to((r.x0, r.y1));
            for (i, value) in points.into_iter().enumerate() {
                hills.line_to((r.x0 + i as f64 * r.width() / 6., r.y1 - value * height));
            }
            hills.line_to((r.x1, r.y1));
            hills.close_path();
            c.ui.scene
                .fill(Fill::NonZero, Affine::IDENTITY, paint(color), None, &hills);
        }
        draw::circle(c.ui.scene, r.x1 - 25., r.y0 + 17., 8., 0xC4E8F9);
        c.ui.scene.pop_layer();
    }
    c.footer(
        if p.config.caption.is_empty() {
            if extras.photo_image.is_some() {
                "本地相册"
            } else {
                "拖入照片或文件夹"
            }
        } else {
            &p.config.caption
        },
        145.,
    );
}

fn stack_chrome(c: &mut Card<'_, '_>, id: &str, index: usize, count: usize) {
    let w = c.bounds.width();
    allegro::stack::paint_stack_dots(
        c.ui.scene,
        allegro::snap::Rect2D::new(0., 0., w, 176.),
        index,
        count,
        c.accent,
    );
    let chip = rect(w - 94., 14., 72., 20.);
    fill(c.ui, chip, 10., c.track);
    c.aligned(
        &format!("叠放 {}/{count}", index + 1),
        chip,
        11.,
        600,
        c.ink,
        0.5,
    );
    c.ui.hit(
        rect(chip.x0, chip.y0, 36., 20.),
        "叠放上一页",
        Action::StackPrev(id.into()),
        true,
    );
    c.ui.hit(
        rect(chip.x0 + 36., chip.y0, 36., 20.),
        "叠放下一页",
        Action::StackNext(id.into()),
        true,
    );
}

fn paint(color: u32) -> vello::peniko::Color {
    let alpha = if color > 0xFFFFFF {
        (color >> 24) as f32 / 255.
    } else {
        1.
    };
    draw::alpha(color, alpha)
}

fn fill(ui: &mut Ui<'_>, r: Rect, radius: f64, color: u32) {
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        paint(color),
        None,
        &draw::rounded_rect(r, radius),
    );
}
