use crate::{
    apple_desktop::{self, CardExtras},
    draw::{self, Icon, rect},
    model::{Action, Model, Page},
    views::ViewState,
    widgets::Ui,
};
use dotisle_domain::{
    desktop_widgets::{Date, Kind, Metrics, Placement},
    todos::{Now, Todo},
    widget_config,
};
use serde_json::Value;
use std::f64::consts::TAU;
use vello::{
    kurbo::{Affine, BezPath, Circle, Rect, Stroke},
    peniko::{Fill, Gradient},
};

const WIDGET_RADIUS: f64 = 18.;
const BLUE: u32 = 0x0088FF;
const GREEN: u32 = 0x34C759;
const ORANGE: u32 = 0xFF8D28;
const RED: u32 = 0xFF383C;
const PURPLE: u32 = 0x6155F5;
const FONT: &str = "Noto Sans SC";
const DAYS: [&str; 7] = ["一", "二", "三", "四", "五", "六", "日"];
pub(crate) const ROW: f64 = 32.;

pub(crate) fn supports(placement: &Placement, bounds: Rect, state: &ViewState, extras: &CardExtras<'_>) -> bool {
    placement.kind != Kind::Plugin && bounds.width() >= 120. && bounds.height() >= 120.
        && state.editor.is_none() && extras.note_edit.is_none()
}

pub(crate) fn todo_rows(width: f64, height: f64) -> usize {
    let reserved = if width < 270. || height >= 290. { 73. } else { 36. };
    ((height - reserved) / ROW).floor().max(1.) as usize
}

fn palette(kind: Kind, dark: bool, night: bool) -> (u32, u32, u32) {
    let accent = match kind {
        Kind::Note => 0xFFB900,
        Kind::Anniversary => 0xFF2D55,
        Kind::Calendar | Kind::Today | Kind::Schedule => RED,
        Kind::Focus | Kind::FocusStats | Kind::AnalogClock => ORANGE,
        Kind::Wireless | Kind::Battery => if dark { 0x30D158 } else { GREEN },
        Kind::ScreenTime | Kind::Quote => PURPLE,
        _ => if dark { 0x0091FF } else { BLUE },
    };
    let (top, bottom) = match kind {
        Kind::Weather if night => (0x111A3E, 0x3B5891),
        Kind::Weather if dark => (0x154069, 0x366389),
        Kind::Weather => (0x1769AF, 0x569AD3),
        _ if dark => (0x1E1F20, 0x1E1F20),
        _ => (0xFFFFFF, 0xFFFFFF),
    };
    (top, bottom, accent)
}

struct Card<'a, 'b> {
    ui: &'a mut Ui<'b>,
    bounds: Rect,
    pad: f64,
    dark: bool,
    ink: u32,
    secondary: u32,
    track: u32,
    accent: u32,
}

impl Card<'_, '_> {
    fn small(&self) -> bool { self.bounds.width() < 270. }
    fn large(&self) -> bool { self.bounds.height() >= 290. }
    fn wide(&self) -> bool { !self.small() && !self.large() }
    fn width(&self) -> f64 { self.bounds.width() - 2. * self.pad }
    fn bottom(&self) -> f64 { self.bounds.y1 - self.pad }
    fn tint(&self) -> u32 {
        if self.dark { crate::themes::mix(self.accent, 0xffffff, 0.22) }
        else { crate::themes::mix(self.accent, 0x090A10, 0.20) }
    }
    fn text(&mut self, value: &str, left: f64, top: f64, width: f64, size: f32, weight: u16, ink: u32) {
        if width <= 0. || value.is_empty() { return; }
        let color = if ink <= 0xffffff { 0xff000000 | ink } else { ink };
        self.ui.text.draw_face_fixed(self.ui.scene, FONT, value, left, top, size, color, weight, width);
    }
    fn centered(&mut self, value: &str, center: f64, top: f64, width: f64, size: f32, weight: u16, ink: u32) {
        let advance = self.ui.text.face_width(FONT, value, size, weight).min(width);
        self.text(value, center - advance / 2., top, width.min(advance + 1.), size, weight, ink);
    }
    fn right(&mut self, value: &str, top: f64, width: f64, size: f32, ink: u32) {
        let advance = self.ui.text.face_width(FONT, value, size, 500).min(width);
        self.text(value, self.bounds.x1 - self.pad - advance, top, width.min(advance + 1.), size, 500, ink);
    }
    fn ring(&mut self, center: (f64, f64), radius: f64, width: f64, fraction: f64, color: u32) {
        self.ui.scene.stroke(&Stroke::new(width), Affine::IDENTITY,
            draw::alpha(color, if self.dark { 0.23 } else { 0.16 }), None, &Circle::new(center, radius));
        draw::ring(self.ui.scene, center, radius, fraction.clamp(0., 1.), color, width);
    }
    fn fill(&mut self, bounds: Rect, radius: f64, color: u32) {
        let alpha = if color <= 0xffffff { 1. } else { (color >> 24) as f32 / 255. };
        self.ui.scene.fill(Fill::NonZero, Affine::IDENTITY, draw::alpha(color, alpha), None, &draw::rounded_rect(bounds, radius));
    }
    fn bar(&mut self, bounds: Rect, fraction: f64, color: u32) {
        self.fill(bounds, bounds.height() / 2., self.track);
        if fraction > 0. {
            let end = bounds.x0 + bounds.width() * fraction.min(1.);
            self.fill(Rect::new(bounds.x0, bounds.y0, end, bounds.y1), bounds.height() / 2., color);
        }
    }
    fn empty(&mut self, icon: Icon, title: &str, hint: &str) {
        let center = self.bounds.center();
        let radius = if self.large() { 46. } else { 28. };
        let top = center.y - 23.;
        self.fill(rect(center.x - radius, top - radius, radius * 2., radius * 2.), radius, 0x22000000 | self.accent);
        self.ui.icon(icon, center.x - radius * 0.55, top - radius * 0.55, radius * 1.1, self.accent);
        self.centered(title, center.x, top + radius + 9., self.width(), 15., 600, self.ink);
        self.centered(hint, center.x, top + radius + 34., self.width(), 12., 400, self.secondary);
    }
    fn heading(&mut self, title: &str, subtitle: &str) {
        self.text(title, self.pad, self.pad - 2., self.width(), 13., 600, self.ink);
        self.text(subtitle, self.pad, self.pad + 17., self.width(), 11., 400, self.secondary);
    }
    fn grid(&mut self, bounds: Rect) {
        for row in 0..=2 {
            let top = bounds.y0 + bounds.height() * row as f64 / 2.;
            self.ui.scene.stroke(&Stroke::new(1.).with_dashes(0., [2., 2.]), Affine::IDENTITY,
                draw::alpha(self.ink, 0.12), None, &vello::kurbo::Line::new((bounds.x0, top), (bounds.x1, top)));
        }
    }
    fn facts(&mut self, pairs: [(&str, String); 2]) {
        let height = if self.large() { 62. } else { 45. };
        let width = (self.width() - 8.) / 2.;
        let top = self.bottom() - height;
        for (index, (label, value)) in pairs.into_iter().enumerate() {
            let left = self.pad + index as f64 * (width + 8.);
            self.fill(rect(left, top, width, height), 10., if self.dark { 0x0DFFFFFF } else { 0x08000000 });
            self.text(label, left + 10., top + height / 2. - 17., width - 20., 10., 600, self.secondary);
            self.text(&value, left + 10., top + height / 2. - 2., width - 20., 13., 600, self.ink);
        }
    }
}

fn night(data: &Value) -> bool { data["day"] == false || data["day"] == 0 }

pub(crate) fn render(ui: &mut Ui, model: &Model, placement: &Placement, bounds: Rect, state: &ViewState, extras: &CardExtras<'_>, dark: bool) {
    let kind = placement.kind;
    let data = &model.native_state["widgetData"][&placement.id];
    let (top, bottom, accent) = palette(kind, dark, night(data));
    let dark = dark || kind == Kind::Weather;
    let opacity = extras.appearance.opacity.clamp(0.15, 1.);
    let stack = extras.stack_info.filter(|(_, count)| *count > 1);
    let area = allegro::snap::Rect2D::new(0., 0., bounds.width(), bounds.height());
    if let Some((_, count)) = stack {
        allegro::stack::paint_stack_depth_layers(ui.scene, area, count, dark);
    }
    let shape = draw::rounded_rect(bounds, WIDGET_RADIUS);
    ui.scene.push_clip_layer(Affine::IDENTITY, &shape);
    if let Some(wallpaper) = extras.wallpaper_crop.filter(|_| opacity < 1.) {
        draw::image(ui.scene, wallpaper, bounds, WIDGET_RADIUS);
    }
    let wash = Gradient::new_linear((0., 0.), (bounds.width() * 0.44, bounds.height())).with_stops([
        draw::alpha(top, opacity), draw::alpha(bottom, opacity),
    ]);
    ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &wash, None, &bounds);
    let mut card = Card {
        ui, bounds, dark,
        pad: 16.,
        ink: if dark { 0xD9FFFFFF } else { 0xD9000000 },
        secondary: if kind == Kind::Weather { 0xD9FFFFFF } else if dark { 0x8CFFFFFF } else { 0x80000000 },
        track: if dark { 0x14FFFFFF } else { 0x14000000 },
        accent: extras.appearance.accent.unwrap_or(accent),
    };
    let date = crate::desktop_cards::date();
    let stats = &model.native_state["widgetData"]["focusStats"];
    let metrics = || serde_json::from_value::<Metrics>(model.native_state["systemMetrics"].clone()).unwrap_or_default();
    let title = if placement.config.title.is_empty() { kind.label() } else { &placement.config.title };
    match kind {
        Kind::Clock => clock(&mut card, date, &placement.config.title),
        Kind::AnalogClock => analog(&mut card, date),
        Kind::WorldClock => world(&mut card, data),
        Kind::Todos => todos(&mut card, model, date, state, title),
        Kind::Today | Kind::Calendar => calendar(&mut card, model, date, kind == Kind::Today),
        Kind::Focus => focus(&mut card, model, stats),
        Kind::Music => music(&mut card, model, state),
        Kind::System => system(&mut card, &metrics(), model),
        Kind::Battery => battery(&mut card, &metrics(), date, title),
        Kind::Wireless => wireless(&mut card, &metrics()),
        Kind::SystemPro => pro(&mut card, &metrics(), extras),
        Kind::Storage => storage(&mut card, data, title),
        Kind::FocusStats => week(&mut card, stats, date, true),
        Kind::ScreenTime => week(&mut card, &model.native_state["screenTime"], date, false),
        Kind::ActivityRings => activity(&mut card, model, stats, date),
        Kind::Note => note(&mut card, placement, title),
        Kind::Anniversary | Kind::Schedule => event(&mut card, placement, date, title),
        Kind::Weather => weather(&mut card, placement, data),
        Kind::Dropzone => dropzone(&mut card, placement, extras, title),
        Kind::Launcher | Kind::AppFolder => launchers(&mut card, placement, extras, title),
        Kind::QuickDock => dock(&mut card, model, date),
        Kind::Quote => quote(&mut card, placement, extras.quote_index),
        Kind::PhotoFrame => photo(&mut card, placement, extras),
        Kind::Plugin => unreachable!(),
    }
    if matches!(kind, Kind::Anniversary | Kind::Schedule | Kind::Weather | Kind::Storage | Kind::WorldClock)
        || (kind == Kind::PhotoFrame && extras.photo_image.is_none()) {
        card.ui.hit(bounds, "编辑组件内容", Action::WidgetConfigure(placement.id.clone()), true);
    }
    if let Some((index, count)) = stack {
        allegro::stack::paint_stack_dots(card.ui.scene, area, index, count, card.accent);
        let middle = bounds.center().y;
        let reach = (count as f64 * 5.5).max(24.).min(middle);
        for (top, label, action) in [
            (middle - reach, "叠放上一页", Action::StackPrev(placement.id.clone())),
            (middle, "叠放下一页", Action::StackNext(placement.id.clone())),
        ] {
            card.ui.hit(rect(bounds.x1 - 16., top, 16., reach), label, action, true);
        }
    }
    card.ui.scene.pop_layer();
    card.ui.scene.stroke(&Stroke::new(1.), Affine::IDENTITY, draw::alpha(card.ink, 0.10), None,
        &draw::rounded_rect(bounds.inflate(-0.5, -0.5), WIDGET_RADIUS - 0.5));
}

fn date_label(date: Date) -> String { format!("{}月{}日", date.month, date.day) }
fn time_label(date: Date) -> String { format!("{:02}:{:02}", date.hour, date.minute) }
fn weekday(date: Date) -> String { format!("星期{}", DAYS[date.weekday()]) }
fn percent(value: Option<f64>) -> String {
    value.map(|number| format!("{number:.0}%")).unwrap_or_else(|| "—".into())
}

fn clock(card: &mut Card, date: Date, title: &str) {
    let center = card.bounds.center();
    let large = card.large();
    let size = if card.small() { 50. } else if large { 103. } else { 82. };
    let day = (6..18).contains(&date.hour);
    let label = if title.is_empty() { "本地时间" } else { title };
    let top = if large { 68. } else { 17. };
    card.centered(label, center.x, top, card.width(), if large { 19. } else { 13. }, 600, card.tint());
    card.centered(&time_label(date), center.x, center.y - size as f64 * 0.76, card.width(), size, 500, card.ink);
    let detail = format!("{}  {}", date_label(date), weekday(date));
    let width = card.ui.text.face_width(FONT, &detail, 13., 500);
    let left = center.x - (width + 22.) / 2.;
    let base = card.bounds.y1 - top - 19.;
    card.ui.icon(if day { Icon::Sun } else { Icon::Moon }, left, base, 18., if day { ORANGE } else { card.accent });
    card.text(&detail, left + 22., base, width + 1., 13., 500, card.secondary);
}

fn dial(card: &mut Card, center: (f64, f64), radius: f64, hour: u32, minute: u32, seconds: Option<u32>, dark: bool) {
    let (cx, cy) = center;
    let ink = if dark { 0xFAFAFD } else { 0x141416 };
    let bounds = rect(cx - radius, cy - radius, radius * 2., radius * 2.);
    card.ui.scene.draw_blurred_rounded_rect(Affine::translate((0., 2.)), bounds, draw::alpha(0x090913, 0.20), radius, 4.);
    draw::circle(card.ui.scene, cx, cy, radius, if dark { 0x101012 } else { 0xffffff });
    let marks = if radius >= 57. { 60 } else { 12 };
    for index in 0..marks {
        let angle = index as f64 * TAU / marks as f64;
        let point = |scale: f64| (cx + angle.sin() * radius * scale, cy - angle.cos() * radius * scale);
        let major = index % (marks / 12) == 0;
        draw::line(card.ui.scene, point(if major { 0.84 } else { 0.90 }), point(0.95),
            if major { ink } else { 0x96969C }, if major { 1.7 } else { 0.8 });
        if major && (marks == 60 || (radius >= 32. && index % 3 == 0)) {
            let (left, top) = point(if marks == 60 { 0.69 } else { 0.64 });
            let numeral = if index == 0 { 12 } else { index * 12 / marks };
            let size = (radius * 0.19).max(8.);
            card.centered(&numeral.to_string(), left, top - size * 0.72, radius * 0.56, size as f32, 600, ink);
        }
    }
    let mins = f64::from(minute) + f64::from(seconds.unwrap_or_default()) / 60.;
    let hours = f64::from(hour % 12) + mins / 60.;
    for (angle, length, width, color) in [
        (hours * TAU / 12., 0.48, (radius * 0.056).max(2.), ink),
        (mins * TAU / 60., 0.80, (radius * 0.040).max(1.5), ink),
        (f64::from(seconds.unwrap_or_default()) * TAU / 60., 0.91, 1.3, ORANGE),
    ].into_iter().take(if seconds.is_some() { 3 } else { 2 }) {
        draw::line(card.ui.scene, center, (cx + radius * length * angle.sin(), cy - radius * length * angle.cos()), color, width);
    }
    draw::circle(card.ui.scene, cx, cy, (radius * 0.041).max(1.8), ORANGE);
}

fn analog(card: &mut Card, date: Date) {
    let center = card.bounds.center();
    let radius = if card.large() { 133. } else { 75. };
    let left = if card.wide() { 89. } else { center.x };
    dial(card, (left, radius + 13.), radius, date.hour, date.minute, Some(date.second), card.dark);
    if !card.small() {
        let (middle, top) = if card.large() { (center.x, 282.) } else { (center.x + 83., 47.) };
        card.centered(&time_label(date), middle, top, 160., 32., 500, card.ink);
        card.centered(&format!("{}  {}", date_label(date), weekday(date)), middle, top + 48., 160., 13., 500, card.secondary);
    }
}

fn world(card: &mut Card, data: &Value) {
    let fallback = std::slice::from_ref(data);
    let clocks = data["clocks"].as_array().map(Vec::as_slice).unwrap_or(fallback);
    let count = clocks.len().min(4);
    if count == 0 || clocks.iter().all(|clock| !clock["clock"].is_string()) {
        card.empty(Icon::Plus, "世界时钟", "点按选择城市");
        return;
    }
    let columns = if card.wide() { count } else { count.min(2) };
    let pitch = card.width() / columns as f64;
    let row = (card.bounds.height() - 24.) / count.div_ceil(columns) as f64;
    let radius = (pitch * 0.45).min(row * if card.small() { 0.33 } else { 0.30 });
    for (index, clock) in clocks.iter().take(count).enumerate() {
        let center = card.pad + pitch * ((index % columns) as f64 + 0.5);
        let top = 12. + (index / columns) as f64 * row;
        let time = clock["clock"].as_str().unwrap_or("—");
        let city = clock["city"].as_str().unwrap_or("不可用");
        let middle = top + row * if card.small() { 0.38 } else { 0.47 };
        if let Some((hour, minute)) = time.split_once(':').and_then(|(hour, minute)| Some((hour.parse().ok()?, minute.parse().ok()?))) {
            dial(card, (center, middle), radius, hour, minute, None, !(6..18).contains(&hour));
        }
        if card.small() {
            card.centered(city, center, middle + radius + 2., pitch, 11., 500, card.ink);
        } else {
            card.centered(city, center, top + 3., pitch - 3., 14., 600, card.ink);
            card.centered(time, center, middle + radius + 6., pitch, 17., 500, card.secondary);
        }
    }
}

fn today_items(model: &Model, date: Date) -> (Now, Vec<&Todo>) {
    let now = Now { date: format!("{:04}-{:02}-{:02}", date.year, date.month, date.day), time: time_label(date) };
    let mut items: Vec<_> = model.todos.items.iter().filter(|item| item.daily || item.date == now.date).collect();
    items.sort_by_key(|item| &item.time);
    (now, items)
}

fn todos(card: &mut Card, model: &Model, date: Date, state: &ViewState, title: &str) {
    let (now, today) = today_items(model, date);
    let mut items: Vec<_> = today.into_iter().map(|item| (item, item.done(&now))).collect();
    items.extend(model.todos.items.iter().filter(|item| !item.daily && item.date != now.date && !item.done(&now)).map(|item| (item, false)));
    items.sort_by_key(|(item, done)| (*done, &item.date, &item.time));
    let pending = items.iter().filter(|(_, done)| !done).count();
    let pad = card.pad;
    let wide = card.wide();
    let badge = rect(pad, pad, 36., 36.);
    card.fill(badge, 18., card.accent);
    for index in 0..3 {
        let top = pad + 11. + index as f64 * 7.;
        draw::circle(card.ui.scene, pad + 10., top, 1.7, 0xffffff);
        card.fill(rect(pad + 15., top - 1., 12., 2.), 1., 0xffffff);
    }
    if wide {
        card.text(&pending.to_string(), pad, 78., 98., 39., 600, card.tint());
        card.text(title, pad, 133., 99., 15., 600, card.tint());
    } else {
        card.text(title, pad + 43., pad + 7., card.width() - 74., 14., 600, card.tint());
        card.right(&pending.to_string(), pad + 1., 31., 22., card.tint());
    }
    card.ui.hit(badge, "新建待办", Action::EditTodo(None), true);
    let rows = todo_rows(card.bounds.width(), card.bounds.height());
    let start = ((state.scroll / ROW).round() as usize).min(items.len().saturating_sub(rows));
    let left = if wide { 124. } else { pad };
    let width = card.bounds.x1 - pad - left;
    let first = if wide { 22. } else { 59. };
    if items.is_empty() {
        card.text("没有待办事项", left, card.bounds.center().y - 7., width, 14., 400, card.secondary);
    }
    for (index, (item, complete)) in items.iter().skip(start).take(rows).enumerate() {
        let top = first + index as f64 * ROW;
        let center = top + ROW / 2.;
        if *complete {
            draw::circle(card.ui.scene, left + 10., center, 9., card.accent);
            card.ui.icon(Icon::Check, left + 3., center - 7., 14., 0xffffff);
        } else {
            draw::outline_rounded(card.ui.scene, rect(left + 1., center - 9., 18., 18.), 9., if card.dark { 0x858589 } else { 0xB4B4BA }, 1.5);
        }
        card.text(&item.title, left + 28., center - 10., width - 28., 14., 400, if *complete { card.secondary } else { card.ink });
        if index + 1 < rows.min(items.len()) {
            card.fill(rect(left + 28., top + ROW, width - 28., 0.8), 0., card.track);
        }
        card.ui.hit(rect(left - 4., top, 31., ROW), "切换完成状态", Action::ToggleTodo(item.id.clone()), true);
        card.ui.hit(rect(left + 27., top, width - 27., ROW), "编辑待办", Action::EditTodo(Some(item.id.clone())), true);
    }
}

fn calendar(card: &mut Card, model: &Model, date: Date, agenda: bool) {
    let (now, rows) = today_items(model, date);
    let pad = card.pad;
    let wide = card.wide();
    if agenda || wide {
        let left = if wide && !agenda { 190. } else { pad };
        let title = format!("{}月  {}", date.month, weekday(date));
        card.text(&title, left, pad, 145., 14., 600, card.tint());
        card.text(&date.day.to_string(), left - 2., pad + 12., 132., if wide && agenda { 72. } else { 44. }, 400, card.ink);
        let column = if wide && agenda { 145. } else { left };
        let top = if wide && agenda { 20. } else { 95. };
        let width = card.bounds.x1 - pad - column;
        let pitch = if wide && !agenda { 31. } else { 45. };
        let limit = ((card.bottom() - top + 4.) / pitch).floor() as usize;
        let mut next = rows.into_iter().filter(|todo| !todo.done(&now)).peekable();
        if next.peek().is_none() {
            card.text("今天没有日程", column, top + 3., width, 13., 400, card.secondary);
        }
        for (index, item) in next.take(limit).enumerate() {
            let base = top + index as f64 * pitch;
            let time = if item.time.is_empty() { "全天" } else { &item.time };
            card.fill(rect(column, base + 2., 3., pitch - 10.), 1.5, [BLUE, PURPLE, ORANGE][index % 3]);
            if pitch < 40. {
                card.text(time, column + 10., base + 3., 39., 11., 500, card.secondary);
                card.text(&item.title, column + 51., base + 1., width - 51., 13., 500, card.ink);
            } else {
                card.text(&item.title, column + 12., base - 2., width - 12., 14., 600, card.ink);
                card.text(time, column + 12., base + 18., width - 12., 12., 400, card.secondary);
            }
            card.ui.hit(rect(column, base, width, pitch), "编辑待办", Action::EditTodo(Some(item.id.clone())), true);
        }
        if agenda { return; }
    }
    let width = if wide { 149. } else { card.width() };
    let pitch = width / 7.;
    let large = card.large();
    let first = if large { 84. } else { 49. };
    let weeks = (date.first_weekday() + date.days() as usize).div_ceil(7);
    let step = (card.bottom() - first + 3.) / weeks as f64;
    card.text(&format!("{}月", date.month), pad, if large { 16. } else { 11. }, width, if large { 23. } else { 14. }, 700, card.tint());
    for (index, day) in DAYS.into_iter().enumerate() {
        card.centered(day, pad + (index as f64 + 0.5) * pitch, first - if large { 26. } else { 17. }, pitch, if large { 14. } else { 10. }, 500, card.secondary);
    }
    let size = if large { 18. } else { 11. };
    for number in 1..=date.days() {
        let slot = date.first_weekday() + number as usize - 1;
        let center = pad + (slot % 7) as f64 * pitch + pitch / 2.;
        let top = first + (slot / 7) as f64 * step + step / 2.;
        let today = number == date.day;
        if today { draw::circle(card.ui.scene, center, top, (step * 0.48).min(size * 0.92), card.accent); }
        card.centered(&number.to_string(), center, top - size * 0.72, pitch, size as f32, 600,
            if today { 0xffffff } else if slot % 7 >= 5 { card.secondary } else { card.ink });
    }
}

fn event(card: &mut Card, placement: &Placement, date: Date, title: &str) {
    let config = &placement.config;
    let schedule = placement.kind == Kind::Schedule;
    let target = if schedule { widget_config::deadline_minutes(&config.deadline) } else { widget_config::date_ordinal(&config.date) };
    let Some(target) = target else {
        card.empty(if schedule { Icon::Focus } else { Icon::Heart }, title, "点按设置日期");
        return;
    };
    let today = widget_config::ordinal(date);
    let pad = card.pad;
    let large = card.large();
    let wide = card.wide();
    if schedule {
        let diff = target - today * 1440 - i64::from(date.hour * 60 + date.minute);
        let (day, time) = config.deadline.split_once(' ').unwrap_or(("", ""));
        let relative = match diff {
            0 => "现在开始".into(),
            value if value < 0 => "已过期".into(),
            1..=59 => format!("{diff} 分钟后"),
            60..=1439 => format!("{} 小时 {} 分钟后", diff / 60, diff % 60),
            _ => format!("{} 天后", target.div_euclid(1440) - today),
        };
        let top = if large { 44. } else { pad };
        card.text(day, pad, top, card.width(), 14., 600, card.tint());
        card.text(time, pad - 2., top + 15., card.width(), if large { 71. } else if wide { 40. } else { 31. }, 500, card.ink);
        let left = if wide { 157. } else { pad };
        let base = if wide { 43. } else if large { 188. } else { 84. };
        let width = card.bounds.x1 - pad - left - 12.;
        let line = if large { 36. } else { 23. };
        card.fill(rect(left, base + 2., 4., line * 3. - 4.), 2., card.accent);
        card.text(title, left + 12., base - 2., width, if large { 24. } else { 16. }, 600, card.ink);
        card.text(&relative, left + 12., base + line, width, if large { 18. } else { 13. }, 500, card.tint());
        card.text(&config.caption, left + 12., base + line * 2., width, if large { 16. } else { 12. }, 400, card.secondary);
    } else {
        let days = target - today;
        let label = if days == 0 { "就是今天" } else if days > 0 { "天后" } else { "天前" };
        let caption = if config.caption.is_empty() { title } else { &config.caption };
        let middle = card.bounds.center();
        let center = if wide { 92. } else { middle.x };
        let top = if large { 35. } else { 14. };
        card.ui.icon(Icon::Heart, center - 12., top, 24., card.accent);
        let count = days.abs().to_string();
        let size = (if large { 94. } else { 51. } as f32).min(card.width().min(if wide { 142. } else { 320. }) as f32 / (count.len() as f32 * 0.60));
        if days != 0 { card.centered(&count, center, if large { 60. } else { 34. }, if wide { 144. } else { card.width() }, size, 600, card.tint()); }
        if wide {
            card.centered(label, center, if days == 0 { 71. } else { 111. }, 125., 16., 600, card.tint());
            card.text(caption, 177., 51., card.width() - 158., 22., 600, card.ink);
            card.text(&config.date, 177., 91., card.width() - 158., 14., 400, card.secondary);
        } else {
            card.centered(&format!("{caption} · {label}"), center, if large { 206. } else { 103. }, card.width(), if large { 23. } else { 14. }, 600, card.ink);
            card.centered(&config.date, center, if large { 251. } else { 132. }, card.width(), 13., 400, card.secondary);
        }
    }
}

fn focus(card: &mut Card, model: &Model, stats: &Value) {
    let timer = model.current_timer();
    let value = timer.map(|item| item.clock()).filter(|text| !text.is_empty()).unwrap_or_else(|| "25:00".into());
    let progress = timer.map_or(0., |item| item.progress());
    let action = timer.map_or("resume", |item| item.primary_action());
    let (icon, label) = match action {
        "pause" => (Icon::Pause, "暂停"), "restart" => (Icon::Reset, "重新开始"),
        "next" => (Icon::Next, "下一阶段"), _ => (Icon::Play, "开始专注"),
    };
    let wide = card.wide();
    let large = card.large();
    let radius = if large { 100. } else { 63. };
    let center = (if wide { 89. } else { card.bounds.center().x }, radius + 25.);
    card.ring(center, radius, if large { 11. } else { 8. }, progress, card.accent);
    let size = (radius * if value.len() > 5 { 0.34 } else { 0.50 }) as f32;
    card.centered(&value, center.0, center.1 - size as f64 * 0.74 - if card.small() { 12. } else { 0. }, radius * 1.8, size, 500, card.ink);
    let button = if wide { rect(188., 106., 145., 41.) } else if large { rect(215., 281., 128., 46.) } else { rect(center.0 - 17., center.1 + 13., 34., 34.) };
    if !card.small() {
        let left = if wide { 188. } else { card.pad };
        let top = if wide { 24. } else { 265. };
        let name = timer.map(|item| item.name.as_str()).filter(|name| !name.is_empty()).unwrap_or("专注计时");
        card.text(name, left, top, 158., 19., 600, card.ink);
        if let Some(total) = stats["todayMs"].as_f64() {
            card.text(&format!("今天 {}", apple_desktop::usage_duration(total)), left, top + 31., 158., 13., 400, card.secondary);
        }
        let (round, rounds) = timer.map_or((1, 4), |item| (item.round, if item.mode == "pomodoro" { item.rounds } else { 0 }));
        for index in 0..rounds.min(16) {
            card.fill(rect(left + index as f64 * 9., top + 59., 6., 6.), 3., if index < round { card.accent } else { card.track });
        }
    }
    card.fill(button, button.height() / 2., if button.contains(card.ui.pointer) { card.tint() } else { card.accent });
    let offset = if card.small() { 0. } else { 35. };
    card.ui.icon(icon, button.center().x - offset - 10., button.center().y - 10., 20., 0xffffff);
    if !card.small() { card.text(label, button.center().x - 17., button.center().y - 10., 74., 14., 600, 0xffffff); }
    card.ui.hit(card.bounds, label, timer.map_or(Action::QuickFocus, |item| Action::Timer(item.id.clone(), action)), true);
}

fn music(card: &mut Card, model: &Model, state: &ViewState) {
    let pad = card.pad;
    let width = card.width();
    let small = card.small();
    let large = card.large();
    let duration = model.snapshot["track"]["durationSeconds"].as_f64().unwrap_or_default();
    let position = state.media_position.unwrap_or_default().max(0.);
    let size = if large { 176. } else { 48. };
    let art = rect(if large { (card.bounds.x1 - size) / 2. } else { pad }, pad, size, size);
    if let Some(cover) = &model.artwork {
        card.ui.scene.draw_blurred_rounded_rect(Affine::translate((0., 4.)), art, draw::alpha(0x151428, 0.24), size * 0.15, 7.);
        draw::image(card.ui.scene, &cover.image, art, size * 0.15);
    } else {
        card.fill(art, size * 0.15, card.track);
        card.ui.icon(Icon::Music, art.center().x - size * 0.24, art.center().y - size * 0.24, size * 0.48, card.accent);
    }
    let left = if large { pad } else { art.x1 + if small { 8. } else { 12. } };
    let top = if large { art.y1 + 8. } else { 21. };
    let available = pad + width - left;
    card.text(model.title(), left, top, available, if large { 17. } else { 13. }, 600, card.ink);
    card.text(model.artist(), left, top + if large { 26. } else { 19. }, available, if large { 13. } else { 11. }, 400, card.secondary);
    let rail = card.bottom() - 78.;
    if duration > 0. {
        let stamp = |time: f64| format!("{}:{:02}", time as u64 / 60, time as u64 % 60);
        let fraction = (position / duration).clamp(0., 1.);
        card.bar(rect(pad, rail, width, 6.), fraction, card.accent);
        if model.native_state["canSeek"] == true {
            let handle = rect(pad + (width - 20.) * fraction, rail - 5., 20., 16.);
            card.ui.scene.draw_blurred_rounded_rect(Affine::translate((0., 1.)), handle, draw::alpha(0, 0.25), 8., 2.);
            card.fill(handle, 8., 0xffffff);
            card.ui.hit(rect(pad, rail - 9., width, 24.), "调整播放进度", Action::MediaSeek(position), true);
        }
        card.text(&stamp(position.min(duration)), pad, rail + 13., 55., 10., 500, card.secondary);
        card.right(&format!("−{}", stamp((duration - position).max(0.))), rail + 13., 55., 10., card.secondary);
    }
    let center = card.bounds.center().x;
    let baseline = card.bottom() - 18.;
    for (index, (glyph, action, label)) in [
        (Icon::Prev, "previous", "上一首"),
        (if model.playing() { Icon::Pause } else { Icon::Play }, "toggle", "播放或暂停"),
        (Icon::Next, "next", "下一首"),
    ].into_iter().enumerate() {
        let axis = center + (index as f64 - 1.) * if small { 44. } else { 53. };
        let hit = rect(axis - 21., baseline - 21., 42., 42.);
        let hot = hit.contains(card.ui.pointer);
        if hot { card.fill(hit, 21., card.track); }
        let icon_size = if index == 1 { 27. } else { 20. };
        draw::apple_transport(card.ui.scene, glyph, axis - icon_size / 2., baseline - icon_size / 2., icon_size, if card.dark { 0xffffff } else { 0x252525 });
        card.ui.hit(hit, label, Action::Media(action), true);
    }
}

fn week(card: &mut Card, stats: &Value, date: Date, focus: bool) {
    let pad = card.pad;
    let title = if focus { "今日专注" } else { "屏幕使用时间" };
    let today = stats["todayMs"].as_f64();
    let amount = today.map(apple_desktop::usage_duration).unwrap_or_else(|| "—".into());
    card.heading(title, "过去 7 天");
    card.right(&amount, pad - 2., if card.small() { 71. } else { 140. }, if card.small() { 11. } else { 13. }, card.ink);
    let Some(week) = stats["week"].as_array().filter(|values| !values.is_empty()) else {
        card.text("暂无每周记录", pad, card.bottom() - 20., card.width(), 13., 400, card.secondary);
        return;
    };
    let values = &week[week.len().saturating_sub(7)..];
    let amounts: Vec<_> = values.iter().map(|entry| entry.as_f64().unwrap_or_default().max(0.)).collect();
    let peak = amounts.iter().copied().fold(1., f64::max);
    let average = amounts.iter().sum::<f64>() / amounts.len() as f64;
    let pitch = card.width() / 7.;
    let bottom = card.bottom() - 22.;
    let height = bottom - 62.;
    if !card.small() { card.right(&format!("日均 {}", apple_desktop::usage_duration(average)), pad + 17., 140., 11., card.secondary); }
    card.grid(rect(pad, 62., card.width(), height));
    for index in 0..7 {
        let center = pad + (index as f64 + 0.5) * pitch;
        let amount = (index + amounts.len()).checked_sub(7).map_or(0., |position| amounts[position]);
        let current = index == 6;
        let color = if current { card.accent } else { 0x99000000 | card.accent };
        let bar = height * amount / peak;
        if bar > 0. { card.fill(rect(center - pitch * 0.24, bottom - bar, pitch * 0.48, bar), 3., color); }
        card.centered(DAYS[(date.weekday() + 1 + index) % 7], center, bottom + 5., pitch, 11., 500, if current { card.tint() } else { card.secondary });
    }
}

fn activity(card: &mut Card, model: &Model, stats: &Value, date: Date) {
    let (now, todos) = today_items(model, date);
    let completed = todos.iter().filter(|item| item.done(&now)).count();
    let focus = stats["todayMs"].as_f64().unwrap_or_default() / 60_000.;
    let active = model.native_state["screenTime"]["todayMs"].as_f64().unwrap_or_default() / 60_000.;
    let wide = card.wide();
    let radius = if card.large() { 92. } else { 62. };
    let center = (if wide { 89. } else { card.bounds.center().x }, radius + 26.);
    let stroke = radius * 0.237;
    for (index, (label, value, goal, color)) in [
        ("专注", focus, 60., 0xFF2855), ("待办", completed as f64, todos.len() as f64, 0xA1F525), ("活跃", active, 240., 0x00DEF9),
    ].into_iter().enumerate() {
        let ring = radius - index as f64 * (stroke + 2.);
        card.ring(center, ring, stroke, value / goal.max(1.), color);
        if value > 0. {
            let angle = TAU * (value / goal.max(1.)).min(1.);
            draw::circle(card.ui.scene, center.0 + ring * angle.sin(), center.1 - ring * angle.cos(), stroke * 0.49, crate::themes::mix(color, 0xffffff, 0.21));
        }
        if !card.small() {
            let left = if wide { 183. } else { card.pad };
            let top = if wide { 27. } else { 232. } + index as f64 * 39.;
            card.text(label, left, top + 4., 50., 13., 500, card.ink);
            let unit = if index == 1 { "项" } else { "分" };
            let ink = if card.dark { color } else { crate::themes::mix(color, 0, 0.38) };
            card.right(&format!("{:.0}/{goal:.0} {unit}", value.floor()), top, 122., 17., ink);
        }
    }
}

fn used_storage(data: &Value) -> Option<f64> {
    let total = data["total"].as_f64().filter(|number| *number > 0.)?;
    Some((1. - data["free"].as_f64()? / total).clamp(0., 1.))
}

fn system(card: &mut Card, metrics: &Metrics, model: &Model) {
    let storage = model.native_state["widgetData"].as_object().and_then(|data| data.values().find_map(used_storage));
    let last = if let Some(fraction) = storage { ("磁盘", Some(fraction * 100.), ORANGE) } else { ("GPU", metrics.gpu_percent, PURPLE) };
    let pitch = card.width() / 3.;
    for (index, (label, value, color)) in [("CPU", metrics.cpu_percent, card.accent), ("内存", metrics.memory_percent, GREEN), last].into_iter().enumerate() {
        let amount = value.unwrap_or_default() / 100.;
        if card.small() {
            let top = card.pad + index as f64 * 51.;
            card.text(label, card.pad, top, 70., 13., 600, card.ink);
            card.right(&percent(value), top, 73., 14., card.ink);
            card.bar(rect(card.pad, top + 26., card.width(), 6.), amount, color);
        } else {
            let axis = card.pad + (index as f64 + 0.5) * pitch;
            let middle = if card.large() { 128. } else { 71. };
            card.ring((axis, middle), 41., 8., amount, color);
            card.centered(&percent(value), axis, middle - 15., pitch, 21., 600, card.ink);
            card.centered(label, axis, middle + 53., pitch, 14., 500, card.secondary);
        }
    }
    if card.large() { network(card, metrics.net_tx_kbps, metrics.net_rx_kbps); }
}

fn network(card: &mut Card, upload: Option<f64>, download: Option<f64>) {
    let width = card.width() / 2.;
    let top = card.bottom() - if card.large() { 55. } else { 17. };
    for (index, (label, rate)) in [("↑", upload), ("↓", download)].into_iter().enumerate() {
        let value = rate.map(|rate| if rate >= 1024. { format!("{:.1} MB/s", rate / 1024.) } else { format!("{rate:.0} KB/s") }).unwrap_or_else(|| "—".into());
        card.centered(&format!("{label}  {value}"), card.pad + width * (index as f64 + 0.5), top, width, if card.large() { 17. } else { 12. }, 500, card.secondary);
    }
}

fn pro(card: &mut Card, metrics: &Metrics, extras: &CardExtras) {
    let pro = extras.pro;
    let gpu = pro.and_then(|data| data.gpu_percent).or(metrics.gpu_percent);
    let pad = card.pad;
    let width = card.width();
    let chart = rect(pad, 57., width, card.bottom() - if card.large() { 164. } else { 86. });
    let history = pro.filter(|data| data.cpu_history.samples.len() > 1 || data.gpu_history.samples.len() > 1);
    card.heading("性能负载", if history.is_some() { "活动监视器" } else { "当前使用率" });
    if !card.small() { card.right(&format!("内存  {}", percent(metrics.memory_percent)), pad, 120., 12., card.secondary); }
    if let Some(data) = history {
        card.grid(chart);
        for (samples, color) in [(&data.cpu_history.samples, card.accent), (&data.gpu_history.samples, RED)] {
            if samples.len() < 2 { continue; }
            let mut curve = BezPath::new();
            let step = width / (samples.len() - 1) as f64;
            let mut previous = 0.;
            for (index, sample) in samples.iter().enumerate() {
                let axis = pad + step * index as f64;
                let top = chart.y1 - chart.height() * (sample / 100.).clamp(0., 1.);
                if index == 0 { curve.move_to((axis, top)); }
                else { curve.curve_to((axis - step * 0.55, previous), (axis - step * 0.45, top), (axis, top)); }
                previous = top;
            }
            card.ui.scene.stroke(&Stroke::new(1.4), Affine::IDENTITY, draw::color(color), None, &curve);
            curve.line_to((chart.x1, chart.y1));
            curve.line_to((chart.x0, chart.y1));
            curve.close_path();
            card.ui.scene.fill(Fill::NonZero, Affine::IDENTITY, draw::alpha(color, 0.23), None, &curve);
        }
    } else {
        for (index, (value, color)) in [(metrics.cpu_percent, card.accent), (gpu, RED)].into_iter().enumerate() {
            card.bar(rect(pad, chart.y0 + chart.height() * (0.2 + 0.5 * index as f64), width, 8.), value.unwrap_or_default() / 100., color);
        }
    }
    for (index, (name, value, color)) in [("CPU", metrics.cpu_percent, card.accent), ("GPU", gpu, RED)].into_iter().enumerate() {
        let left = pad + index as f64 * width / 2.;
        draw::circle(card.ui.scene, left + 4., chart.y1 + 20., 4., color);
        card.text(&format!("{name} {}", percent(value)), left + 13., chart.y1 + 12., width / 2. - 13., 11., 500, card.secondary);
    }
    if !card.small() {
        let rate = |value: Option<f64>| value.map(|speed| format!("{speed:.0} KB/s")).unwrap_or_else(|| "—".into());
        let up = rate(pro.and_then(|data| data.net_tx_kbps).or(metrics.net_tx_kbps));
        let down = rate(pro.and_then(|data| data.net_rx_kbps).or(metrics.net_rx_kbps));
        if card.large() { card.facts([("上传", up), ("下载", down)]); }
        else { card.right(&format!("↑ {up}   ↓ {down}"), pad + 17., 200., 11., card.secondary); }
    }
}

fn battery(card: &mut Card, metrics: &Metrics, date: Date, title: &str) {
    let level = metrics.battery_percent;
    let color = if level.is_some_and(|value| value < 20) { RED } else { card.accent };
    let status = match (level, metrics.external_power) {
        (None, _) => "未检测到电池", (_, Some(true)) => "已连接电源", (_, Some(false)) => "正在使用电池", _ => "供电状态未知",
    };
    let pad = card.pad;
    let width = card.width();
    let history = &metrics.battery_history;
    let recorded = history.iter().flatten().count() > 1 && history.len() == 24;
    let value = percent(level.map(f64::from));
    card.heading(title, if recorded { "过去 24 小时" } else { status });
    if recorded {
        let bottom = card.bottom() - if card.small() { 25. } else if card.large() { 100. } else { 69. };
        let chart = rect(pad, 57., width, bottom - 57.);
        card.grid(chart);
        let pitch = width / 24.;
        for (index, sample) in history.iter().enumerate() {
            let left = pad + index as f64 * pitch;
            if let Some(sample) = sample {
                let height = chart.height() * f64::from(*sample) / 100.;
                card.fill(rect(left + pitch * 0.17, bottom - height, pitch * 0.66, height), 2., if *sample <= 20 { ORANGE } else if index == 23 { card.accent } else { 0x99000000 | card.accent });
            }
            if index % 6 == 0 { card.text(&format!("{:02}", (date.hour + 1 + index as u32) % 24), left, bottom + 4., 29., 10., 500, card.secondary); }
        }
        if card.small() { card.right(&value, pad, 55., 14., card.ink); }
        else { card.facts([("当前电量", value), ("供电状态", status.into())]); }
    } else {
        let center = card.bounds.center();
        let axis = if card.wide() { center.x + 69. } else { center.x };
        let top = if card.small() { 68. } else { center.y - 10. };
        let body = rect(axis - 50., top, 96., 42.);
        draw::outline_rounded(card.ui.scene, body, 11., if card.dark { 0x929294 } else { 0xACACAF }, 2.);
        card.fill(rect(body.x1 + 3., top + 14., 4., 14.), 2., 0xACACAF);
        if let Some(level) = level.filter(|value| *value > 0) {
            card.fill(rect(body.x0 + 4., top + 4., 88. * f64::from(level) / 100., 34.), 7., color);
        }
        card.centered(&value, if card.wide() { 95. } else { axis }, if card.wide() { top - 6. } else { top + 50. }, 139., if card.small() { 26. } else { 36. }, 500, card.ink);
    }
}

fn wireless(card: &mut Card, metrics: &Metrics) {
    let devices: Vec<_> = metrics.wireless_devices.iter().filter(|device| device.connected).collect();
    if devices.is_empty() {
        card.empty(Icon::Volume, "无线设备", "暂无已连接设备");
        return;
    }
    let small = card.small();
    let columns = if small { 1 } else if card.large() { 2 } else { devices.len().min(4) };
    let pitch = card.width() / columns as f64;
    let rows = if small { 3 } else if card.large() { 2 } else { 1 };
    for (index, device) in devices.into_iter().take(rows * columns).enumerate() {
        let level = device.battery_percent;
        let color = if level.is_some_and(|value| value <= 20) { RED } else { card.accent };
        let axis = if small { 36. } else { card.pad + pitch * ((index % columns) as f64 + 0.5) };
        let top = card.pad + (index / columns) as f64 * (card.bounds.height() - 2. * card.pad) / rows as f64;
        let radius = if small { 18. } else { (pitch * 0.38).min(37.) };
        let center = top + radius + 5.;
        card.ring((axis, center), radius, radius * 0.18, f64::from(level.unwrap_or_default()) / 100., color);
        apple_desktop::device_icon(card.ui, (axis - 12., center - 12.), &device.kind, card.ink);
        if small {
            card.text(&device.name, 63., top + 4., card.width() - 47., 12., 500, card.ink);
            card.text(&percent(level.map(f64::from)), 63., top + 23., card.width() - 47., 12., 400, card.secondary);
        } else {
            card.centered(&percent(level.map(f64::from)), axis, top + 85., pitch, 21., 500, card.ink);
            card.centered(&device.name, axis, top + 118., pitch - 5., 12., 400, card.secondary);
        }
    }
}

fn storage(card: &mut Card, data: &Value, title: &str) {
    let Some(fraction) = used_storage(data) else { card.empty(Icon::Folder, title, "点按选择磁盘"); return; };
    let total = data["total"].as_f64().unwrap_or_default() / 1e9;
    let free = data["free"].as_f64().unwrap_or_default() / 1e9;
    let drive = data["drive"].as_str().unwrap_or("").trim_end_matches('\\');
    let used = total * fraction;
    let color = if fraction > 0.9 { RED } else { card.accent };
    let pad = card.pad;
    card.heading(&format!("{title}  {drive}"), &format!("已用 {used:.0} GB / {total:.0} GB"));
    if !card.small() { card.right(&percent(Some(fraction * 100.)), pad, 68., 13., card.secondary); }
    let bar = rect(pad, 62., card.width(), 12.);
    card.fill(bar, 4., card.track);
    if fraction > 0. { card.fill(rect(pad, 62., card.width() * fraction, 12.), 4., color); }
    for (index, (label, number, tint)) in [("已使用", used, color), ("可用", free, 0x98989D)].into_iter().enumerate() {
        let top = 90. + index as f64 * if card.large() { 50. } else { 36. };
        draw::circle(card.ui.scene, pad + 5., top + 9., 4., tint);
        card.text(label, pad + 16., top, 60., 13., 500, card.ink);
        card.right(&format!("{number:.1} GB"), top, card.width() - 58., 12., card.secondary);
        if index == 0 { card.fill(rect(pad + 16., top + 27., card.width() - 16., 1.), 0., card.track); }
    }
    if card.large() { card.facts([("总容量", format!("{total:.1} GB")), ("可用比例", percent(Some((1. - fraction) * 100.)))]); }
}

fn weather_icon(card: &mut Card, data: &Value, center: (f64, f64), size: f64) {
    let Some(code) = data["code"].as_u64() else { return; };
    let (cx, cy) = center;
    if code <= 2 {
        let shift = if code == 0 { 0. } else { size * 0.19 };
        if night(data) {
            card.ui.icon(Icon::Moon, cx + shift - size * 0.35, cy - shift - size * 0.35, size * 0.70, 0xffffff);
        } else if size > 30. && code != 0 {
            apple_desktop::paint_weather_sun_cloud(card.ui.scene, center, true);
            return;
        } else {
            draw::circle(card.ui.scene, cx + shift, cy - shift, size * if code == 0 { 0.36 } else { 0.26 }, 0xFFDB48);
        }
        if code == 0 { return; }
    }
    let cloud = cy + if code >= 45 { -0.08 } else { 0.11 } * size;
    for (offset, height, radius) in [(-0.25, 0., 0.16), (-0.05, -0.10, 0.26), (0.19, -0.02, 0.18)] {
        draw::circle(card.ui.scene, cx + offset * size, cloud + height * size, radius * size, 0xffffff);
    }
    card.fill(rect(cx - size * 0.25, cloud, size * 0.45, size * 0.16), 0., 0xffffff);
    if code >= 51 {
        for offset in [-0.19, 0., 0.19] {
            let left = cx + offset * size;
            if matches!(code, 71..=77 | 85..=86) { draw::circle(card.ui.scene, left, cy + size * 0.27, size * 0.055, 0xffffff); }
            else { draw::line(card.ui.scene, (left, cy + size * 0.17), (left - size * 0.06, cy + size * 0.34), 0x91E6FF, size * 0.065); }
        }
    }
}

fn weather(card: &mut Card, placement: &Placement, data: &Value) {
    let city = data["city"].as_str().filter(|city| !city.is_empty()).unwrap_or(&placement.config.city);
    let Some(degrees) = data["temperature"].as_f64() else {
        card.empty(Icon::Sun, if city.is_empty() { "天气" } else { city }, if data["loading"] == true { "正在更新天气" } else { "点按选择城市" });
        return;
    };
    let condition = data["condition"].as_str().map(str::to_owned).or_else(|| data["code"].as_u64().map(|code| apple_desktop::weather_condition(code as u32))).unwrap_or_default();
    let range = match (data["high"].as_f64(), data["low"].as_f64()) {
        (Some(high), Some(low)) => format!("最高 {high:.0}°  最低 {low:.0}°"), _ => String::new(),
    };
    let pad = card.pad;
    let large = card.large();
    let small = card.small();
    let width = card.width();
    card.text(city, pad, pad - 5., if small { width } else { width - 134. }, 17., 600, card.ink);
    card.text(&format!("{degrees:.0}°"), pad - 2., pad + 11., width, if large { 70. } else { 44. }, 400, card.ink);
    if small {
        weather_icon(card, data, (card.bounds.x1 - 42., 67.), 42.);
        card.text(&condition, pad, 110., width, 15., 600, card.ink);
        card.text(&range, pad, 136., width, 12., 500, card.ink);
        return;
    }
    weather_icon(card, data, (card.bounds.x1 - 44., if large { 54. } else { 29. }), 39.);
    let base = if large { 82. } else { 48. };
    card.right(&condition, base, 160., 14., card.ink);
    card.right(&range, base + 21., 160., 12., card.ink);
    let top = if large { 160. } else { 97. };
    card.fill(rect(pad, top - 6., width, 1.), 0., card.track);
    if let Some(hours) = data["hourlyTemperature"].as_array().filter(|hours| !hours.is_empty()) {
        let pitch = width / hours.len().min(6) as f64;
        for (index, hour) in hours.iter().take(6).enumerate() {
            let (Some(time), Some(value)) = (hour["hour"].as_str(), hour["value"].as_f64()) else { continue; };
            let axis = pad + pitch * (index as f64 + 0.5);
            card.centered(&format!("{time}时"), axis, top, pitch, 11., 500, card.secondary);
            weather_icon(card, hour, (axis, top + if large { 44. } else { 30. }), if large { 32. } else { 23. });
            card.centered(&format!("{value:.0}°"), axis, top + if large { 67. } else if hour["code"].is_number() { 44. } else { 30. }, pitch, 14., 600, card.ink);
        }
    } else { card.text("暂无逐小时气温", pad, top + 17., width, 13., 400, card.secondary); }
    if large {
        card.fill(rect(pad, 277., width, 1.), 0., card.track);
        let detail = data["precipitation"].as_array().into_iter().flatten().filter_map(|window| {
            Some(format!("{}  {:.0}%", window["startLabel"].as_str()?, window["probability"].as_f64()?))
        }).take(2).collect::<Vec<_>>().join("    ");
        card.text(if detail.is_empty() { "暂无降水时段数据" } else { "降水概率" }, pad, 289., width, 13., 500, card.secondary);
        card.text(&detail, pad, 315., width, 14., 600, card.ink);
    }
}

fn paragraph(card: &mut Card, value: &str, bounds: Rect, size: f32, weight: u16, balance: bool) {
    let line = f64::from(size) * 1.48;
    let rows = (bounds.height() / line).floor().max(1.) as usize;
    let mut top = bounds.y0;
    let mut remaining = value.trim();
    let mut width = bounds.width();
    if balance {
        let total = card.ui.text.face_width(FONT, remaining, size, weight);
        let count = (total / width).ceil().clamp(1., rows as f64);
        width = width.min((total / count / size as f64).ceil() * size as f64 + 1.);
    }
    for index in 0..rows {
        if remaining.is_empty() { break; }
        let mut end = 0;
        for (offset, character) in remaining.char_indices() {
            if character == '\n' { break; }
            let next = offset + character.len_utf8();
            if card.ui.text.face_width(FONT, &remaining[..next], size, weight) > width && offset > 0 { break; }
            end = next;
        }
        if end == 0 { break; }
        let last = index + 1 == rows && end < remaining.len();
        let mut text = remaining[..end].to_owned();
        if last {
            text.pop();
            text.push('…');
        }
        card.text(&text, bounds.x0, top, bounds.width(), size, weight, card.ink);
        remaining = remaining[end..].trim_start();
        top += line;
    }
}

fn note(card: &mut Card, placement: &Placement, title: &str) {
    let pad = card.pad;
    let value = placement.config.text.trim();
    let width = card.width();
    let header = rect(0., 0., card.bounds.x1, 42.);
    card.fill(rect(pad, 41., width, 1.), 0., card.track);
    card.fill(rect(pad, 17., 12., 12.), 3., card.accent);
    card.text(title, pad + 19., 13., width - 49., 13., 600, card.ink);
    let right = card.bounds.x1 - pad;
    draw::outline_rounded(card.ui.scene, rect(right - 18., 14., 15., 15.), 3., card.tint(), 1.5);
    draw::line(card.ui.scene, (right - 12., 23.), (right - 1., 12.), card.tint(), 2.5);
    let action = || Action::NoteInlineEdit(placement.id.clone());
    card.ui.hit(header, "原地编辑便签", action(), true);
    let prefix = ["- [ ] ", "- [x] ", "- [X] "];
    if value.lines().any(|line| prefix.iter().any(|marker| line.trim_start().starts_with(marker))) {
        let rows = ((card.bottom() - 51.) / 26.).floor() as usize;
        for (index, raw) in placement.config.text.lines().take(rows).enumerate() {
            let line = raw.trim_start();
            let top = 52. + index as f64 * 26.;
            let hit = rect(pad, top - 2., width, 26.);
            if let Some(rest) = prefix.iter().find_map(|marker| line.strip_prefix(marker)) {
                let done = !line.starts_with("- [ ] ");
                if done {
                    draw::circle(card.ui.scene, pad + 8., top + 10., 8., card.accent);
                    card.ui.icon(Icon::Check, pad + 1., top + 3., 14., 0xffffff);
                } else { draw::outline_rounded(card.ui.scene, rect(pad, top + 2., 16., 16.), 8., card.accent, 1.5); }
                card.text(rest, pad + 24., top, width - 24., 14., 400, if done { card.secondary } else { card.ink });
                card.ui.hit(hit, "切换便签待办", Action::NoteToggleCheck(placement.id.clone(), index), true);
            } else {
                card.text(line, pad, top, width, 14., 500, card.ink);
                card.ui.hit(hit, "原地编辑便签", action(), true);
            }
        }
        return;
    }
    let body = if value.is_empty() { "点按写下新便签" } else { value };
    let mut content = body;
    while let Some((before, token)) = content.rsplit_once(char::is_whitespace) {
        if !token.starts_with('#') || token.len() < 2 { break; }
        content = before.trim_end();
    }
    let tags = body[content.len()..].trim();
    let bottom = card.bottom() - if tags.is_empty() { 0. } else { 23. };
    paragraph(card, content, rect(pad, 54., width, bottom - 54.), if card.large() { 18. } else { 14. }, 400, false);
    card.text(tags, pad, card.bottom() - 17., width, 12., 500, card.tint());
    card.ui.hit(rect(0., header.y1, card.bounds.x1, card.bounds.y1 - header.y1), "原地编辑便签", action(), true);
}

fn quote(card: &mut Card, placement: &Placement, index: usize) {
    const QUOTES: [&str; 6] = [
        "把复杂留给自己，把简单交给时间。", "把注意留给创造，琐碎交由顺手的工具。",
        "好的界面隐于背景之中，只在需要时亮起。", "慢慢来，稳稳做完今天最重要的一件事。",
        "光线穿过透明的边缘，时间也有了形状。", "整齐的桌面，是清醒思绪的起点。",
    ];
    let config = &placement.config;
    let (value, author) = if config.text.trim().is_empty() { (QUOTES[index % QUOTES.len()], "点屿") }
        else { (config.text.as_str(), if config.caption.is_empty() { "个人日签" } else { &config.caption[..] }) };
    let large = card.large();
    let pad = card.pad + if large { 10. } else { 0. };
    let top = if large { 90. } else { 44. };
    let size = if large { 28. } else if card.small() { 16. } else { 21. };
    card.text("“", pad - 14., 5., 88., if large { 85. } else { 46. }, 700, card.tint());
    paragraph(card, value, rect(pad, top, card.bounds.x1 - 2. * pad, card.bottom() - 29. - top), size, 500, true);
    card.right(&format!("—  {author}"), card.bottom() - 19., card.width(), 13., card.secondary);
    card.ui.hit(card.bounds, "切换日签语录", Action::QuoteNext(placement.id.clone()), true);
}

fn photo(card: &mut Card, placement: &Placement, extras: &CardExtras) {
    let bounds = card.bounds;
    if let Some(image) = extras.photo_image {
        draw::image(card.ui.scene, image, bounds, WIDGET_RADIUS);
        card.ui.hit(bounds, "切换下一张照片", Action::PhotoNext(placement.id.clone()), true);
        if !placement.config.caption.is_empty() {
            let scrim = Gradient::new_linear((0., bounds.y1 - 80.), (0., bounds.y1)).with_stops([
                draw::alpha(0x101327, 0.), draw::alpha(0x101327, 0.68),
            ]);
            card.ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &scrim, None, &bounds);
            card.text(&placement.config.caption, card.pad, card.bottom() - 21., card.width(), 15., 600, 0xffffff);
        }
    } else {
        let center = bounds.center();
        let scale = if card.large() { 1.6 } else { 1. };
        for (index, color) in [0xFFB41C, 0xFF7D29, 0xFF4160, 0xCB57BC, 0x5F84F4, 0x20BADD, 0x5DC844, 0xC3D32C].into_iter().enumerate() {
            let transform = Affine::translate((center.x, center.y - 20.)) * Affine::scale(scale) * Affine::rotate(index as f64 * TAU / 8.);
            card.ui.scene.fill(Fill::NonZero, transform, draw::alpha(color, 0.82), None, &draw::rounded_rect(rect(-10., -35., 20., 33.), 10.));
        }
        card.centered("添加照片", center.x, center.y + scale * 29., card.width(), 15., 600, card.ink);
        card.centered("拖入照片或文件夹", center.x, center.y + scale * 29. + 23., card.width(), 12., 400, card.secondary);
    }
}

fn dropzone(card: &mut Card, placement: &Placement, extras: &CardExtras, title: &str) {
    let files = extras.dropzone_items;
    if files.is_empty() { card.empty(Icon::Import, title, "拖入文件以暂存"); return; }
    let pad = card.pad;
    card.text(&format!("{title}  {}", files.len()), pad, pad, card.width() - 46., 14., 600, card.ink);
    card.right("清空", pad, 42., 13., card.tint());
    card.ui.hit(rect(card.bounds.x1 - pad - 44., pad - 4., 44., 28.), "清空暂存文件", Action::DropzoneClear(placement.id.clone()), true);
    let rows = ((card.bottom() - 46.) / 36.).floor() as usize;
    for (index, file) in files.iter().take(rows).enumerate() {
        let top = 48. + index as f64 * 36.;
        card.ui.icon(Icon::Folder, pad, top + 3., 25., card.accent);
        card.text(&file.name, pad + 34., top + 6., card.width() - 34., 13., 500, card.ink);
        card.ui.hit(rect(pad, top, card.width(), 36.), "打开暂存文件", Action::DropzoneOpen(placement.id.clone(), index), true);
    }
}

fn launchers(card: &mut Card, placement: &Placement, extras: &CardExtras, title: &str) {
    let config = &placement.config;
    if placement.kind == Kind::Launcher {
        if config.target.trim().is_empty() {
            card.empty(Icon::Plus, "添加快捷方式", "选择应用、文件夹或网页");
            card.ui.hit(card.bounds, "添加快捷方式", Action::WidgetConfigure(placement.id.clone()), true);
        } else {
            let target = config.target.trim_end_matches(['/', '\\']).rsplit(['/', '\\']).next().unwrap_or("");
            card.empty(Icon::Arrow, if config.title.is_empty() { target } else { title }, "点按打开");
            card.ui.hit(card.bounds, "打开快捷方式", Action::WidgetLaunch(placement.id.clone()), true);
        }
        return;
    }
    let entries = apple_desktop::app_folder_entries(config);
    let nine = config.caption.trim() == "9";
    let columns = if nine { 3 } else if card.wide() { 4 } else { 2 };
    let count = if nine { 9 } else { 4 };
    let pitch = card.width() / columns as f64;
    let row = (card.bounds.height() - 49.) / (count / columns) as f64;
    let size = (pitch.min(row) * 0.76).min(88.);
    for (index, entry) in entries.iter().take(count).enumerate() {
        let cell = rect(card.pad + (index % columns) as f64 * pitch, 12. + (index / columns) as f64 * row, pitch, row);
        let tile = rect(cell.center().x - size / 2., cell.center().y - size / 2., size, size);
        let hovered = cell.contains(card.ui.pointer);
        apple_desktop::paint_app_squircle(card.ui, tile, size * 0.24, entry, hovered, extras.app_folder_icons);
        card.ui.hit(cell, &entry.name, Action::AppFolderLaunch(placement.id.clone(), index), true);
    }
    let toggle = rect(card.pad, card.bounds.height() - 33., card.width(), 24.);
    let label = if toggle.contains(card.ui.pointer) { if nine { "切换为四宫格" } else { "切换为九宫格" } } else { title };
    card.centered(label, toggle.center().x, toggle.y0, card.width(), 12., 600, card.secondary);
    card.ui.hit(toggle, "切换文件夹网格", Action::AppFolderToggleGrid(placement.id.clone()), true);
}

fn dock(card: &mut Card, model: &Model, date: Date) {
    let (now, todos) = today_items(model, date);
    let pending = todos.iter().filter(|todo| !todo.done(&now)).count();
    let time = model.current_timer().map(|item| item.clock()).filter(|value| !value.is_empty()).unwrap_or_else(|| "25:00".into());
    let focus = model.current_timer().map_or(Action::QuickFocus, |item| Action::Timer(item.id.clone(), item.primary_action()));
    let tiles = [
        ("专注", time, Icon::Focus, ORANGE, focus),
        ("待办", format!("{pending} 项"), Icon::Check, GREEN, Action::Navigate(Page::Todos)),
        ("播放或暂停", if model.playing() { "暂停" } else { "播放" }.into(), if model.playing() { Icon::Pause } else { Icon::Play }, 0xFF375F, Action::Media("toggle")),
        ("下一曲", "下一曲".into(), Icon::Next, PURPLE, Action::Media("next")),
    ];
    let columns = if card.wide() { 4 } else { 2 };
    let width = card.width() / columns as f64;
    let height = (card.bounds.y1 - 2. * card.pad) / (4 / columns) as f64;
    for (index, (label, value, icon, color, action)) in tiles.into_iter().enumerate() {
        let tile = rect(card.pad + (index % columns) as f64 * width, card.pad + (index / columns) as f64 * height, width, height);
        let center = tile.center();
        let radius = width.min(height) * if card.small() { 0.28 } else { 0.36 };
        let top = center.y - if card.small() { 10. } else { 14. };
        let hovered = tile.contains(card.ui.pointer);
        card.fill(rect(center.x - radius, top - radius, radius * 2., radius * 2.), radius, if hovered { color } else { 0x27000000 | color });
        card.ui.icon(icon, center.x - radius * 0.55, top - radius * 0.55, radius * 1.1, if hovered { 0xffffff } else { color });
        card.centered(&value, center.x, top + radius + if card.small() { 4. } else { 10. }, width, if card.small() { 11. } else { 14. }, 600, card.ink);
        card.ui.hit(tile, label, action, true);
    }
}
