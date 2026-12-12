//! 精工桌面组件家族：柔和光学渐层外壳、双层微光描边、微容器层次排版与全尺寸自适应几何。
use crate::{
    draw::{self, rect, Icon},
    model::{Action, Model, Page},
    themes::mix,
    views::ViewState,
    widget_extras::text_lines,
    widgets::Ui,
};
use allegro::{
    efficiency::{DropItem, NoteEdit},
    stack::{paint_stack_depth_layers, paint_stack_dots},
    telemetry::ProTelemetry,
    theme::{self as allegro_theme, paint_micro_dot_grid, WidgetAppearance},
};
use dotisle_domain::{
    desktop_widgets::{Kind, Metrics, Size},
    widget_config,
};
use vello::{
    kurbo::{Affine, BezPath, Rect, RoundedRect, Stroke},
    peniko::{Fill, Gradient, ImageData},
};

/// Allegro 画布注入到桌面组件渲染管线的扩展上下文。
#[derive(Default)]
pub struct CardExtras<'a> {
    /// 是否由 Allegro 引擎接管材质底壳与五套视觉主题绘制。
    pub use_allegro_shell: bool,
    /// 组件的材质、皮肤与不透明度外观配置。
    pub appearance: WidgetAppearance,
    /// 为 `Acrylic` 材质裁切模糊后的桌面壁纸区域纹理。
    pub wallpaper_crop: Option<&'a ImageData>,
    /// 当前正在进行原地编辑的便签草稿。
    pub note_edit: Option<&'a NoteEdit>,
    /// 当前文件中的 `Dropzone` 暂存条目切片。
    pub dropzone_items: &'a [DropItem],
    /// `PhotoFrame` 当前展示的图片数据。
    pub photo_image: Option<&'a ImageData>,
    /// `PhotoFrame` 游标与总数 `(current_index, total_count)`。
    pub photo_meta: (usize, usize),
    /// 图标缓存及当前画布的物理像素缩放比例。
    pub app_folder_icons: Option<(&'a crate::app_folder_icons::AppFolderIcons, f64)>,
    /// 实时性能探针状态（GPU、网卡吞吐与 30 点波形）。
    pub pro: Option<&'a ProTelemetry>,
    /// 智能叠放状态 `(active_index, total_members)`。
    pub stack_info: Option<(usize, usize)>,
    /// 杂志日签当前语录索引。
    pub quote_index: usize,
    /// 直接透传的组件配置，不依赖桌面列表查找。
    pub config_override: Option<&'a widget_config::Config>,
}

fn is_dark_scheme(s: &dotisle_domain::monet::Scheme) -> bool {
    let r = (s.surface >> 16) & 0xff;
    let g = (s.surface >> 8) & 0xff;
    let b = s.surface & 0xff;
    (r * 299 + g * 587 + b * 114) < 128_000
}

fn kind_accent(kind: Kind, blue: u32, dark: bool) -> u32 {
    let tokens = dotisle_render::tokens::ThemeTokens::for_theme(dark);
    match kind {
        Kind::Focus | Kind::FocusStats => tokens.sem_focus & 0x00FF_FFFF,
        Kind::ScreenTime => blue,
        Kind::Todos | Kind::Today => tokens.sem_health & 0x00FF_FFFF,
        Kind::Calendar => 0xEA5858,
        Kind::Weather => 0x389BFF,
        Kind::Note => 0xE2AF38,
        Kind::Battery => 0x34C77B,
        Kind::PhotoFrame => 0xF59E0B,
        Kind::Dropzone => 0x06B6D4,
        Kind::SystemPro => 0x10B981,
        Kind::AnalogClock => 0xFF9F0A,
        Kind::ActivityRings => 0xFA114F,
        Kind::QuickDock => 0x0A84FF,
        Kind::Quote => 0x8E8E93,
        Kind::AppFolder => 0x007AFF,
        _ => blue,
    }
}

/// 应用文件夹内单个可启动应用条目（图标配色与内置矢量类型）。
#[derive(Clone, Debug)]
pub struct AppFolderEntry {
    pub name: String,
    pub target: String,
    pub icon_path: Option<String>,
    pub grad_top: u32,
    pub grad_bot: u32,
    pub glyph: AppGlyph,
}

/// 内置手绘 Apple 风格应用图标矢量类型。
#[derive(Clone, Copy, Debug)]
pub enum AppGlyph {
    Folder,
    Terminal,
    Browser,
    Settings,
    Note,
    Calc,
    Capture,
    Monitor,
    Clock,
    Initial(char),
}

/// 解析应用文件夹的展示与启动条目（默认内置 9 款常用 Windows 高频应用，支持自定义/拖放列表）。
pub fn app_folder_entries(config: &widget_config::Config) -> Vec<AppFolderEntry> {
    let defaults = [
        ("文件", "explorer.exe", 0x5AC8FA, 0x007AFF, AppGlyph::Folder),
        ("终端", "wt.exe", 0x48484A, 0x1C1C1E, AppGlyph::Terminal),
        ("浏览器", "msedge.exe", 0x34D399, 0x0284C7, AppGlyph::Browser),
        ("设置", "ms-settings:", 0xAEAEB2, 0x636366, AppGlyph::Settings),
        ("记事本", "notepad.exe", 0xFCD34D, 0xF59E0B, AppGlyph::Note),
        ("计算器", "calc.exe", 0x6B7280, 0x1F2937, AppGlyph::Calc),
        ("截图", "ms-screenclip:", 0xFB7185, 0x9333EA, AppGlyph::Capture),
        ("性能", "taskmgr.exe", 0x34D399, 0x059669, AppGlyph::Monitor),
        ("时钟", "ms-clock:", 0x818CF8, 0x4F46E5, AppGlyph::Clock),
    ];
    const CUSTOM_PALETTE: [(u32, u32); 6] = [
        (0x60A5FA, 0x2563EB),
        (0x34D399, 0x059669),
        (0xFBBF24, 0xEA580C),
        (0xF472B6, 0xDB2777),
        (0xA78BFA, 0x7C3AED),
        (0x38BDF8, 0x0284C7),
    ];

    let mut out = Vec::new();
    for raw in config.items.iter().take(9) {
        let trimmed = raw.trim();
        if trimmed.is_empty() {
            continue;
        }
        let mut parts = trimmed.splitn(3, '|').map(str::trim);
        let first = parts.next().unwrap_or_default();
        let (name, target) = if let Some(target) = parts.next() {
            (first.to_string(), target.to_string())
        } else {
            let label = std::path::Path::new(trimmed)
                .file_stem()
                .and_then(|s| s.to_str())
                .unwrap_or(trimmed)
                .to_string();
            (label, trimmed.to_string())
        };
        let hash = name.bytes().fold(0usize, |acc, b| acc.wrapping_mul(31).wrapping_add(b as usize));
        let (gt, gb) = CUSTOM_PALETTE[hash % CUSTOM_PALETTE.len()];
        let ch = name.chars().next().unwrap_or('A').to_ascii_uppercase();
        out.push(AppFolderEntry {
            name,
            target,
            icon_path: parts.next().filter(|path| !path.is_empty()).map(str::to_owned),
            grad_top: gt,
            grad_bot: gb,
            glyph: AppGlyph::Initial(ch),
        });
    }

    for (name, target, gt, gb, glyph) in defaults {
        if out.len() >= 9 {
            break;
        }
        if !out.iter().any(|e| e.target.eq_ignore_ascii_case(target)) {
            out.push(AppFolderEntry {
                name: name.into(),
                target: target.into(),
                icon_path: None,
                grad_top: gt,
                grad_bot: gb,
                glyph,
            });
        }
    }
    out
}

/// 精工桌面小组件光学底面：细腻垂直光学渐层 + 外轮廓边线 + 顶部柔和内高光边
fn paint_shell(ui: &mut Ui, r: Rect, accent: u32, dark: bool) {
    let s = ui.s;
    let top_rgb = if dark {
        mix(mix(s.container, 0xFFFFFF, 0.055), accent, 0.04)
    } else {
        mix(mix(s.container, 0xFFFFFF, 0.56), accent, 0.025)
    };
    let bot_rgb = if dark {
        mix(s.container, 0x05070B, 0.14)
    } else {
        mix(s.container, 0xE2E8F0, 0.22)
    };
    let grad = Gradient::new_linear((r.x0, r.y0), (r.x0, r.y1)).with_stops([
        (0.0, draw::color(top_rgb)),
        (1.0, draw::color(bot_rgb)),
    ]);
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        &grad,
        None,
        &draw::continuous_rect(r, 24.),
    );
}

fn subtle_tile(ui: &mut Ui, r: Rect, radius: f64, accent: u32, dark: bool) {
    let s = ui.s;
    let rim = if ui.glass {
        draw::alpha(0xFFFFFF, if dark { 0.18 } else { 0.56 })
    } else if dark {
        draw::alpha(0xFFFFFF, 0.085)
    } else {
        draw::alpha(0x0F172A, 0.055)
    };
    if ui.glass {
        let glass_fill = if dark {
            allegro_theme::rgba(0xFFFFFF, 0.085)
        } else {
            allegro_theme::rgba(0xFFFFFF, 0.38)
        };
        ui.scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            glass_fill,
            None,
            &RoundedRect::from_rect(r, radius),
        );
    } else {
        let fill = if dark {
            mix(mix(s.high, 0xFFFFFF, 0.04), accent, 0.05)
        } else {
            mix(mix(s.surface, 0x0F172A, 0.025), accent, 0.035)
        };
        draw::fill_rounded(ui.scene, r, radius, fill);
    }
    ui.scene.stroke(
        &Stroke::new(0.75),
        Affine::IDENTITY,
        rim,
        None,
        &RoundedRect::from_rect(r, radius),
    );
}

/// 根据当前材质返回适配玻璃态或耀光的底层轨道色（避免玻璃材质下出现实心灰块）。
fn glass_track_color(ui: &Ui, tint: u32, dark: bool) -> vello::peniko::Color {
    if ui.glass {
        if dark {
            allegro_theme::rgba(0xFFFFFF, 0.14)
        } else {
            allegro_theme::rgba(0x0F172A, 0.09)
        }
    } else {
        let col = mix(ui.s.high, tint, if dark { 0.12 } else { 0.08 });
        draw::color(col)
    }
}

/// 使用圆角矩形填充支持 Alpha 通道的轨道或色块。
fn fill_alpha_rounded(ui: &mut Ui, r: Rect, radius: f64, col: vello::peniko::Color) {
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        col,
        None,
        &RoundedRect::from_rect(r, radius),
    );
}

/// 绘制兼容光学玻璃材质的柔和圆环底轨（完整 360° 透明描边）。
fn ring_track(ui: &mut Ui, center: (f64, f64), radius: f64, thickness: f64, tint: u32, dark: bool) {
    use vello::kurbo::Circle;
    let col = if ui.glass {
        if dark {
            allegro_theme::rgba(0xFFFFFF, 0.13)
        } else {
            allegro_theme::rgba(0x0F172A, 0.095)
        }
    } else {
        let base = mix(ui.s.high, tint, if dark { 0.15 } else { 0.10 });
        draw::alpha(base, 0.92)
    };
    ui.scene.stroke(
        &Stroke::new(thickness),
        Affine::IDENTITY,
        col,
        None,
        &Circle::new(center, radius),
    );
}

/// 绘制 Apple 风格轻量渐变或纯色胶囊进度条（含透明轨道）。
fn paint_apple_meter(
    ui: &mut Ui,
    r: Rect,
    progress: f64,
    start_rgb: u32,
    end_rgb: u32,
    dark: bool,
) {
    let rad = r.height() / 2.;
    fill_alpha_rounded(ui, r, rad, glass_track_color(ui, end_rgb, dark));
    let ratio = progress.clamp(0., 1.);
    if ratio <= 0.005 {
        return;
    }
    let fill_w = (r.width() * ratio).max(r.height());
    let fill_r = rect(r.x0, r.y0, fill_w.min(r.width()), r.height());
    let grad = Gradient::new_linear((fill_r.x0, fill_r.y0), (fill_r.x1, fill_r.y0)).with_stops([
        (0.0, draw::color(start_rgb)),
        (1.0, draw::color(end_rgb)),
    ]);
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        &grad,
        None,
        &RoundedRect::from_rect(fill_r, rad),
    );
}

/// 参考音乐卡深色材质使用暖色渐层进度条（左暖右近白）和中性深灰底轨。
fn paint_music_meter(ui: &mut Ui, r: Rect, progress: f64, dark: bool) {
    let rad = r.height() / 2.;
    let track = if dark {
        draw::color(0x2E3033)
    } else {
        glass_track_color(ui, 0x1D1D1F, dark)
    };
    fill_alpha_rounded(ui, r, rad, track);
    let ratio = progress.clamp(0., 1.);
    if ratio <= 0.005 {
        return;
    }
    let fill_w = (r.width() * ratio).max(r.height());
    let fill_r = rect(r.x0, r.y0, fill_w.min(r.width()), r.height());
    let (start, end) = if dark { (0xFFE2B2, 0xFFFFFF) } else { (0x1D1D1F, 0x1D1D1F) };
    let grad = Gradient::new_linear((fill_r.x0, fill_r.y0), (fill_r.x1, fill_r.y0)).with_stops([
        (0.0, draw::color(start)),
        (1.0, draw::color(end)),
    ]);
    ui.scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        &grad,
        None,
        &RoundedRect::from_rect(fill_r, rad),
    );
}

/// A4 music transport: plain previous/next glyphs around a circular outline play/pause
/// button, matching the reference's generous transport group instead of square icon tiles.
fn paint_music_transport(
    ui: &mut Ui,
    m: &Model,
    center: (f64, f64),
    diameter: f64,
    icon_size: f64,
    gap: f64,
    fg: u32,
) {
    let total = icon_size * 2. + diameter + gap * 2.;
    let cy = center.1;
    // Measured against the reference, the outer glyphs sit left of the symmetric
    // group around the fixed pause center. Paint and hit rects share these centers.
    let prev_cx = center.0 - total * 0.5 + icon_size * 0.5 - 3.0;
    let next_cx = center.0 + total * 0.5 - icon_size * 0.5 - 2.75;

    // 参考卡使用双三角快退/快进徽标（无竖条），与 Material 的 skip_previous 不同。
    draw::apple_transport(ui.scene, Icon::Prev, prev_cx - icon_size * 0.5, cy - icon_size * 0.5, icon_size, fg);
    ui.hit(
        rect(prev_cx - diameter * 0.5, cy - diameter * 0.5, diameter, diameter),
        "上一首",
        Action::Media("previous"),
        true,
    );

    let pause = vello::kurbo::Circle::new(center, diameter * 0.5);
    let pause_r = rect(center.0 - diameter * 0.5, cy - diameter * 0.5, diameter, diameter);
    // Reference pause control is a subtly filled tonal circle, not a square tile or a white ring.
    let fill_a = if pause_r.contains(ui.pointer) { 0.20 } else { 0.12 };
    ui.scene.fill(Fill::NonZero, Affine::IDENTITY, draw::alpha(fg, fill_a), None, &pause);
    let glyph = diameter * 0.62;
    let icon = if m.playing() { Icon::Pause } else { Icon::Play };
    ui.icon(icon, center.0 - glyph * 0.5, cy - glyph * 0.5, glyph, fg);
    ui.hit(pause_r, "播放或暂停", Action::Media("toggle"), true);

    draw::apple_transport(ui.scene, Icon::Next, next_cx - icon_size * 0.5, cy - icon_size * 0.5, icon_size, fg);
    ui.hit(
        rect(next_cx - diameter * 0.5, cy - diameter * 0.5, diameter, diameter),
        "下一首",
        Action::Media("next"),
        true,
    );
}

fn bar_chart_bars(
    ui: &mut Ui,
    x: f64,
    y_bot: f64,
    w: f64,
    chart_h: f64,
    values: Option<&Vec<serde_json::Value>>,
    peak: f64,
    accent: u32,
    dark: bool,
) {
    let grid_col = if dark {
        draw::alpha(0xFFFFFF, 0.07)
    } else {
        draw::alpha(0x0F172A, 0.06)
    };
    for frac in [0.5, 1.0] {
        let gy = y_bot - chart_h * frac;
        fill_alpha_rounded(ui, rect(x, gy, w, 0.8), 0.4, grid_col);
    }
    let bw = ((w - 42.) / 7.).max(7.);
    let gap = ((w - bw * 7.) / 6.).max(4.);
    let track_bg = glass_track_color(ui, accent, dark);
    for i in 0..7 {
        let bx = x + i as f64 * (bw + gap);
        fill_alpha_rounded(ui, rect(bx, y_bot - chart_h, bw, chart_h), 4.5, track_bg);
        let n = values.and_then(|a| a.get(i)).and_then(|v| v.as_f64());
        let h = (5. + (n.unwrap_or(0.) / peak).clamp(0., 1.) * (chart_h - 5.)).min(chart_h);
        let bar_r = rect(bx, y_bot - h, bw, h);
        if i == 6 {
            let grad = Gradient::new_linear((bar_r.x0, bar_r.y0), (bar_r.x0, bar_r.y1)).with_stops([
                (0.0, draw::color(mix(accent, 0xFFFFFF, 0.18))),
                (1.0, draw::color(accent)),
            ]);
            ui.scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &grad,
                None,
                &RoundedRect::from_rect(bar_r, 4.5),
            );
            draw::circle(ui.scene, bx + bw / 2., y_bot - chart_h - 6., 2.2, accent);
        } else {
            let alpha = if n.is_some_and(|v| v > 0.) { 0.48 } else { 0.16 };
            fill_alpha_rounded(ui, bar_r, 4.5, draw::alpha(accent, alpha));
        }
    }
}

/// 将 Allegro 视觉令牌同步到渲染管线使用的配色方案，并保留未启用 Allegro 时的兼容行为。
fn apply_theme_to_scheme(
    base: dotisle_domain::monet::Scheme,
    t: allegro_theme::ThemeTokens,
) -> dotisle_domain::monet::Scheme {
    let mut s = base;
    s.surface = t.surface;
    s.container = t.container;
    s.high = t.high;
    s.on_surface = t.on_surface;
    s.on_surface_variant = t.on_surface_variant;
    s.primary = t.primary;
    s.on_primary = t.on_primary;
    s
}

/// 兼容旧版调用签名的默认桌面组件渲染入口。
pub fn render(
    ui: &mut Ui,
    m: &Model,
    kind: Kind,
    r: Rect,
    size: Size,
    id: &str,
    state: &ViewState,
) {
    render_with_extras(ui, m, kind, r, size, id, state, &CardExtras::default());
}

/// 带 Allegro 材质、主题皮肤、智能叠放、原地便签与性能波形的完整组件渲染入口。
pub fn render_with_extras(
    ui: &mut Ui,
    m: &Model,
    kind: Kind,
    r: Rect,
    size: Size,
    id: &str,
    state: &ViewState,
    extras: &CardExtras<'_>,
) {
    let dark = is_dark_scheme(&ui.s);
    let saved_scheme = ui.s;
    let saved_glass = ui.glass;
    let tokens = allegro_theme::resolve_theme(extras.appearance.style, dark, extras.appearance.accent);
    if extras.use_allegro_shell {
        ui.s = apply_theme_to_scheme(ui.s, tokens);
        ui.glass = extras.appearance.material == allegro_theme::WidgetMaterial::Acrylic;
    }
    let s = ui.s;
    let fg = s.on_surface;
    let muted = s.on_surface_variant;
    let blue = s.primary;
    let accent = if extras.use_allegro_shell {
        extras
            .appearance
            .accent
            .map(|c| c & 0x00FF_FFFF)
            .unwrap_or_else(|| kind_accent(kind, blue, dark))
    } else {
        kind_accent(kind, blue, dark)
    };

    if let Some((_, total)) = extras.stack_info.filter(|(_, tot)| *tot >= 2) {
        paint_stack_depth_layers(
            ui.scene,
            allegro::snap::Rect2D::new(r.x0, r.y0, r.width(), r.height()),
            total,
            dark,
        );
    }

    if extras.use_allegro_shell {
        allegro_theme::paint_shell(
            ui.scene,
            r,
            extras.appearance,
            tokens,
            accent,
            dark,
            extras.wallpaper_crop,
        );
    } else {
        paint_shell(ui, r, accent, dark);
    }

    // §5.3 A4 桌面组件统一内边距 16 DIP，标题统一 13/600 并与正文左边缘对齐
    let (x, y, w) = (r.x0 + 16., r.y0 + 16., r.width() - 32.);
    let small = size == Size::Small;
    let large = size == Size::Large;
    let placement = m.desktop_widgets.items.iter().find(|p| p.id == id);
    let config = extras
        .config_override
        .cloned()
        .or_else(|| placement.map(|p| p.config.clone()))
        .unwrap_or_default();
    let data = &m.native_state["widgetData"][id];
    let title = if config.title.is_empty() {
        kind.label()
    } else {
        &config.title
    };

    // 无顶栏全幅展示的 Deskset × Smart Stack 原生比例卡片（极净克制，仅工具类卡片保留顶部轻标签）
    let frameless = matches!(
        kind,
        Kind::AppFolder
            | Kind::AnalogClock
            | Kind::Calendar
            | Kind::Weather
            | Kind::PhotoFrame
            | Kind::ActivityRings
            | Kind::Note
            | Kind::Clock
            | Kind::Focus
            | Kind::Music
            | Kind::Todos
            | Kind::SystemPro
    );

    if !frameless {
        let title_max = if extras.stack_info.is_some_and(|(_, tot)| tot >= 2) {
            (w - 68.).max(36.)
        } else {
            w
        };
        ui.label(title, x, y, 13., muted, true, title_max);
    }

    let metrics: Metrics =
        serde_json::from_value(m.native_state["systemMetrics"].clone()).unwrap_or_default();
    let clock_size = if small { 36. } else { 46. };

    match kind {
        Kind::Clock => {
            let d = crate::desktop_cards::date();
            // Deskset 极净居中数字时钟：轻量星期日期 + 超粗居中时间 + 发光日出日落点阵轨
            let date_top = if large { y + 10. } else { y + 4. };
            ui.center(
                &format!("{}月{}日 · {}", d.month, d.day, d.weekday_label()),
                rect(x, date_top, w, 18.),
                12.,
                muted,
                false,
            );
            let time_size = if large { 62. } else if small { 42. } else { 54. };
            let time_y = if large { date_top + 26. } else if small { date_top + 26. } else { date_top + 22. };
            ui.center(
                &format!("{:02}:{:02}", d.hour, d.minute),
                rect(x, time_y, w, time_size + 12.),
                time_size as f32,
                fg,
                true,
            );

            // 点阵日照轨迹 + 暖橙太阳节点 + 日出日落时间（字号 >= 12）
            let track_y = if large { time_y + 78. } else { r.y1 - 40. };
            let track_pad = if small { 6. } else { 20. };
            let tx0 = x + track_pad;
            let tx1 = x + w - track_pad;
            let tw = (tx1 - tx0).max(40.);
            let day_mins = (d.hour as f64 * 60.0 + d.minute as f64).clamp(0.0, 1440.0);
            let sun_frac = ((day_mins - 402.0) / (1038.0 - 402.0)).clamp(0.08, 0.92);
            let sun_x = tx0 + tw * sun_frac;
            let dot_col = draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.22 } else { 0.16 });
            let mut dx = tx0;
            while dx <= tx1 {
                ui.scene.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    dot_col,
                    None,
                    &vello::kurbo::Circle::new((dx, track_y), 1.0),
                );
                dx += 6.0;
            }
            let bar_grad = Gradient::new_linear((tx0, track_y), (sun_x, track_y)).with_stops([
                (0.0, draw::alpha(0xFF9F0A, 0.25)),
                (1.0, draw::alpha(0xFF9500, 0.92)),
            ]);
            ui.scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &bar_grad,
                None,
                &RoundedRect::from_rect(rect(tx0, track_y - 1.2, (sun_x - tx0).max(4.), 2.4), 1.2),
            );
            let sun_halo = Gradient::new_radial((sun_x, track_y), 10.0).with_stops([
                (0.0, draw::alpha(0xFFB340, 0.55)),
                (1.0, draw::alpha(0xFF9500, 0.0)),
            ]);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &sun_halo, None, &vello::kurbo::Circle::new((sun_x, track_y), 10.0));
            draw::circle(ui.scene, sun_x, track_y, 4.2, 0xFF9500);
            draw::circle(ui.scene, sun_x, track_y, 1.8, 0xFFF7E0);

            let label_y = track_y + 8.;
            ui.label("日出 06:42", tx0, label_y, 12., muted, false, (tw * 0.52).max(58.));
            ui.label("日落 17:18", tx1 - if small { 58. } else { 62. }, label_y, 12., muted, false, 64.);

            if large {
                week(ui, x, track_y + 42., w, d, fg, blue, dark);
            }
        }
        Kind::Calendar => {
            let d = crate::desktop_cards::date();
            let wk = (d.month * 4 + d.day / 7).clamp(1, 52);
            if small {
                // Deskset 极简红标日历：珊瑚红星期 + 右上月份 + 62px 超大日号 + 周数底标
                ui.label(d.weekday_label(), x, y, 13., accent, true, w - 42.);
                ui.label(&format!("{}月", d.month), r.x1 - 52., y + 1., 12., muted, true, 36.);
                ui.label(&d.day.to_string(), x - 2., y + 25., 60., fg, true, w);
                let foot = rect(x, r.y1 - 40., w, 24.);
                subtle_tile(ui, foot, 12., accent, dark);
                draw::circle(ui.scene, x + 9., r.y1 - 28., 2.4, accent);
                ui.label(
                    &format!("{}年 · 第{wk}周", d.year),
                    x + 17.,
                    r.y1 - 36.5,
                    12.,
                    muted,
                    true,
                    w - 22.,
                );
            } else {
                ui.label(d.weekday_label(), x, y, 13., accent, true, 78.);
                ui.label(&d.day.to_string(), x - 2., y + 26., 54., fg, true, 82.);
                ui.label(&format!("第 {wk} 周"), x, y + 90., 12., muted, false, 78.);
                if large {
                    let pill = rect(x, y + 114., 76., 24.);
                    fill_alpha_rounded(ui, pill, 12., draw::alpha(accent, if dark { 0.22 } else { 0.14 }));
                    ui.center(&format!("{}年", d.year), pill, 12., accent, true);
                }
                let gx = if large { x } else { x + 94. };
                let gy = if large { y + 144. } else { y + 18. };
                let gw = if large { w } else { w - 94. };
                ui.label(&format!("{} 年 {} 月", d.year, d.month), gx, gy - 18., 12., accent, true, gw);
                let cell = gw / 7.;
                let step = if large { 24. } else { 18. };
                for (i, name) in ["一", "二", "三", "四", "五", "六", "日"].iter().enumerate() {
                    let hc = if i >= 5 { mix(muted, accent, 0.45) } else { muted };
                    ui.center(name, rect(gx + i as f64 * cell, gy, cell, 15.), 12., hc, i >= 5);
                }
                for day in 1..=d.days() {
                    let n = day as usize - 1 + d.first_weekday();
                    let col = n % 7;
                    let xx = gx + col as f64 * cell;
                    let yy = gy + 17. + (n / 7) as f64 * step;
                    let today = day == d.day;
                    if today {
                        use vello::kurbo::Circle;
                        let center = (xx + cell / 2., yy + step / 2.);
                        ui.scene.fill(
                            Fill::NonZero,
                            Affine::IDENTITY,
                            draw::alpha(accent, 0.22),
                            None,
                            &Circle::new(center, step / 2. + 2.5),
                        );
                        draw::circle(ui.scene, center.0, center.1, step / 2., accent);
                    }
                    let dfg = if today {
                        0xFFFFFF
                    } else if col >= 5 {
                        mix(fg, muted, 0.38)
                    } else {
                        fg
                    };
                    ui.center(&day.to_string(), rect(xx, yy, cell, step), 12., dfg, today);
                }
            }
        }
        Kind::Todos => {
            let now = dotisle_domain::todos::Now::local();
            let mut items = m
                .todos
                .items
                .iter()
                .filter(|t| !t.done(&now))
                .collect::<Vec<_>>();
            items.sort_by_key(|t| (&t.date, &t.time));
            if let Some(editor) = state.editor.as_ref() {
                todo_editor(ui, r, x, y, w, editor, accent, dark, fg, muted, state.time);
            } else {
                let heading = if config.title.trim().is_empty() { "今日待办" } else { config.title.trim() };
                ui.label(
                    &format!("{heading} · {} 项", items.len()),
                    x,
                    y,
                    if large { 18. } else { 13. },
                    fg,
                    true,
                    w,
                );
                if items.is_empty() {
                    // §5.4 待办空状态：去掉内嵌灰框，居中对勾（sem.health）+ "今天没有待办" + 文字按钮 "+ 新建"
                    let check_color = if dark { 0x30D158 } else { 0x34C759 };
                    let cy = y + (r.y1 - 16. - y - 54.) * 0.5;
                    ui.icon(Icon::Check, r.center().x - 12., cy, 24., check_color);
                    ui.center("今天没有待办", rect(x, cy + 30., w, 20.), 13., fg, false);
                    let add_r = rect(r.center().x - 44., cy + 54., 88., 28.);
                    ui.center("+ 新建", add_r, 13., blue, true);
                    let edit_action = if large {
                        Action::TodoInlineEdit(None)
                    } else {
                        Action::EditTodo(None)
                    };
                    ui.hit(add_r, "新建待办", edit_action, true);
                } else {
                    let row_h = crate::desktop_cards::todo_row_height(size);
                    let top = y + if small { 24. } else { 39. };
                    let bottom = if large { r.y1 - 50. } else { r.y1 - 6. };
                    let (visible, max_scroll) = crate::desktop_cards::todo_metrics(
                        r.width() + 16.,
                        r.height() + 16.,
                        size,
                        items.len(),
                    );
                    let scroll = state.scroll.clamp(0., max_scroll);
                    let vp = rect(x - 4., top - 4., w + 8., (bottom - top).max(24.));
                    ui.scene
                        .push_clip_layer(Affine::IDENTITY, &RoundedRect::from_rect(vp, 14.));
                    let first = (scroll / row_h).floor() as usize;
                    for (i, todo) in items.iter().enumerate().skip(first).take(visible + 1) {
                        let yy = top + i as f64 * row_h - scroll;
                        if yy > bottom {
                            break;
                        }
                        // A4 清单只保留左侧任务圆环与单行标题：日期与完成按钮留在编辑页，
                        // 首个待办用蓝色圆环强调，右侧留白交给智能叠放页码。
                        let ring = if i == 0 { 0x0A84FF } else { muted };
                        let ring_alpha = if i == 0 { 0.95 } else { 0.55 };
                        // 参考图的任务行与标题左边距对齐，圆环与正文构成独立清单列。
                        let row_x = x;
                        let circle = rect(row_x, yy + row_h * 0.5 - 8., 16., 16.);
                        ui.scene.stroke(
                            &Stroke::new(1.6),
                            Affine::IDENTITY,
                            draw::alpha(ring, ring_alpha),
                            None,
                            &vello::kurbo::Circle::new(circle.center(), 6.2),
                        );
                        ui.hit(circle, "完成待办", Action::ToggleTodo(todo.id.clone()), true);
                        // Reference emphasizes the next actionable row and keeps the rest regular
                        // and softer; all rows previously painted bold-on-surface.
                        ui.label(
                            &todo.title,
                            row_x + 24.,
                            yy + (row_h - 17.) * 0.5,
                            if small { 12. } else if large { 15. } else { 12.5 },
                            if i == 0 { fg } else { mix(fg, muted, 0.5) },
                            i == 0,
                            w - (row_x - x) - 32.,
                        );
                        let edit_action = if large {
                            Action::TodoInlineEdit(Some(todo.id.clone()))
                        } else {
                            Action::EditTodo(Some(todo.id.clone()))
                        };
                        ui.hit(
                            rect(row_x + 20., yy, w - (row_x - x) - 24., row_h).intersect(vp),
                            "编辑待办",
                            edit_action,
                            true,
                        );
                    }
                    ui.scene.pop_layer();
                    if max_scroll > 0.5 {
                        let bar_x = r.x1 - 5.;
                        let track_top = top + 2.;
                        let track_h = (bottom - top - 4.).max(20.);
                        let ratio = ((bottom - top) / ((bottom - top) + max_scroll)).clamp(0.18, 0.9);
                        let thumb_h = (track_h * ratio).max(18.);
                        let thumb_y = track_top + (track_h - thumb_h) * (scroll / max_scroll);
                        let track = if dark { draw::alpha(0xFFFFFF, 0.12) } else { draw::alpha(0x0F172A, 0.08) };
                        let bar = if dark { draw::alpha(0xFFFFFF, 0.42) } else { draw::alpha(0x0F172A, 0.36) };
                        fill_alpha_rounded(ui, rect(bar_x, track_top, 4., track_h), 2., track);
                        fill_alpha_rounded(ui, rect(bar_x, thumb_y, 4., thumb_h), 2., bar);
                    }
                    if large {
                        ui.button(
                            rect(x, r.y1 - 48., w, 34.),
                            "新建待办",
                            Some(Icon::Plus),
                            Action::TodoInlineEdit(None),
                            true,
                            true,
                        );
                    }
                }
            }
        }
        Kind::Focus => {
            // §5.3 使用 sem.focus 替换琥珀橙 + 底部 5/15/25/45 预设胶囊栏
            let timer = m.current_timer();
            let mono = m.native_state["settings"]["TimerMonoDigits"]
                .as_bool()
                .unwrap_or(false);
            let clock_face = if mono { "Space Mono" } else { "Noto Sans SC" };
            let (clock, _detail, progress) = if let Some(t) = timer {
                (t.clock(), t.subtitle(), t.progress())
            } else {
                ("25:00".into(), "准备开始".into(), 0.25)
            };
            let focus_color = accent;
            let ring = if large { 132. } else if small { 58. } else { 68. };
            let thick = if large { 10.5 } else if small { 6.5 } else { 7.5 };
            let cx = if small || large { r.center().x } else { x + ring * 0.5 + 18. };
            let cy = if large { y + 98. } else if small { y + 40. } else { r.center().y - 8. };

            ring_track(ui, (cx, cy), ring / 2., thick, focus_color, dark);
            draw::ring(ui.scene, (cx, cy), ring / 2., progress.max(0.06), focus_color, thick);

            let action = timer
                .map(|t| Action::Timer(t.id.clone(), t.primary_action()))
                .unwrap_or(Action::QuickFocus);
            let running = timer.is_some_and(|t| t.running);
            let btn_icon = if running { Icon::Pause } else { Icon::Play };
            let btn_sz = (ring * 0.44).clamp(18., 38.);
            let btn_r = rect(cx - btn_sz * 0.5, cy - btn_sz * 0.5, btn_sz, btn_sz);
            ui.icon(btn_icon, btn_r.x0 + 2., btn_r.y0 + 2., btn_sz - 4., fg);
            ui.hit(
                rect(cx - ring * 0.55, cy - ring * 0.55, ring * 1.1, ring * 1.1),
                if running { "暂停专注" } else { "开始专注" },
                action,
                true,
            );

            if small {
                let cs = 23.;
                let cy_clk = cy + ring * 0.5 + 12.;
                if mono {
                    ui.center_face(clock_face, &clock, rect(x, cy_clk, w, 28.), cs, fg, true);
                } else {
                    ui.center(&clock, rect(x, cy_clk, w, 28.), cs, fg, true);
                }
            } else if large {
                let cy_clk = cy + ring * 0.5 + 24.;
                if mono {
                    ui.center_face(clock_face, &clock, rect(x, cy_clk, w, 46.), 38., fg, true);
                } else {
                    ui.center(&clock, rect(x, cy_clk, w, 46.), 38., fg, true);
                }
            } else {
                let rx = cx + ring * 0.5 + 22.;
                let rw = (x + w - rx).max(80.);
                if mono {
                    ui.center_face(clock_face, &clock, rect(rx, cy - 22., rw, 44.), 38., fg, true);
                } else {
                    ui.center(&clock, rect(rx, cy - 22., rw, 44.), 38., fg, true);
                }
            }

            // 底部 5 / 15 / 25 / 45 分钟预设胶囊栏（字号 >= 12）
            let bar_w = if small { w - 4. } else if large { (w * 0.72).max(160.) } else { (x + w - (cx + ring * 0.5 + 22.)).max(140.) };
            let bar_x = if small || large { r.center().x - bar_w * 0.5 } else { cx + ring * 0.5 + 22. };
            let bar_y = if large { r.y1 - 46. } else { r.y1 - 42. };
            let bar_r = rect(bar_x, bar_y, bar_w, 26.);
            subtle_tile(ui, bar_r, 13., focus_color, dark);
            let presets = ["5", "15", "25", "45"];
            let pw = (bar_w - 6.) / presets.len() as f64;
            for (idx, lbl) in presets.iter().enumerate() {
                let pr = rect(bar_x + 3. + idx as f64 * pw, bar_y + 2.5, pw, 21.);
                if idx == 2 {
                    fill_alpha_rounded(
                        ui,
                        pr,
                        10.5,
                        allegro_theme::rgba(0xFFFFFF, if dark { 0.22 } else { 0.90 }),
                    );
                }
                ui.center(lbl, pr, 12., if idx == 2 { fg } else { muted }, idx == 2);
            }
        }
        Kind::Music => {
            // A4 音乐组件：有数据时显示封面/进度/控键，无曲目时采用 §5.4 空状态（隐藏控键与进度条）。
            let has_track = m.native_state["title"].as_str().is_some_and(|s| !s.is_empty());
            if !has_track {
                let note_ink = draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, 0.40);
                let note_argb = if dark { 0x66FFFFFF } else { 0x660F172A };
                let sub_ink = if dark { 0x99FFFFFF } else { muted };
                let _ = note_ink;
                if small {
                    let art_sz = 64.;
                    let art = rect(r.center().x - art_sz * 0.5, y + 4., art_sz, art_sz);
                    fill_alpha_rounded(
                        ui,
                        art,
                        14.,
                        allegro_theme::rgba(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.08 } else { 0.06 }),
                    );
                    ui.icon(
                        Icon::Music,
                        art.center().x - 12.,
                        art.center().y - 12.,
                        24.,
                        note_argb,
                    );
                    ui.center("未在播放", rect(x, art.y1 + 10., w, 20.), 15., fg, true);
                    ui.center("打开任意音乐应用", rect(x, art.y1 + 32., w, 18.), 12., sub_ink, false);
                } else {
                    let art_sz = 64.;
                    let art_y = r.center().y - art_sz * 0.5;
                    let art = rect(x, art_y, art_sz, art_sz);
                    fill_alpha_rounded(
                        ui,
                        art,
                        14.,
                        allegro_theme::rgba(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.08 } else { 0.06 }),
                    );
                    ui.icon(
                        Icon::Music,
                        art.center().x - 12.,
                        art.center().y - 12.,
                        24.,
                        note_argb,
                    );
                    let rx = art.x1 + 16.;
                    let rw = (r.x1 - 16. - rx).max(80.);
                    ui.label("未在播放", rx, art_y + 11., 15., fg, true, rw);
                    ui.label("打开任意音乐应用", rx, art_y + 35., 12., sub_ink, false, rw);
                }
                return;
            }
            let title = m.title();
            let artist = if !m.artist().is_empty() { m.artist() } else { "未知艺术家" };
            let art_sz = if large { 128. } else if small { 48. } else { 74. };
            let art_x = if small { r.center().x - art_sz * 0.5 } else { x + 2. };
            let art_y = if large { y + 8. } else if small { y + 2. } else { y + 3. };
            let art = rect(art_x, art_y, art_sz, art_sz);
            let art_rad = if small { 14. } else if large { 22. } else { 18. };
            if let Some(cover) = &m.artwork {
                ui.scene.push_clip_layer(Affine::IDENTITY, &RoundedRect::from_rect(art, art_rad));
                draw::image(ui.scene, &cover.image, art, art_rad);
                ui.scene.pop_layer();
            } else {
                let ph = Gradient::new_linear((art.x0, art.y0), (art.x1, art.y1)).with_stops([
                    (0.0, draw::color(if dark { 0x2A2F3A } else { 0xE8ECF3 })),
                    (1.0, draw::color(if dark { 0x151821 } else { 0xD6DCE8 })),
                ]);
                ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &ph, None, &RoundedRect::from_rect(art, art_rad));
                ui.icon(
                    Icon::Music,
                    art.center().x - art_sz * 0.18,
                    art.center().y - art_sz * 0.18,
                    art_sz * 0.36,
                    muted,
                );
            }
            ui.scene.stroke(
                &Stroke::new(0.8),
                Affine::IDENTITY,
                draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, 0.12),
                None,
                &RoundedRect::from_rect(art, art_rad),
            );

            let duration = m.snapshot["track"]["durationSeconds"].as_f64().unwrap_or(0.);
            let position = state.media_position.unwrap_or(0.);
            let fraction = if duration > 0. { (position / duration).clamp(0., 1.) } else { 0. };
            let meter_ink = if dark { 0xFFFFFF } else { 0x1D1D1F };
            let bar_x = if small { x } else { x + 2. };
            let bar_w = if small { w } else { w - 4. };

            if small {
                ui.center(title, rect(x, art_y + art_sz + 6., w, 18.), 12., fg, true);
                paint_music_transport(ui, m, (r.center().x, r.y1 - 42.), 24., 16., 15., fg);
                let bar_y = r.y1 - 14.;
                paint_music_meter(ui, rect(bar_x, bar_y, bar_w, 3.), fraction, dark);
                if fraction > 0.005 {
                    let kx = (bar_x + bar_w * fraction).clamp(bar_x + 3., bar_x + bar_w - 3.);
                    draw::circle(ui.scene, kx, bar_y + 1.5, 2.4, meter_ink);
                }
            } else {
                let rx = art_x + art_sz + if large { 18. } else { 8. };
                let rw = (r.x1 - 16. - rx).max(80.);
                let info_y = if large { y + 10. } else { y + 4. };
                ui.label(title, rx, info_y, if large { 24. } else { 18. }, fg, true, rw);
                ui.label(artist, rx, info_y + if large { 34. } else { 23. }, if large { 13. } else { 12. }, muted, false, rw);
                if large {
                    ui.label(m.current_lyric(), rx, info_y + 72., 13., muted, false, rw);
                }

                let progress_y = if large { r.y1 - 108. } else { r.y1 - 65. };
                let progress_h = if large { 5. } else { 4. };
                paint_music_meter(ui, rect(bar_x, progress_y, bar_w, progress_h), fraction, dark);
                if fraction > 0.005 {
                    let kx = (bar_x + bar_w * fraction).clamp(bar_x + 3., bar_x + bar_w - 3.);
                    draw::circle(ui.scene, kx, progress_y + progress_h * 0.5, if large { 2.8 } else { 2.0 }, meter_ink);
                }
                paint_music_transport(
                    ui,
                    m,
                    (r.center().x, r.y1 - if large { 38. } else { 31. }),
                    if large { 34. } else { 28. },
                    if large { 24. } else { 19. },
                    if large { 24. } else { 18.5 },
                    fg,
                );
            }
        }
        Kind::System => {
            let entries: Vec<(&str, f64, u32)> = [
                metrics.cpu_percent.map(|v| ("CPU", v, blue)),
                metrics.memory_percent.map(|v| ("内存", v, 0xAF52DE)),
            ]
            .into_iter()
            .flatten()
            .collect();
            if entries.is_empty() {
                subtle_tile(ui, rect(x, y + 28., w, (r.height() - 60.).max(72.)), 14., accent, dark);
                ui.center(
                    "正在读取硬件状态…",
                    rect(x + 8., y + 28., w - 16., (r.height() - 60.).max(72.)),
                    12.,
                    muted,
                    false,
                );
            } else {
                let cols = if small { 1 } else { entries.len() };
                for (i, (label, value, tint)) in entries.iter().enumerate() {
                    let xx = x + if small || cols == 1 { 0. } else { i as f64 * (w / cols as f64 + 4.) };
                    let yy = y + if small { 27. + i as f64 * 52. } else { 29. };
                    let cw = if small || cols == 1 { w } else { w / cols as f64 - 4. };
                    let ch = if small {
                        if entries.len() == 1 { (r.height() - 56.).max(46.) } else { 46. }
                    } else if large {
                        246.
                    } else {
                        106.
                    };
                    subtle_tile(ui, rect(xx, yy, cw, ch), 14., *tint, dark);
                    draw::circle(ui.scene, xx + 12., yy + 14., 3.0, *tint);
                    ui.label(label, xx + 19., yy + 6., 12., muted, true, cw - 28.);
                    ui.label(
                        &format!("{value:.0}%"),
                        xx + 10.,
                        yy + if small { 21. } else { 28. },
                        if small { 18. } else { 30. },
                        fg,
                        true,
                        cw - 20.,
                    );
                    if !large {
                        let frac = value / 100.;
                        let bar_y = yy + ch - if small { 8. } else { 14. };
                        let bar_x = if small { xx + cw * 0.56 } else { xx + 10. };
                        let bar_w = if small { cw * 0.44 - 10. } else { cw - 20. };
                        let bar_top = if small { yy + 20. } else { bar_y };
                        paint_apple_meter(ui, rect(bar_x, bar_top, bar_w, 5.5), frac, mix(*tint, 0xFFFFFF, 0.2), *tint, dark);
                    } else {
                        let cy = yy + 168.;
                        ring_track(ui, (xx + cw / 2., cy), 45., 6.0, *tint, dark);
                        draw::ring(ui.scene, (xx + cw / 2., cy), 45., value / 100., *tint, 6.0);
                        ui.center(
                            &format!("{value:.0}%"),
                            rect(xx, cy - 12., cw, 24.),
                            14.,
                            fg,
                            true,
                        );
                    }
                }
            }
        }
        Kind::Wireless => {
            let devices = metrics
                .wireless_devices
                .iter()
                .filter(|d| d.connected)
                .collect::<Vec<_>>();
            if devices.is_empty() {
                subtle_tile(ui, rect(x, y + 28., w, r.height() - 58.), 16., accent, dark);
                {
                    use vello::kurbo::Circle;
                    ui.scene.fill(
                        Fill::NonZero,
                        Affine::IDENTITY,
                        draw::alpha(accent, if dark { 0.20 } else { 0.14 }),
                        None,
                        &Circle::new((r.center().x, y + 66.), 20.),
                    );
                }
                ui.icon(Icon::Volume, r.center().x - 12., y + 54., 24., accent);
                ui.center(
                    "暂无已连接无线设备",
                    rect(x + 8., y + 92., w - 16., 22.),
                    if small { 12. } else { 14. },
                    fg,
                    true,
                );
            }
            let cols = if small { 1 } else { 2 };
            let gap = 8.;
            let cw = (w - gap * (cols - 1) as f64) / cols as f64;
            let ch = if large { 126. } else { (r.height() - 56.).max(88.) };
            for (i, device) in devices.iter().take(if large { 4 } else { cols }).enumerate() {
                let xx = x + (i % cols) as f64 * (cw + gap);
                let yy = y + 27. + (i / cols) as f64 * (ch + 8.);
                let cell_r = rect(xx, yy, cw, ch);
                let dev_col = match device.battery_percent {
                    Some(v) if v <= 20 => 0xFF9F0A,
                    _ => 0x30D158,
                };
                subtle_tile(ui, cell_r, 15., dev_col, dark);
                let cx = xx + cw / 2.;
                let radius = if small { 22. } else { 26. };
                let cy = yy + 10. + radius;
                ring_track(ui, (cx, cy), radius, 4.5, dev_col, dark);
                if let Some(level) = device.battery_percent {
                    draw::ring(ui.scene, (cx, cy), radius, level as f64 / 100., dev_col, 4.5);
                }
                device_icon(ui, (cx - 12., cy - 12.), &device.kind, fg);
                ui.center(
                    &device.battery_percent.map(|v| format!("{v}%")).unwrap_or("—".into()),
                    rect(xx + 4., cy + radius + 5., cw - 8., 22.),
                    16.,
                    fg,
                    true,
                );
                ui.center(&device.name, rect(xx + 4., cy + radius + 27., cw - 8., 16.), 12., muted, false);
            }
        }
        Kind::Note => {
            // §5.3 标题 13/600 与下方清单/正文严格对齐于 x
            let head_r = rect(x, y, w, 22.);
            ui.label(title, x, y, 13., fg, true, (w - 64.).max(40.));

            let checks_all: Vec<&str> = config
                .text
                .lines()
                .map(|l| l.trim_start())
                .filter(|t| t.starts_with("- [ ] ") || t.starts_with("- [x] ") || t.starts_with("- [X] "))
                .collect();
            let done_cnt = checks_all
                .iter()
                .filter(|t| t.starts_with("- [x] ") || t.starts_with("- [X] "))
                .count();
            if !checks_all.is_empty() {
                let badge_txt = format!("{done_cnt}/{}", checks_all.len());
                let br = rect(head_r.x1 - 44., y, 44., 22.);
                subtle_tile(ui, br, 11., 0xF59E0B, dark);
                ui.center(&badge_txt, br, 12., 0xD97706, true);
            }
            // 极淡水平发丝分隔线
            fill_alpha_rounded(
                ui,
                rect(x, y + 26., w, 0.8),
                0.4,
                draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.08 } else { 0.055 }),
            );

            let box_rect = rect(x, y + 32., w, (r.height() - 60.).max(64.));
            if let Some(edit) = extras.note_edit.filter(|e| e.widget_id == id) {
                let composed = if edit.preedit.is_empty() {
                    edit.text.clone()
                } else {
                    format!("{}{}", edit.text, edit.preedit)
                };
                if composed.is_empty() {
                    ui.label("直接键入便签内容，支持 - [ ] 任务行", x, y + 38., 12., muted, false, w);
                } else {
                    text_lines(ui, &composed, x, y + 38., w, if large { 8 } else { 3 }, 12.5, fg);
                }
                if (state.time * 2.).rem_euclid(2.) < 1. {
                    let last_line = composed.lines().last().unwrap_or("");
                    let cursor_x = (x + ui.measure_alpha(last_line, 12.5, false)).min(box_rect.x1 - 6.);
                    let line_cnt = composed.lines().count().clamp(1, if large { 8 } else { 3 });
                    let cursor_y = y + 38. + (line_cnt.saturating_sub(1)) as f64 * 18.;
                    draw::fill_rounded(ui.scene, rect(cursor_x, cursor_y, 1.6, 15.), 0.8, accent);
                }
                let bw = ((box_rect.width() - 16.) / 2.).max(40.);
                let by = box_rect.y1 - 30.;
                ui.button(rect(box_rect.x0, by, bw, 28.), "取消", None, Action::NoteCancel, true, true);
                ui.button(rect(box_rect.x0 + 12. + bw, by, bw, 28.), "保存", None, Action::NoteSave, false, true);
            } else if !checks_all.is_empty() {
                let max_rows = if large { 8 } else { 3 };
                let row_h = 27.0;
                let mut drawn_bottom = y + 34.;
                for (line_idx, raw_line) in config.text.lines().take(max_rows).enumerate() {
                    let ry = y + 34. + line_idx as f64 * row_h;
                    drawn_bottom = ry + row_h;
                    let row_r = rect(x - 4., ry, w + 8., row_h - 2.);
                    if row_r.contains(ui.pointer) {
                        fill_alpha_rounded(
                            ui,
                            row_r,
                            8.,
                            draw::alpha(0x0A84FF, if dark { 0.12 } else { 0.06 }),
                        );
                    }
                    let trimmed = raw_line.trim_start();
                    if let Some(rest) = trimmed.strip_prefix("- [ ] ") {
                        draw::outline_rounded(ui.scene, rect(x, ry + 5., 14.5, 14.5), 7.2, 0xF59E0B, 1.5);
                        ui.label(rest, x + 22., ry + 2.5, 12.5, fg, false, (w - 24.).max(40.));
                        ui.hit(row_r.intersect(r), "勾选便签待办", Action::NoteToggleCheck(id.into(), line_idx), true);
                    } else if let Some(rest) = trimmed.strip_prefix("- [x] ").or_else(|| trimmed.strip_prefix("- [X] ")) {
                        draw::fill_rounded(ui.scene, rect(x, ry + 5., 14.5, 14.5), 7.2, 0x30D158);
                        ui.icon(Icon::Check, x + 2.2, ry + 7.2, 10., 0xFFFFFF);
                        ui.label(rest, x + 22., ry + 2.5, 12.5, muted, false, (w - 24.).max(40.));
                        ui.hit(row_r.intersect(r), "取消勾选便签待办", Action::NoteToggleCheck(id.into(), line_idx), true);
                    } else {
                        ui.label(raw_line, x, ry + 2.5, 12.5, fg, false, w);
                    }
                }
                if extras.use_allegro_shell && box_rect.y1 - drawn_bottom > 12. {
                    ui.hit(
                        rect(box_rect.x0, drawn_bottom, box_rect.width(), (box_rect.y1 - drawn_bottom).max(12.)).intersect(r),
                        "原地编辑便签",
                        Action::NoteInlineEdit(id.into()),
                        true,
                    );
                }
            } else {
                text_lines(
                    ui,
                    if config.text.is_empty() { "点击此处快速记录想法或 - [ ] 任务" } else { &config.text },
                    x,
                    y + 36.,
                    w,
                    if large { 8 } else { 3 },
                    if small { 12.5 } else { 13.5 },
                    if config.text.is_empty() { muted } else { fg },
                );
                if extras.use_allegro_shell {
                    ui.hit(box_rect.intersect(r), "原地编辑便签", Action::NoteInlineEdit(id.into()), true);
                }
            }
        }
        Kind::Anniversary => {
            if let Some(date) = widget_config::date_ordinal(&config.date) {
                let delta = date - widget_config::ordinal(crate::desktop_cards::date());
                ui.label(&delta.abs().to_string(), x, y + 28., if small { 46. } else { 58. }, fg, true, w);
                ui.label(
                    if delta >= 0 { "天后 · 迎接这一天" } else { "天 · 已经一起走过" },
                    x,
                    y + 92.,
                    12.,
                    muted,
                    false,
                    w,
                );
                let pill_y = r.y1 - 40.;
                subtle_tile(ui, rect(x, pill_y, w, 24.), 12., accent, dark);
                draw::circle(ui.scene, x + 11., pill_y + 12., 2.8, accent);
                ui.label(&config.date, x + 20., pill_y + 4., 12., accent, true, w - 28.);
            } else {
                subtle_tile(ui, rect(x, y + 32., w, (r.height() - 64.).max(72.)), 16., accent, dark);
                ui.center("设置重要日期", rect(x, y + 32., w, (r.height() - 64.).max(72.)), if small { 15. } else { 18. }, fg, true);
            }
        }
        Kind::Weather => {
            // A4 天气卡：天空蓝渐变、白色大温度、右上晴云矢量与真实高低温 / 降水窗口。
            let sky_shape = allegro_theme::squircle_path(r, 24.0);
            let sky = Gradient::new_linear((r.x0, r.y0), (r.x0, r.y1)).with_stops([
                (0.0, allegro_theme::rgba(0x2A74D6, 0.94)),
                (1.0, allegro_theme::rgba(0x54A5F1, 0.94)),
            ]);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &sky, None, &sky_shape);

            let city = data["city"]
                .as_str()
                .filter(|s| !s.is_empty())
                .map(str::to_owned)
                .unwrap_or_else(|| {
                    if config.city.trim().is_empty() {
                        "天气".to_string()
                    } else {
                        config.city.trim().to_string()
                    }
                });
            let temp_opt = data["temperature"].as_f64();
            let high_opt = data["high"].as_f64();
            let low_opt = data["low"].as_f64();
            let code = data["code"].as_u64().map(|v| v as u32);
            let white = 0xFFFFFF_u32;
            let soft = 0xE6F2FF_u32;

            // §5.4 天气空状态：左上“天气”13/600，中部天气图标 40 + "正在获取天气…"，失败显示“天气不可用 · 点击重试”；删除大号“—”与“降水预报暂不可用”
            if temp_opt.is_none() {
                let failed = data["error"].is_string() || data["stale"] == true;
                ui.label("天气", x, y, 13., white, true, w);
                let cy = r.center().y - 16.;
                paint_weather_sun_cloud(ui.scene, (r.center().x, cy), true);
                let msg = if failed { "天气不可用 · 点击重试" } else { "正在获取天气…" };
                ui.center(msg, rect(x, cy + 28., w, 20.), 13., soft, false);
                if failed {
                    ui.hit(r, "重试天气", Action::WidgetConfigure(id.into()), true);
                }
                return;
            }
            let cond = data["condition"]
                .as_str()
                .filter(|s| !s.is_empty())
                .map(str::to_owned)
                .or_else(|| code.map(weather_condition))
                .unwrap_or_else(|| "多云".into());

            ui.label(&format!("{city} · {cond}"), x, y, 13., white, true, (w * 0.72).max(60.));
            paint_weather_sun_cloud(ui.scene, (r.x1 - 38., y + 38.), true);
            ui.label(
                &format!("{:.0}°", temp_opt.unwrap_or(0.)),
                x,
                y + if small { 22. } else { 26. },
                if small { 40. } else { 42. },
                white,
                true,
                (w * 0.66).max(48.),
            );

            if small {
                let range = match (high_opt, low_opt) {
                    (Some(h), Some(l)) => Some(format!("最高 {h:.0}° · 最低 {l:.0}°")),
                    (Some(h), None) => Some(format!("最高 {h:.0}°")),
                    (None, Some(l)) => Some(format!("最低 {l:.0}°")),
                    _ => None,
                };
                if let Some(range) = range {
                    ui.label(&range, x, r.y1 - 30., 12., soft, false, w);
                }
            } else {
                let left_w = (w * 0.40).max(120.);
                if let (Some(h), Some(l)) = (high_opt, low_opt) {
                    ui.label(&format!("最高 {h:.0}°   最低 {l:.0}°"), x, y + 82., 12., soft, false, left_w);
                } else if let Some(h) = high_opt {
                    ui.label(&format!("最高 {h:.0}°"), x, y + 82., 12., soft, false, left_w);
                } else if let Some(l) = low_opt {
                    ui.label(&format!("最低 {l:.0}°"), x, y + 82., 12., soft, false, left_w);
                }

                // 真实降水窗口（来自天气服务），绝不用装饰性假温度序列；不可用时不渲染占位说明。
                let windows = data["precipitation"].as_array();
                let forecast_available = data["precipitationForecastAvailable"].as_bool().unwrap_or(false);
                if let Some(windows) = windows.filter(|w| !w.is_empty()) {
                    let shown: Vec<&serde_json::Value> = windows.iter().take(4).collect();
                    let col_w = w / shown.len().max(1) as f64;
                    for (i, window) in shown.iter().enumerate() {
                        let cx = x + i as f64 * col_w + 8.;
                        let label = window["startLabel"].as_str().unwrap_or("—");
                        let kind = match window["kind"].as_str().unwrap_or("") {
                            "rain" => "有雨",
                            "snow" => "有雪",
                            "mixed" => "雨夹雪",
                            _ => "—",
                        };
                        let probability = window["probability"].as_f64().map(|p| format!(" {p:.0}%")).unwrap_or_default();
                        ui.label(
                            &format!("{label} {kind}{probability}"),
                            cx,
                            y + 116.5,
                            12.5,
                            white,
                            true,
                            col_w - 12.,
                        );
                    }
                } else if forecast_available {
                    ui.label("未来 24 小时暂无降水", x, y + 108., 12., soft, false, w);
                }
            }
        }
        Kind::Today => {
            let tokens = dotisle_render::tokens::ThemeTokens::for_theme(dark);
            let col_todo = tokens.sem_health & 0x00FF_FFFF;
            let col_focus = tokens.sem_focus & 0x00FF_FFFF;
            let pending = m.todos.items.iter().filter(|t| !t.done(&dotisle_domain::todos::Now::local())).count();
            let timers = m.timers.items.iter().filter(|t| t.running).count();
            for (i, (value, label, tint)) in [(pending, "待办事项", col_todo), (timers, "运行中计时", col_focus)].iter().enumerate() {
                let xx = x + if small { 0. } else { i as f64 * (w / 2. + 4.) };
                let yy = y + if small { 27. + i as f64 * 48. } else { 30. };
                let cw = if small { w } else { w / 2. - 4. };
                let ch = if small { 42. } else { 104. };
                subtle_tile(ui, rect(xx, yy, cw, ch), 15., *tint, dark);
                if small {
                    draw::circle(ui.scene, xx + 12., yy + ch / 2., 3.2, *tint);
                    ui.label(&value.to_string(), xx + 22., yy + 5., 24., *tint, true, 44.);
                    ui.label(label, xx + 62., yy + 13., 12., muted, false, cw - 72.);
                } else {
                    draw::circle(ui.scene, xx + cw - 16., yy + 18., 4.2, *tint);
                    ui.label(&value.to_string(), xx + 14., yy + 12., 40., *tint, true, cw - 28.);
                    ui.label(label, xx + 14., yy + 68., 12., muted, true, cw - 28.);
                }
            }
            if large {
                ui.button(rect(x, r.y1 - 50., w, 34.), "查看待办事项", None, Action::Navigate(Page::Todos), true, true);
            }
        }
        Kind::Battery => {
            let pct = metrics.battery_percent;
            let bat_col = if pct.is_some_and(|v| v <= 20) { 0xFF9F0A } else { 0x30D158 };
            let status_txt = if pct.is_none() {
                "未检测到电池"
            } else if metrics.external_power == Some(true) {
                "已连接电源"
            } else {
                "正在使用电池"
            };
            if large {
                let cx = r.center().x;
                let cy = y + 122.;
                ring_track(ui, (cx, cy), 64., 8.5, bat_col, dark);
                if let Some(value) = pct {
                    draw::ring(ui.scene, (cx, cy), 64., value as f64 / 100., bat_col, 8.5);
                }
                ui.center(&pct.map(|v| format!("{v}%")).unwrap_or("—".into()), rect(x, cy - 26., w, 52.), 38., fg, true);
                subtle_tile(ui, rect(x, r.y1 - 44., w, 28.), 14., bat_col, dark);
                draw::circle(ui.scene, x + 12., r.y1 - 30., 3.2, bat_col);
                ui.label(status_txt, x + 22., r.y1 - 38., 12., muted, true, w - 32.);
            } else {
                let ring = if small { 34. } else { 64. };
                let cx = r.x1 - 22. - ring / 2.;
                let cy = y + if small { 46. } else { 64. };
                ring_track(ui, (cx, cy), ring / 2., 5.0, bat_col, dark);
                if let Some(value) = pct {
                    draw::ring(ui.scene, (cx, cy), ring / 2., value as f64 / 100., bat_col, 5.0);
                }
                ui.label(
                    &pct.map(|v| format!("{v}%")).unwrap_or("—".into()),
                    x,
                    y + 28.,
                    if small { 34. } else { 44. },
                    fg,
                    true,
                    w - ring - 14.,
                );
                let pill_y = r.y1 - 40.;
                subtle_tile(ui, rect(x, pill_y, (w - ring - 14.).max(92.), 24.), 12., bat_col, dark);
                ui.label(status_txt, x + 9., pill_y + 4., 12., muted, false, (w - ring - 28.).max(72.));
            }
        }
        Kind::Storage => {
            if let (Some(free), Some(total)) = (data["free"].as_f64(), data["total"].as_f64().filter(|v| *v > 0.)) {
                let used_ratio = (1. - free / total).clamp(0., 1.);
                ui.label(&format!("{:.0}", free / 1e9), x, y + 26., clock_size, fg, true, w);
                ui.label(&format!("GB 可用 · 共 {:.0} GB", total / 1e9), x, y + 86., 12., muted, false, w);
                paint_apple_meter(
                    ui,
                    rect(x, r.y1 - 30., w, 8.),
                    used_ratio,
                    mix(accent, 0x38BDF8, 0.35),
                    accent,
                    dark,
                );
                if large {
                    subtle_tile(ui, rect(x, y + 126., w, 46.), 14., accent, dark);
                    ui.label("已使用空间比例", x + 12., y + 141., 12., muted, false, w - 80.);
                    ui.label(&format!("{:.0}%", used_ratio * 100.), r.x1 - 64., y + 139., 15., accent, true, 52.);
                }
            } else {
                subtle_tile(ui, rect(x, y + 32., w, (r.height() - 64.).max(72.)), 16., accent, dark);
                ui.center("暂无磁盘读数", rect(x, y + 32., w, (r.height() - 64.).max(72.)), if small { 14. } else { 18. }, fg, true);
            }
        }
        Kind::WorldClock => {
            ui.label(data["clock"].as_str().unwrap_or("—"), x, y + 28., clock_size, fg, true, w);
            subtle_tile(ui, rect(x, y + 90., w, 26.), 13., accent, dark);
            draw::circle(ui.scene, x + 11., y + 103., 2.6, accent);
            ui.label(
                data["city"].as_str().unwrap_or(if config.city.is_empty() { "选择城市" } else { &config.city }),
                x + 20.,
                y + 94.,
                12.,
                fg,
                true,
                w - 28.,
            );
            if large {
                subtle_tile(ui, rect(x, y + 128., w, 34.), 12., accent, dark);
                ui.label(data["date"].as_str().unwrap_or("等待时间数据"), x + 12., y + 137., 12.5, muted, false, w - 24.);
            }
        }
        Kind::Launcher => {
            {
                use vello::kurbo::Circle;
                let c = (x + 25., y + 58.);
                ui.scene.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    draw::alpha(accent, if dark { 0.24 } else { 0.16 }),
                    None,
                    &Circle::new(c, 25.),
                );
                ui.scene.stroke(
                    &Stroke::new(0.9),
                    Affine::IDENTITY,
                    draw::alpha(accent, 0.35),
                    None,
                    &Circle::new(c, 25.),
                );
            }
            ui.icon(Icon::Arrow, x + 12., y + 45., 26., accent);
            ui.label(
                if config.title.is_empty() { "常用入口" } else { &config.title },
                x,
                y + 94.,
                if small { 16. } else { 21. },
                fg,
                true,
                w,
            );
            if !config.target.is_empty() {
                ui.hit(rect(r.x0, r.y0 + 32., r.width(), r.height() - 32.), "打开快捷入口", Action::WidgetLaunch(id.into()), true);
            } else {
                ui.label("右键编辑设置目标", x, r.y1 - 32., 12., muted, false, w);
            }
        }
        Kind::Schedule => {
            let now = crate::desktop_cards::date();
            let minute = widget_config::ordinal(now) * 1440 + now.hour as i64 * 60 + now.minute as i64;
            if let Some(at) = widget_config::deadline_minutes(&config.deadline) {
                let left = (at - minute).max(0);
                let value = if left == 0 {
                    "已到时间".into()
                } else if left >= 1440 {
                    format!("{}天 {}小时", left / 1440, left % 1440 / 60)
                } else if left >= 60 {
                    format!("{}小时 {}分", left / 60, left % 60)
                } else {
                    format!("{left}分")
                };
                {
                    use vello::kurbo::Circle;
                    ui.scene.fill(
                        Fill::NonZero,
                        Affine::IDENTITY,
                        draw::alpha(accent, if dark { 0.22 } else { 0.14 }),
                        None,
                        &Circle::new((x + 15., y + 39.), 14.),
                    );
                }
                ui.icon(Icon::Focus, x + 5., y + 29., 20., accent);
                ui.label(&value, x, y + 63., if small { 22. } else { 30. }, fg, true, w);
                ui.label(&config.deadline, x, y + 106., 12., muted, false, w);
                if large {
                    subtle_tile(ui, rect(x, r.y1 - 44., w, 28.), 14., accent, dark);
                    ui.label(
                        if left == 0 { "重要日程已到时间" } else { "每一刻，都更近一点" },
                        x + 12.,
                        r.y1 - 37.5,
                        12.,
                        muted,
                        false,
                        w - 24.,
                    );
                }
            } else {
                subtle_tile(ui, rect(x, y + 32., w, (r.height() - 64.).max(72.)), 16., accent, dark);
                ui.icon(Icon::Focus, x + 14., y + 46., 24., accent);
                ui.label("设置日程倒数", x + 46., y + 48., 17., fg, true, w - 58.);
            }
        }
        Kind::Plugin => {
            let entry = m.native_state["plugins"]
                .as_array()
                .and_then(|p| p.iter().find(|p| p["id"] == config.plugin_id && p["enabled"] == true && p["error"] == ""));
            if let Some(entry) = entry {
                let blocks: Vec<dotisle_domain::plugins::ResolvedBlock> =
                    serde_json::from_value(entry["views"]["desktop"].clone()).unwrap_or_default();
                let total = blocks
                    .iter()
                    .map(|b| match b.kind.as_str() {
                        "metric" => 56.,
                        "progress" => 40.,
                        "divider" => 12.,
                        _ => 28.,
                    })
                    .sum::<f64>();
                let scale = ((r.height() - 64.) / total.max(1.)).min(1.);
                let mut yy = y + 28.;
                for b in blocks {
                    let hh = match b.kind.as_str() {
                        "metric" => 56.,
                        "progress" => 40.,
                        "divider" => 12.,
                        _ => 28.,
                    };
                    match b.kind.as_str() {
                        "divider" => fill_alpha_rounded(ui, rect(x, yy + 5. * scale, w, 1.), 0.5, glass_track_color(ui, accent, dark)),
                        "progress" => {
                            ui.label(&b.label, x, yy, (12. * scale).max(12.) as f32, muted, false, w);
                            paint_apple_meter(ui, rect(x, yy + 24. * scale, w, 5.), b.value, mix(accent, 0xFFFFFF, 0.15), accent, dark);
                        }
                        _ => {
                            ui.label(&b.text, x, yy, (if b.kind == "metric" { 26. * scale } else { 13. * scale }).max(12.) as f32, fg, b.kind == "metric", w);
                            if b.kind == "metric" {
                                ui.label(&b.label, x, yy + 34. * scale, (12. * scale).max(12.) as f32, muted, false, w);
                            }
                        }
                    }
                    yy += hh * scale;
                }
            } else {
                ui.label("插件未启用或已移除", x, y + 48., 12., muted, false, w);
            }
        }
        Kind::ScreenTime => {
            let stats = &m.native_state["screenTime"];
            let value = stats["todayMs"].as_f64().map(usage_duration).unwrap_or("正在连接".into());
            ui.label(&value, x, y + 28., if small { 24. } else { 32. }, fg, true, w);
            ui.label("今日活跃用机", x, y + 70., 12., muted, false, w);
            let yesterday = stats["yesterdayMs"].as_f64().map(|v| format!("昨日 {}", usage_duration(v))).unwrap_or("昨日暂无记录".into());
            subtle_tile(ui, rect(x, y + 96., w, 26.), 13., accent, dark);
            draw::circle(ui.scene, x + 11., y + 109., 2.6, accent);
            ui.label(&yesterday, x + 20., y + 100.5, 12., muted, false, w - 28.);
            if large {
                let values = stats["week"].as_array();
                let peak = values.map(|a| a.iter().filter_map(|v| v.as_f64()).fold(60000., f64::max)).unwrap_or(60000.);
                bar_chart_bars(ui, x, r.y1 - 44., w, 108., values, peak, accent, dark);
                draw::circle(ui.scene, x + 4., r.y1 - 22., 2.5, accent);
                ui.label("近7天 · 仅统计点屿运行期间", x + 11., r.y1 - 30., 12., muted, false, w - 12.);
            }
        }
        Kind::FocusStats => {
            let stats = &m.native_state["widgetData"]["focusStats"];
            let minutes = stats["todayMs"].as_f64().unwrap_or(0.) / 60000.;
            ui.label(&format!("{minutes:.0}"), x, y + 26., clock_size, fg, true, w);
            let sub_y = y + 86.;
            subtle_tile(ui, rect(x, sub_y, w, 24.), 12., accent, dark);
            draw::circle(ui.scene, x + 11., sub_y + 12., 2.6, accent);
            ui.label("今日专注 · 分钟", x + 20., sub_y + 4., 12., muted, false, w - 28.);
            if large {
                let values = stats["week"].as_array();
                let maximum = values.map(|a| a.iter().filter_map(|v| v.as_f64()).fold(1., f64::max)).unwrap_or(1.);
                bar_chart_bars(ui, x, r.y1 - 36., w, 108., values, maximum, accent, dark);
            }
        }
        Kind::PhotoFrame => {
            // A4 拍立得相框：参考卡的白色相纸铺满整张卡片（圆角处透出壁纸），
            // 不是壳层上再内嵌一层相纸；照片四周留白由相纸的 12 DIP 内边距形成。
            // 参考 1×1：照片 152×123 DIP、左右各 12 DIP、底栏 41 DIP。
            let (inset, pad, footer) = if small { (0., 12., 41.) } else { (12., 8., 40.) };
            let paper_r = rect(
                r.x0 + inset,
                r.y0 + inset,
                (r.width() - inset * 2.).max(24.),
                (r.height() - inset * 2.).max(24.),
            );
            let paper_rad = if small { 24. } else { 22. };
            if !small {
                ui.scene.fill(
                    Fill::NonZero,
                    Affine::translate((0., 2.5)),
                    draw::alpha(0x090D16, if dark { 0.30 } else { 0.16 }),
                    None,
                    &allegro_theme::squircle_path(paper_r, paper_rad),
                );
            }
            let paper = Gradient::new_linear((paper_r.x0, paper_r.y0), (paper_r.x0, paper_r.y1)).with_stops([
                (0.0, draw::color(0xFFFFFF)),
                (1.0, draw::color(0xF7F7F4)),
            ]);
            ui.scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &paper,
                None,
                &allegro_theme::squircle_path(paper_r, paper_rad),
            );
            // A full-bleed small polaroid has no inner paper outline; the visible
            // rim in the old render was this stroke plus the acrylic inset band.
            if !small {
                ui.scene.stroke(
                    &Stroke::new(0.8),
                    Affine::IDENTITY,
                    draw::alpha(0x0F172A, 0.10),
                    None,
                    &allegro_theme::squircle_path(paper_r, paper_rad),
                );
            }
            let photo_w = (paper_r.width() - pad * 2.).max(24.);
            let photo_h = (paper_r.height() - pad - footer).max(24.).min(photo_w * 0.82).max(24.);
            let photo_r = rect(paper_r.x0 + pad, paper_r.y0 + pad, photo_w, photo_h);
            // The reference paper carries one continuous soft drop shadow. The small
            // full-bleed card uses the renderer's real Gaussian rounded-rect
            // primitive instead of stacked offset rims; the inset medium/large
            // variants keep their prior shadow so unrelated sizes do not change.
            if small {
                ui.scene.draw_blurred_rounded_rect(
                    Affine::IDENTITY,
                    Rect::new(
                        photo_r.x0 - 2.,
                        photo_r.y0 + 4.,
                        photo_r.x1 + 2.,
                        photo_r.y1 + 7.0,
                    ),
                    draw::alpha(0x0F172A, 0.44),
                    18.,
                    7.0,
                );
            } else {
                for (grow, alpha) in [(10., 0.020), (8., 0.025), (6., 0.040), (4., 0.060), (2., 0.100)] {
                    fill_alpha_rounded(
                        ui,
                        rect(
                            photo_r.x0 - grow,
                            photo_r.y0 - grow + 2.,
                            photo_w + grow * 2.,
                            photo_h + grow * 2.,
                        ),
                        8. + grow * 0.55,
                        draw::alpha(0x0F172A, alpha),
                    );
                }
            }
            if let Some(img) = extras.photo_image {
                draw::image(ui.scene, img, photo_r, 8.);
                ui.hit(photo_r, "切换下一张照片", Action::PhotoNext(id.into()), true);
            } else {
                fill_alpha_rounded(ui, photo_r, 8., draw::alpha(0x0F172A, 0.055));
                ui.icon(Icon::Sun, photo_r.center().x - 13., photo_r.center().y - 24., 26., 0xF59E0B);
                ui.center(
                    if config.folder.is_empty() { "拖入照片或目录" } else { "目录中暂无图片" },
                    rect(photo_r.x0 + 6., photo_r.center().y + 8., photo_r.width() - 12., 20.),
                    12.,
                    0x6B7280,
                    true,
                );
            }
            let caption = if config.caption.trim().is_empty() {
                "双击添加照片"
            } else {
                config.caption.trim()
            };
            let (cur, tot) = extras.photo_meta;
            let cap_w = (paper_r.width() - if tot > 0 { 72. } else { 24. }).max(40.);
            ui.center(
                caption,
                rect(paper_r.x0 + 12., paper_r.y1 - footer + if small { 5.5 } else { 6. }, cap_w, 22.),
                if small { 12. } else { 13. },
                0x4B5563,
                true,
            );
            if tot > 0 {
                ui.label(&format!("{}/{}", cur + 1, tot), paper_r.x1 - 46., paper_r.y1 - footer + 9., 12., 0x8A9099, false, 36.);
            }
        }
        Kind::Dropzone => {
            let items = extras.dropzone_items;
            if items.is_empty() && config.items.is_empty() {
                let zone_r = rect(x, y + 26., w, (r.height() - 56.).max(72.));
                subtle_tile(ui, zone_r, 16., accent, dark);
                ui.icon(Icon::Arrow, zone_r.center().x - 12., zone_r.center().y - 24., 24., accent);
                ui.center(
                    "拖放文件至此暂存",
                    rect(zone_r.x0 + 8., zone_r.center().y + 4., zone_r.width() - 16., 20.),
                    if small { 12. } else { 13.5 },
                    fg,
                    true,
                );
                if !small {
                    ui.center(
                        "点击条目快捷打开，无需堆满桌面",
                        rect(zone_r.x0 + 8., zone_r.center().y + 26., zone_r.width() - 16., 18.),
                        12.,
                        muted,
                        false,
                    );
                }
            } else {
                let count = if !items.is_empty() { items.len() } else { config.items.len() };
                ui.label(&format!("已暂存 {count} 项"), x, y + 26., 12., muted, false, (w - 56.).max(40.));
                ui.button(rect(r.x1 - 64., y + 23., 48., 22.), "清空", None, Action::DropzoneClear(id.into()), true, true);
                let max_rows = if large { 6 } else { 2 };
                let row_h = if large { 38. } else { 36. };
                for idx in 0..count.min(max_rows) {
                    let ry = y + 48. + idx as f64 * (row_h + 6.);
                    if ry + row_h > r.y1 - 16. {
                        break;
                    }
                    let row_r = rect(x, ry, w, row_h);
                    subtle_tile(ui, row_r, 10., accent, dark);
                    let (tag, name, size_lbl) = if let Some(it) = items.get(idx) {
                        (it.tag, it.name.as_str(), it.size_label.as_str())
                    } else {
                        ("FILE", config.items[idx].as_str(), "已保存")
                    };
                    draw::fill_rounded(ui.scene, rect(x + 8., ry + 8., 42., 20.), 6., mix(s.container, accent, 0.22));
                    ui.center(tag, rect(x + 8., ry + 8., 42., 20.), 12., accent, true);
                    ui.label(name, x + 56., ry + 9., 12., fg, true, (w - 122.).max(40.));
                    ui.label(size_lbl, row_r.x1 - 62., ry + 9., 12., muted, false, 54.);
                    ui.hit(row_r, "打开暂存文件", Action::DropzoneOpen(id.into(), idx), true);
                }
            }
        }
        Kind::SystemPro => {
            // A4 性能探针 Pro：真实 CPU / GPU / 内存读数 + 实时网络速率 + 绿色面积波形。
            paint_micro_dot_grid(ui.scene, r, 24.0, dark);
            let cpu = metrics
                .cpu_percent
                .or_else(|| extras.pro.and_then(|p| p.cpu_history.samples.back().copied()));
            let gpu = extras
                .pro
                .and_then(|p| p.gpu_percent)
                .or(metrics.gpu_percent);
            let mem = metrics.memory_percent;
            let rx = extras.pro.and_then(|p| p.net_rx_kbps).or(metrics.net_rx_kbps);
            let tx = extras.pro.and_then(|p| p.net_tx_kbps).or(metrics.net_tx_kbps);
            let live = rx.is_some() || tx.is_some();
            let green = 0x3DDC84_u32;
            let blue = 0x4DA6FF_u32;
            let purple = 0xB48CFF_u32;
            let orange = 0xFFB340_u32;

            ui.label("性能探针 Pro", x, y, 13., fg, true, (w * 0.52).max(60.));
            let all_empty = cpu.is_none() && gpu.is_none() && mem.is_none();
            if all_empty {
                // §5.4 性能探针空状态：右上 "● 读取中"，指标位绘制 1.6s 呼吸骨架条，底部说明删除
                let rate_x = if small { x } else { r.x1 - 16. - 68. };
                let rate_y = if small { y + 24. } else { y };
                draw::circle(ui.scene, rate_x + 3., rate_y + 8.5, 3.0, muted);
                ui.label("读取中", rate_x + 10., rate_y, 12., muted, false, 64.);

                let phase = (state.time / 1.6) * std::f64::consts::TAU;
                let pulse = (0.06 + 0.06 * (0.5 + 0.5 * phase.sin())).clamp(0.04, 0.14) as f32;
                let sk_col = allegro_theme::rgba(if dark { 0xFFFFFF } else { 0x0F172A }, pulse);
                let count = if small { 2 } else { 3 };
                let top = if small { y + 50. } else { y + 40. };
                let col_w = w / count as f64;
                for i in 0..count {
                    let cx = x + i as f64 * col_w;
                    let bw = 64.0_f64.min(col_w - 8.);
                    fill_alpha_rounded(ui, rect(cx, top, bw, 14.), 4., sk_col);
                }
                return;
            }

            let rate = format_kbps(rx);
            let rate_x = if small { x } else { r.x1 - 16. - 96. };
            let rate_y = if small { y + 24. } else { y };
            draw::circle(
                ui.scene,
                rate_x + 2.5,
                rate_y + 8.5,
                3.0,
                if live { green } else { muted },
            );
            ui.label(
                &format!("实时 {rate}"),
                rate_x + 10.,
                rate_y,
                12.,
                if live { green } else { muted },
                true,
                118.,
            );

            let entries: Vec<(&str, f64, u32)> = [
                cpu.map(|v| ("CPU", v, blue)),
                gpu.map(|v| ("GPU", v, purple)),
                mem.map(|v| ("内存", v, orange)),
            ]
            .into_iter()
            .flatten()
            .collect();
            let count = entries.len().min(if small { 2 } else { 3 }).max(1);
            let top = if small { y + 46. } else { y + 35.5 };
            let col_w = w / count as f64;
            for (i, (label, value, tint)) in entries.into_iter().take(count).enumerate() {
                let cx = x + i as f64 * col_w;
                ui.label(
                    &format!("{label} {value:.0}%"),
                    cx,
                    top,
                    if small { 12. } else if large { 17. } else { 15.5 },
                    tint,
                    true,
                    col_w - 8.,
                );
                if large {
                    ui.label("实时采样", cx, top + 26., 12., muted, false, col_w - 8.);
                }
            }

            let (wave_top, wave_bottom_pad) = if large {
                (y + 115., 29.)
            } else if small {
                (y + 88., 14.)
            } else {
                // 参考 2×1：波形左/右各留 20 DIP，绿色曲线自 107 DIP 起。
                (y + 82., 15.)
            };
            let (wave_x, wave_w) = if small { (x, w) } else { (r.x0 + 16., r.width() - 32.) };
            let wave_r = rect(wave_x, wave_top, wave_w, (r.y1 - wave_bottom_pad - wave_top).max(24.));
            if let Some(pro) = extras.pro.filter(|p| p.cpu_history.samples.len() >= 2) {
                paint_area_sparkline(ui.scene, wave_r, &pro.cpu_history.samples, 100., green);
            } else if cpu.is_some() {
                let mid = wave_r.center().y;
                fill_alpha_rounded(ui, rect(wave_r.x0, mid, wave_r.width(), 1.2), 0.6, draw::alpha(green, 0.22));
                ui.label("等待波形采样", wave_r.x0 + 4., mid - 18., 12., muted, false, wave_r.width());
            }
        }
        Kind::AnalogClock => {
            use std::f64::consts::FRAC_PI_2;
            use vello::kurbo::{Cap, Circle, Line};
            let d = crate::desktop_cards::date();
            let face_r = if large {
                ((w.min(r.height() - 44.)) * 0.37).clamp(78., 124.)
            } else if small {
                ((r.height() - 24.) * 0.42).clamp(56., 66.)
            } else {
                ((r.height() - 24.) * 0.46).clamp(56., 68.)
            };
            let cx = if small || large { r.center().x } else { x + face_r + 4. };
            let cy = if large { y + 14. + face_r } else { r.center().y };

            // A4 极简模拟表盘：柔和投影 + 哑光黑/白表盘 + 单圈细边，无数字、无子盘。
            ui.scene.fill(
                Fill::NonZero,
                Affine::translate((0., 3.0)),
                draw::alpha(0x000000, if dark { 0.34 } else { 0.10 }),
                None,
                &Circle::new((cx, cy), face_r),
            );
            let dial = Gradient::new_linear((cx, cy - face_r), (cx, cy + face_r)).with_stops([
                (0.0, draw::color(if dark { 0x2D2B2D } else { 0xFFFFFF })),
                (1.0, draw::color(if dark { 0x272527 } else { 0xF1F3F7 })),
            ]);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &dial, None, &Circle::new((cx, cy), face_r));
            ui.scene.stroke(
                &Stroke::new(0.9),
                Affine::IDENTITY,
                draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.08 } else { 0.06 }),
                None,
                &Circle::new((cx, cy), face_r),
            );

            // 12 枚圆点刻度，整点略大，呈现 A4 参考中的宁静表盘。
            for i in 0..12 {
                let ang = (i as f64) * std::f64::consts::TAU / 12.0 - FRAC_PI_2;
                let major = i % 3 == 0;
                let dist = face_r - 13.0;
                ui.scene.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    draw::alpha(if dark { 0xF5F7FA } else { 0x1D1D1F }, if major { 0.92 } else { 0.55 }),
                    None,
                    &Circle::new((cx + ang.cos() * dist, cy + ang.sin() * dist), if major { 3.0 } else { 2.0 }),
                );
            }

            let sec = d.second as f64;
            let min = d.minute as f64 + sec / 60.0;
            let hr = (d.hour % 12) as f64 + min / 60.0;
            let hand_hr = hr * std::f64::consts::TAU / 12.0 - FRAC_PI_2;
            let hand_min = min * std::f64::consts::TAU / 60.0 - FRAC_PI_2;
            let hand_sec = sec * std::f64::consts::TAU / 60.0 - FRAC_PI_2;
            let hand_col = if dark { 0xF5F7FA } else { 0x1D1D1F };
            let round_stroke = |w: f64| Stroke::new(w).with_caps(Cap::Round);
            ui.scene.stroke(
                &round_stroke(4.4),
                Affine::IDENTITY,
                draw::color(hand_col),
                None,
                &Line::new((cx, cy), (cx + hand_hr.cos() * face_r * 0.48, cy + hand_hr.sin() * face_r * 0.48)),
            );
            ui.scene.stroke(
                &round_stroke(3.1),
                Affine::IDENTITY,
                draw::color(hand_col),
                None,
                &Line::new((cx, cy), (cx + hand_min.cos() * face_r * 0.72, cy + hand_min.sin() * face_r * 0.72)),
            );
            ui.scene.stroke(
                &round_stroke(1.5),
                Affine::IDENTITY,
                draw::color(0xFF9F0A),
                None,
                &Line::new(
                    (cx - hand_sec.cos() * face_r * 0.14, cy - hand_sec.sin() * face_r * 0.14),
                    (cx + hand_sec.cos() * face_r * 0.74, cy + hand_sec.sin() * face_r * 0.74),
                ),
            );
            draw::circle(ui.scene, cx, cy, 3.4, 0xFF9F0A);
            draw::circle(ui.scene, cx, cy, 1.2, if dark { 0x14161B } else { 0xFFFFFF });

            if !small && !large {
                let rx = cx + face_r + 22.;
                let rw = (r.x1 - 16. - rx).max(60.);
                ui.label(d.weekday_label(), rx, y + 18., 14., 0xFF9F0A, true, rw);
                ui.label(&format!("{}月{}日", d.month, d.day), rx, y + 44., 26., fg, true, rw);
                ui.label(&format!("{:02}:{:02}:{:02}", d.hour, d.minute, d.second), rx, y + 86., 14., muted, true, rw);
            } else if large {
                ui.center(&d.weekday_label(), rect(x, cy + face_r + 18., w, 18.), 12., 0xFF9F0A, true);
                ui.center(
                    &format!("{}月{}日 · {:02}:{:02}", d.month, d.day, d.hour, d.minute),
                    rect(x, cy + face_r + 38., w, 24.),
                    16.,
                    fg,
                    true,
                );
            }
        }
        Kind::ActivityRings => {
            // A4 效率三环：真实专注分钟 / 待办完成度 / 屏幕活跃时长，三环共心、连续单段弧线。
            let today_focus = m.native_state["widgetData"]["focusStats"]["todayMs"]
                .as_f64()
                .map(|ms| (ms / 60_000.).max(0.))
                .filter(|v| *v > 0.);
            let tot_todo = m.todos.items.len();
            let done_todo = m
                .todos
                .items
                .iter()
                .filter(|t| t.done(&dotisle_domain::todos::Now::local()))
                .count();
            let screen_ms = m.native_state["screenTime"]["todayMs"]
                .as_f64()
                .filter(|v| *v > 0.);
            let p_focus = today_focus.map(|v| (v / 60.).clamp(0., 1.)).unwrap_or(0.);
            let p_todo = if tot_todo > 0 {
                (done_todo as f64 / tot_todo as f64).clamp(0., 1.)
            } else {
                0.
            };
            let p_active = screen_ms
                .map(|ms| (ms / (4. * 3_600_000.)).clamp(0., 1.))
                .unwrap_or(0.);

            let outer_r = if large { 82. } else if small { 43. } else { 44. };
            let thick = if large { 14. } else if small { 12.5 } else { 10. };
            // 参考小卡的圆环几乎相切：环心间距≈环宽，仅留发丝级暗缝。
            let gap = if small { thick - 0.2 } else { thick + 3. };
            let cx = if small || large { r.center().x } else { x + outer_r + 10. };
            let cy = if large {
                y + 96.
            } else if small {
                y + 57.
            } else {
                r.center().y - 4.
            };

            let rings = [
                (outer_r, p_focus, 0xFA114F_u32, "专注", today_focus.map(|v| format!("{v:.0}m")).unwrap_or("—".into())),
                (outer_r - gap, p_todo, 0x30D158_u32, "待办", if tot_todo == 0 { "—".into() } else { format!("{done_todo}/{tot_todo}") }),
                (outer_r - gap * 2., p_active, 0x0A84FF_u32, "活跃", screen_ms.map(usage_duration).unwrap_or("—".into())),
            ];
            for (rad_i, prog, col, _, _) in &rings {
                ring_track(ui, (cx, cy), *rad_i, thick, *col, dark);
                if *prog > 0. {
                    draw::ring(ui.scene, (cx, cy), *rad_i, *prog, *col, thick);
                }
            }

            if small {
                let focus_txt = today_focus.map(|v| format!("专注 {v:.0}m")).unwrap_or_else(|| "专注 —".into());
                let todo_txt = if tot_todo == 0 {
                    "待办 —".into()
                } else {
                    format!("待办 {done_todo}/{tot_todo}")
                };
                ui.center(
                    &format!("{focus_txt} · {todo_txt}"),
                    rect(x, r.y1 - 38., w, 18.),
                    12.,
                    fg,
                    true,
                );
            } else {
                let lx = if large { x } else { cx + outer_r + 20. };
                let lw = if large { w } else { (r.x1 - 16. - lx).max(64.) };
                let base_y = if large { cy + outer_r + 22. } else { y + 26. };
                for (i, (_, prog, col, name, detail)) in rings.iter().enumerate() {
                    let ry = base_y + i as f64 * if large { 34. } else { 36. };
                    draw::circle(ui.scene, lx + 5., ry + 9., 4.0, *col);
                    ui.label(name, lx + 14., ry, 12., muted, true, 40.);
                    ui.label(detail, lx + 54., ry, 12., fg, true, (lw - 94.).max(32.));
                    ui.label(
                        &if *prog > 0. { format!("{:.0}%", prog * 100.) } else { "—".into() },
                        lx + lw - 40.,
                        ry,
                        12.,
                        *col,
                        true,
                        40.,
                    );
                }
            }
        }
        Kind::QuickDock => {
            let focus_tint = dotisle_render::tokens::ThemeTokens::for_theme(dark).sem_focus & 0x00FF_FFFF;
            let tiles = [
                ("快速专注", Icon::Focus, focus_tint, Action::QuickFocus),
                (if m.playing() { "暂停音乐" } else { "播放音乐" }, if m.playing() { Icon::Pause } else { Icon::Play }, 0x0A84FF_u32, Action::Media("toggle")),
                ("下一曲", Icon::Next, 0x5E5CE6_u32, Action::Media("next")),
                ("待办清单", Icon::Check, 0x30D158_u32, Action::Navigate(Page::Todos)),
            ];
            let cols = 2;
            let gap = 8.;
            let top = y + 26.;
            let avail_h = (r.y1 - 14. - top).max(60.);
            let tw = (w - gap) / cols as f64;
            let th = ((avail_h - gap) / 2.).max(32.);
            for (i, (label, icon, tint, act)) in tiles.into_iter().enumerate() {
                let col = i % cols;
                let row = i / cols;
                let tx = x + col as f64 * (tw + gap);
                let ty = top + row as f64 * (th + gap);
                let tr = rect(tx, ty, tw, th);
                let hovered = tr.contains(ui.pointer);
                if hovered {
                    fill_alpha_rounded(ui, tr, 14., draw::alpha(tint, if dark { 0.26 } else { 0.16 }));
                } else {
                    subtle_tile(ui, tr, 14., tint, dark);
                }
                if small {
                    let ir = (th * 0.34).clamp(11., 15.);
                    draw::circle(ui.scene, tr.center().x, tr.center().y, ir, tint);
                    ui.icon(icon, tr.center().x - 8., tr.center().y - 8., 16., 0xFFFFFF);
                } else {
                    draw::circle(ui.scene, tx + 22., ty + th / 2., 14., tint);
                    ui.icon(icon, tx + 14., ty + th / 2. - 8., 16., 0xFFFFFF);
                    ui.label(label, tx + 42., ty + th / 2. - 8., 12., fg, true, (tw - 48.).max(32.));
                }
                ui.hit(tr, label, act, true);
            }
        }
        Kind::Quote => {
            const QUOTES: [(&str, &str); 6] = [
                ("少即是多，让桌面留出呼吸的秩序。", "Dieter Rams · 设计格言"),
                ("把注意留给创造，琐碎交由顺手的工具。", "Allegro · 桌搭日记"),
                ("好的界面隐于背景之中，只在需要时亮起。", "Apple Design"),
                ("慢慢来，稳稳做完今天最重要的一件事。", "Today Focus"),
                ("光线穿过透明的边缘，时间也有了形状。", "Lumen & Glass"),
                ("整齐的桌面，是清醒思绪的起点。", "Studio Notes"),
            ];
            let (body, author) = if config.text.trim().is_empty() {
                QUOTES[extras.quote_index % QUOTES.len()]
            } else {
                (config.text.trim(), "个人日签")
            };
            let box_r = rect(x, y + 26., w, (r.height() - 54.).max(64.));
            // 左侧 3px Apple 优雅渐变竖引线
            let bar_grad = Gradient::new_linear((x + 2., y + 32.), (x + 2., r.y1 - 36.)).with_stops([
                (0.0, draw::alpha(accent, 0.85)),
                (1.0, draw::alpha(0x0A84FF, 0.35)),
            ]);
            ui.scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &bar_grad,
                None,
                &RoundedRect::from_rect(rect(x + 2., y + 32., 3., (r.height() - 86.).max(32.)), 1.5),
            );
            ui.label("“", x + 12., y + 24., 26., accent, true, 24.);
            text_lines(
                ui,
                body,
                x + 30.,
                y + 34.,
                (w - 34.).max(60.),
                if large { 6 } else { 3 },
                if small { 13.5 } else { 15.5 },
                fg,
            );
            ui.label(author, x + 12., r.y1 - 30., 12., muted, true, w - 16.);
            ui.hit(box_r, "切换日签语录", Action::QuoteNext(id.into()), true);
        }
        Kind::AppFolder => {
            let entries = app_folder_entries(&config);
            // A4 拍立得式小文件夹默认 3×3 九宫格；中/大尺寸仍沿用 4/9 宫格切换习惯。
            let is_nine = if small {
                config.caption.trim() != "4"
            } else {
                config.caption.trim() == "9"
            };
            if is_nine {
                if small {
                    // A4 文件夹：Lumen/Acrylic 下叠加局部柔光玻璃层，保留壁纸透出感，
                    // 避免深色壁纸区域把文件夹压成不透明黑板；SolidDark 的选择仍保持深色。
                    if matches!(
                        extras.appearance.material,
                        allegro_theme::WidgetMaterial::Lumen | allegro_theme::WidgetMaterial::Acrylic
                    ) {
                        let shape = allegro_theme::squircle_path(r, 24.0);
                        // 重新铺一层壁纸纹理，抵消 Lumen/Acrylic 底壳的强染色，让文件夹读作通透玻璃。
                        if let Some(bg) = extras.wallpaper_crop {
                            ui.scene.push_layer(
                                vello::peniko::BlendMode::default(),
                                0.78,
                                Affine::IDENTITY,
                                &shape,
                            );
                            let sx = r.width() / (bg.width as f64).max(1.);
                            let sy = r.height() / (bg.height as f64).max(1.);
                            ui.scene.draw_image(
                                &vello::peniko::ImageBrush::from(bg.clone()),
                                Affine::translate((r.x0, r.y0)) * Affine::scale_non_uniform(sx, sy),
                            );
                            ui.scene.pop_layer();
                        }
                        let (top_a, bot_a) = if extras.wallpaper_crop.is_some() {
                            (0.10, 0.06)
                        } else {
                            (0.50, 0.38)
                        };
                        let wash = Gradient::new_linear((r.x0, r.y0), (r.x0, r.y1)).with_stops([
                            (0.0, draw::alpha(0xFFFFFF, top_a)),
                            (1.0, draw::alpha(0xF4F6FA, bot_a)),
                        ]);
                        ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &wash, None, &shape);
                        ui.scene.stroke(
                            &Stroke::new(1.0),
                            Affine::IDENTITY,
                            draw::alpha(0xFFFFFF, 0.58),
                            None,
                            &allegro_theme::squircle_path(
                                rect(r.x0 + 1., r.y0 + 1., r.width() - 2., r.height() - 2.),
                                23.0,
                            ),
                        );
                    }
                    // A4 3×3 九宫格文件夹：36 DIP 图标、8 DIP 间距、26 DIP 四周留白。
                    let pad = 26.;
                    let gap = 8.;
                    let icon_s = ((r.width() - pad * 2. - gap * 2.) / 3.).clamp(30., 40.);
                    let ox = r.x0 + (r.width() - (icon_s * 3. + gap * 2.)) / 2.;
                    let oy = r.y0 + (r.height() - (icon_s * 3. + gap * 2.)) / 2. - if small { 3. } else { 0. };
                    for (idx, ent) in entries.iter().take(9).enumerate() {
                        let col = idx % 3;
                        let row = idx / 3;
                        let ir = rect(ox + col as f64 * (icon_s + gap), oy + row as f64 * (icon_s + gap), icon_s, icon_s);
                        let hovered = ir.contains(ui.pointer);
                        paint_app_squircle(ui, ir, 11., ent, hovered, extras.app_folder_icons);
                        ui.hit(ir, &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                    }
                } else if large {
                    // 3×3 大号带清晰应用名与右上切换胶囊
                    ui.label(if config.title.is_empty() { "应用文件夹" } else { &config.title }, x, y, 14., fg, true, w - 92.);
                    let sw_r = rect(r.x1 - 92., y, 76., 24.);
                    subtle_tile(ui, sw_r, 12., accent, dark);
                    ui.center("9格 ⇄ 4格", sw_r, 12., accent, true);
                    ui.hit(sw_r, "切换为 4 宫格", Action::AppFolderToggleGrid(id.into()), true);

                    let top = y + 32.;
                    let gap_x = 16.;
                    let gap_y = 8.;
                    let cw = (w - gap_x * 2.) / 3.;
                    let rh = ((r.y1 - 14. - top - gap_y * 2.) / 3.).max(66.);
                    let icon_s = (rh - 22.).min(66.).max(44.);
                    for (idx, ent) in entries.iter().take(9).enumerate() {
                        let col = idx % 3;
                        let row = idx / 3;
                        let cell_x = x + col as f64 * (cw + gap_x);
                        let cell_y = top + row as f64 * (rh + gap_y);
                        let ix = cell_x + (cw - icon_s) / 2.;
                        let ir = rect(ix, cell_y, icon_s, icon_s);
                        let hovered = ir.contains(ui.pointer);
                        paint_app_squircle(ui, ir, 15., ent, hovered, extras.app_folder_icons);
                        ui.center(&ent.name, rect(cell_x, cell_y + icon_s + 4., cw, 16.), 12., fg, true);
                        ui.hit(rect(cell_x, cell_y, cw, rh), &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                    }
                } else {
                    // Medium：5列×2行（前 9 个应用 + 第 10 格右下“4格切换按钮”）
                    let pad = 16.;
                    let gap_x = 12.;
                    let gap_y = 12.;
                    let icon_s = ((r.height() - pad * 2. - gap_y) / 2.).clamp(40., 62.);
                    let ox = r.x0 + (r.width() - (icon_s * 5. + gap_x * 4.)) / 2.;
                    let oy = r.y0 + (r.height() - (icon_s * 2. + gap_y)) / 2.;
                    for idx in 0..10 {
                        let col = idx % 5;
                        let row = idx / 5;
                        let ir = rect(ox + col as f64 * (icon_s + gap_x), oy + row as f64 * (icon_s + gap_y), icon_s, icon_s);
                        if idx < 9 {
                            if let Some(ent) = entries.get(idx) {
                                let hovered = ir.contains(ui.pointer);
                                paint_app_squircle(ui, ir, 13., ent, hovered, extras.app_folder_icons);
                                ui.hit(ir, &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                            }
                        } else {
                            subtle_tile(ui, ir, 13., accent, dark);
                            ui.center("2×2", rect(ir.x0, ir.y0 + 10., ir.width(), 18.), 12., accent, true);
                            ui.center("4格", rect(ir.x0, ir.y0 + 30., ir.width(), 16.), 12., muted, false);
                            ui.hit(ir, "切换为 4 宫格", Action::AppFolderToggleGrid(id.into()), true);
                        }
                    }
                }
            } else if small {
                // iOS 默认 2×2 四宫格大图标文件夹（无顶栏铺满，单格 66×66 质感超椭圆）
                let pad = 16.;
                let gap = 12.;
                let icon_s = ((r.width() - pad * 2. - gap) / 2.).clamp(48., 68.);
                let ox = r.x0 + (r.width() - (icon_s * 2. + gap)) / 2.;
                let oy = r.y0 + (r.height() - (icon_s * 2. + gap)) / 2.;
                for (idx, ent) in entries.iter().take(4).enumerate() {
                    let col = idx % 2;
                    let row = idx / 2;
                    let ir = rect(ox + col as f64 * (icon_s + gap), oy + row as f64 * (icon_s + gap), icon_s, icon_s);
                    let hovered = ir.contains(ui.pointer);
                    paint_app_squircle(ui, ir, 16., ent, hovered, extras.app_folder_icons);
                    ui.hit(ir, &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                }
            } else if large {
                // Large 2×2 豪华四格应用卡
                ui.label(if config.title.is_empty() { "应用文件夹" } else { &config.title }, x, y, 14., fg, true, w - 92.);
                let sw_r = rect(r.x1 - 92., y, 76., 24.);
                subtle_tile(ui, sw_r, 12., accent, dark);
                ui.center("4格 ⇄ 9格", sw_r, 12., accent, true);
                ui.hit(sw_r, "切换为 9 宫格", Action::AppFolderToggleGrid(id.into()), true);

                let top = y + 34.;
                let gap = 12.;
                let cw = (w - gap) / 2.;
                let ch = ((r.y1 - 16. - top - gap) / 2.).max(92.);
                for (idx, ent) in entries.iter().take(4).enumerate() {
                    let col = idx % 2;
                    let row = idx / 2;
                    let card_r = rect(x + col as f64 * (cw + gap), top + row as f64 * (ch + gap), cw, ch);
                    subtle_tile(ui, card_r, 16., ent.grad_bot, dark);
                    let icon_s = 68.;
                    let ir = rect(card_r.center().x - icon_s / 2., card_r.y0 + 16., icon_s, icon_s);
                    let hovered = card_r.contains(ui.pointer);
                    paint_app_squircle(ui, ir, 16., ent, hovered, extras.app_folder_icons);
                    ui.center(&ent.name, rect(card_r.x0 + 8., ir.y1 + 10., cw - 16., 18.), 12.5, fg, true);
                    ui.hit(card_r, &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                }
            } else {
                // Medium 1×4 横向排布 4 枚精致图标 + 下方应用名 + 底部 9 格切换胶囊
                let top = y + 6.;
                let gap = 14.;
                let cw = (w - gap * 3.) / 4.;
                let icon_s = cw.min(64.).max(44.);
                for (idx, ent) in entries.iter().take(4).enumerate() {
                    let cx = x + idx as f64 * (cw + gap);
                    let ix = cx + (cw - icon_s) / 2.;
                    let ir = rect(ix, top + 4., icon_s, icon_s);
                    let hovered = ir.contains(ui.pointer);
                    paint_app_squircle(ui, ir, 15., ent, hovered, extras.app_folder_icons);
                    ui.center(&ent.name, rect(cx, ir.y1 + 8., cw, 16.), 12., fg, true);
                    ui.hit(rect(cx, top, cw, icon_s + 28.), &format!("打开 {}", ent.name), Action::AppFolderLaunch(id.into(), idx), true);
                }
                let foot_r = rect(r.x1 - 92., r.y1 - 36., 76., 22.);
                subtle_tile(ui, foot_r, 11., accent, dark);
                ui.center("9 宫格", foot_r, 12., accent, true);
                ui.hit(foot_r, "切换为 9 宫格", Action::AppFolderToggleGrid(id.into()), true);
            }
        }
    }

    // Smart Stack chrome stays above the widget body: Weather/Gallery cards paint their own
    // full-bleed surfaces, so the capsule and page dots must be applied after the body pass.
    if let Some((active, total)) = extras.stack_info.filter(|(_, tot)| *tot >= 2) {
        // The reference todo sheet places its page dots 6.5 DIP left of the
        // generic stack capsule. The shared paint's 10.75 DIP pitch then puts
        // the active first dot on the measured reference baseline.
        let dot_rect = if kind == Kind::Todos {
            allegro::snap::Rect2D::new(
                r.x0,
                r.y0,
                (r.width() - 6.5).max(24.),
                r.height(),
            )
        } else {
            allegro::snap::Rect2D::new(r.x0, r.y0, r.width(), r.height())
        };
        paint_stack_dots(ui.scene, dot_rect, active, total, blue);
        let pill_w = if w >= 280. { 134. } else { 58. };
        let px = r.x1 - 33. - pill_w;
        let py = y;
        if kind == Kind::Weather {
            fill_alpha_rounded(
                ui,
                rect(px, py, pill_w, 22.),
                11.,
                draw::alpha(0x0F172A, if dark { 0.44 } else { 0.58 }),
            );
        } else {
            subtle_tile(ui, rect(px, py, pill_w, 22.), 11., blue, dark);
        }
        ui.center(
            if pill_w > 80. { "智能叠放 · 滚轮切换" } else { "叠放" },
            rect(px, py, pill_w, 22.),
            12.,
            if kind == Kind::Weather { 0xFFFFFF } else { blue },
            true,
        );
        ui.hit(rect(px, py, pill_w / 2., 22.), "叠放上一页", Action::StackPrev(id.into()), true);
        ui.hit(rect(px + pill_w / 2., py, pill_w / 2., 22.), "叠放下一页", Action::StackNext(id.into()), true);
    }

    if extras.use_allegro_shell {
        ui.s = saved_scheme;
        ui.glass = saved_glass;
    }

    if placement.is_some()
        && ((!extras.use_allegro_shell && kind == Kind::Note)
            || matches!(
                kind,
                Kind::Anniversary
                    | Kind::Schedule
                    | Kind::Weather
                    | Kind::Storage
                    | Kind::WorldClock
                    | Kind::PhotoFrame
            ))
        && (kind != Kind::PhotoFrame || extras.photo_image.is_none())
    {
        ui.hit(
            rect(r.x0, r.y0 + 28., r.width(), r.height() - 28.),
            "编辑组件内容",
            Action::WidgetConfigure(id.into()),
            true,
        );
    }
}

fn format_kbps(kbps: Option<f64>) -> String {
    match kbps {
        None => "—".into(),
        Some(v) if v >= 1024.0 => format!("{:.1} MB/s", v / 1024.0),
        Some(v) => format!("{:.0} KB/s", v),
    }
}

/// 绘制带垂直半透明渐变面积填充的硬件波形线。
fn paint_area_sparkline(
    scene: &mut vello::Scene,
    r: Rect,
    samples: &std::collections::VecDeque<f64>,
    peak: f64,
    color: u32,
) {
    if samples.len() < 2 {
        return;
    }
    let pad = 8.;
    let inner_w = (r.width() - pad * 2.).max(8.);
    let inner_h = (r.height() - 12.).max(8.);
    let base_y = r.y1 - 6.;
    // 百分比波形按当前真实采样区间自适应缩放，避免 20–40% 的 CPU 曲线被 100% 轴压成直线。
    let finite = || samples.iter().copied().filter(|v| v.is_finite());
    let data_max = finite().fold(0., f64::max);
    let data_min = finite().fold(f64::INFINITY, f64::min).max(0.);
    let data_min = if data_min.is_finite() { data_min } else { 0. };
    let span = (data_max - data_min).max(1.);
    let lo = (data_min - span * 0.35).max(0.);
    let hi = (data_max + span * 0.15).min(peak.max(8.).max(data_max));
    let max_val = (hi - lo).max(1.);
    let n = (samples.len() - 1) as f64;
    let pts: Vec<(f64, f64)> = samples
        .iter()
        .enumerate()
        .map(|(i, val)| {
            let px = r.x0 + pad + (i as f64 / n) * inner_w;
            let py = base_y - ((val - lo) / max_val).clamp(0., 1.) * inner_h;
            (px, py)
        })
        .collect();
    let mut line_path = BezPath::new();
    let mut area_path = BezPath::new();
    let first = pts[0];
    line_path.move_to(first);
    area_path.move_to((first.0, base_y));
    area_path.line_to(first);
    // Catmull-Rom 三次样条：参考图中的性能波形是平滑曲线，而非折线。
    for i in 0..pts.len() - 1 {
        let p0 = if i == 0 { pts[0] } else { pts[i - 1] };
        let p1 = pts[i];
        let p2 = pts[i + 1];
        let p3 = if i + 2 < pts.len() { pts[i + 2] } else { p2 };
        let c1 = (
            p1.0 + (p2.0 - p0.0) / 6.,
            (p1.1 + (p2.1 - p0.1) / 6.).clamp(r.y0 + 2., base_y),
        );
        let c2 = (
            p2.0 - (p3.0 - p1.0) / 6.,
            (p2.1 - (p3.1 - p1.1) / 6.).clamp(r.y0 + 2., base_y),
        );
        line_path.curve_to(c1, c2, p2);
        area_path.curve_to(c1, c2, p2);
    }
    let last = pts[pts.len() - 1];
    area_path.line_to((last.0, base_y));
    area_path.close_path();

    let area_grad = Gradient::new_linear((r.x0, r.y0 + 4.), (r.x0, base_y)).with_stops([
        (0.0, draw::alpha(color, 0.42)),
        (1.0, draw::alpha(color, 0.03)),
    ]);
    scene.fill(Fill::NonZero, Affine::IDENTITY, &area_grad, None, &area_path);
    scene.stroke(&Stroke::new(1.8), Affine::IDENTITY, draw::alpha(color, 0.92), None, &line_path);
}

/// 将 WMO 天气代码转为简洁中文实况（仅用于真实数据，缺码时不编造）。
pub(crate) fn weather_condition(code: u32) -> String {
    match code {
        0 => "晴",
        1 => "大部晴朗",
        2 => "晴间多云",
        3 => "阴",
        45 | 48 => "有雾",
        51..=57 => "毛毛雨",
        61..=67 => "有雨",
        71..=77 => "有雪",
        80..=82 => "阵雨",
        85 | 86 => "阵雪",
        95..=99 => "雷雨",
        _ => "天气更新中",
    }
    .to_string()
}

/// Deskset 天气温度平滑折线与柔和渐变面积图。
fn paint_weather_curve(scene: &mut vello::Scene, r: Rect, color: u32, dark: bool) {
    let pts = [0.22, 0.34, 0.58, 0.72, 0.76, 0.62, 0.48];
    let pad = 4.;
    let iw = (r.width() - pad * 2.).max(8.);
    let ih = (r.height() - 10.).max(8.);
    let base_y = r.y1 - 3.;
    let n = (pts.len() - 1) as f64;
    let mut line = BezPath::new();
    let mut area = BezPath::new();
    for (i, &v) in pts.iter().enumerate() {
        let px = r.x0 + pad + (i as f64 / n) * iw;
        let py = base_y - v * ih;
        if i == 0 {
            line.move_to((px, py));
            area.move_to((px, base_y));
            area.line_to((px, py));
        } else {
            line.line_to((px, py));
            area.line_to((px, py));
        }
    }
    area.line_to((r.x0 + pad + iw, base_y));
    area.close_path();
    let grad = Gradient::new_linear((r.x0, r.y0), (r.x0, base_y)).with_stops([
        (0.0, draw::alpha(color, if dark { 0.32 } else { 0.26 })),
        (1.0, draw::alpha(color, 0.0)),
    ]);
    scene.fill(Fill::NonZero, Affine::IDENTITY, &grad, None, &area);
    scene.stroke(&Stroke::new(1.8), Affine::IDENTITY, draw::alpha(color, 0.92), None, &line);
}

/// 绘制 SystemPro 圆环中心精密矢量微图标（0=CPU芯片, 1=内存, 2=磁盘, 3=GPU核心）。
fn paint_pro_glyph(scene: &mut vello::Scene, c: (f64, f64), glyph: usize, tint: u32) {
    let col = draw::alpha(tint, 0.92);
    let stroke = Stroke::new(1.25).with_caps(vello::kurbo::Cap::Round);
    match glyph {
        0 => {
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &RoundedRect::from_rect(rect(c.0 - 5., c.1 - 5., 10., 10.), 2.));
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &RoundedRect::from_rect(rect(c.0 - 2.2, c.1 - 2.2, 4.4, 4.4), 0.8));
        }
        1 => {
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &RoundedRect::from_rect(rect(c.0 - 5.5, c.1 - 3.5, 11., 7.), 1.5));
        }
        2 => {
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &RoundedRect::from_rect(rect(c.0 - 5., c.1 - 4.5, 10., 9.), 2.));
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &vello::kurbo::Line::new((c.0 - 3., c.1 + 1.5), (c.0 + 3., c.1 + 1.5)));
        }
        _ => {
            let mut hex = BezPath::new();
            for k in 0..6 {
                let a = k as f64 * std::f64::consts::TAU / 6.0;
                let pt = (c.0 + a.cos() * 5.2, c.1 + a.sin() * 5.2);
                if k == 0 { hex.move_to(pt); } else { hex.line_to(pt); }
            }
            hex.close_path();
            scene.stroke(&stroke, Affine::IDENTITY, col, None, &hex);
            draw::circle(scene, c.0, c.1, 1.4, tint);
        }
    }
}

/// 手绘右上角发光暖阳与纯洁蓬松立体白云矢量图标。
pub(crate) fn paint_weather_sun_cloud(scene: &mut vello::Scene, center: (f64, f64), dark: bool) {
    use vello::kurbo::Circle;
    let sun_c = (center.0 + 9., center.1 - 7.);
    let halo = Gradient::new_radial(sun_c, 26.0).with_stops([
        (0.0, draw::alpha(0xFFE066, if dark { 0.52 } else { 0.44 })),
        (1.0, draw::alpha(0xFF9F0A, 0.0)),
    ]);
    scene.fill(Fill::NonZero, Affine::IDENTITY, &halo, None, &Circle::new(sun_c, 26.));
    let sun_grad = Gradient::new_linear((sun_c.0, sun_c.1 - 12.), (sun_c.0, sun_c.1 + 12.)).with_stops([
        (0.0, draw::color(0xFFE048)),
        (1.0, draw::color(0xFF9500)),
    ]);
    scene.fill(Fill::NonZero, Affine::IDENTITY, &sun_grad, None, &Circle::new(sun_c, 12.));

    // 通透蓬松立体白云（去掉生硬灰线，用轻柔和阴影塑造体积感）
    let cloud_base = (center.0 - 4., center.1 + 6.);
    let pill = rect(cloud_base.0 - 17., cloud_base.1 - 3., 34., 15.);
    let c_col = draw::alpha(0xFFFFFF, 0.96);
    scene.fill(Fill::NonZero, Affine::IDENTITY, c_col, None, &Circle::new((cloud_base.0 - 6., cloud_base.1 - 1.), 9.2));
    scene.fill(Fill::NonZero, Affine::IDENTITY, c_col, None, &Circle::new((cloud_base.0 + 3., cloud_base.1 - 4.), 11.2));
    scene.fill(Fill::NonZero, Affine::IDENTITY, c_col, None, &Circle::new((cloud_base.0 + 10., cloud_base.1 + 0.5), 7.8));
    scene.fill(Fill::NonZero, Affine::IDENTITY, c_col, None, &RoundedRect::from_rect(pill, 7.5));
}

/// 绘制 macOS / iOS 风格晶莹立体超椭圆渐变应用图标与居中矢量图案。
pub(crate) fn paint_app_squircle(
    ui: &mut Ui,
    r: Rect,
    radius: f64,
    entry: &AppFolderEntry,
    hovered: bool,
    icons: Option<(&crate::app_folder_icons::AppFolderIcons, f64)>,
) {
    use allegro_theme::{rgba, squircle_path};
    use vello::kurbo::{Cap, Circle, Line};

    let shape = squircle_path(r, radius);
    if matches!(entry.glyph, AppGlyph::Initial(_)) {
        if let Some((cache, dpi)) = icons {
            let edge = r.width().min(r.height());
            if let Some(image) = cache.image(&entry.target, entry.icon_path.as_deref(), edge * dpi) {
                let scale = edge / f64::from(image.width.max(image.height));
                let (w, h) = (f64::from(image.width) * scale, f64::from(image.height) * scale);
                let bounds = rect(r.center().x - w / 2., r.center().y - h / 2., w, h);
                draw::image(ui.scene, &image, bounds, radius.min(w.min(h) * 0.22));
                if hovered {
                    ui.scene.stroke(&Stroke::new(1.5), Affine::IDENTITY, rgba(0x007AFF, 0.78), None, &shape);
                }
                return;
            }
        }
    }
    // 1. 同色系彩色漫射柔和投影
    ui.scene.fill(
        Fill::NonZero,
        Affine::translate((0., 2.8)),
        rgba(entry.grad_bot, 0.28),
        None,
        &shape,
    );
    ui.scene.fill(
        Fill::NonZero,
        Affine::translate((0., 1.0)),
        rgba(0x090D16, 0.14),
        None,
        &shape,
    );
    // 2. 饱满 Apple 垂直色彩渐变底
    let grad = Gradient::new_linear((r.x0, r.y0), (r.x0, r.y1)).with_stops([
        (0.0, draw::color(entry.grad_top)),
        (1.0, draw::color(entry.grad_bot)),
    ]);
    ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &grad, None, &shape);

    // 3. 顶部弧面晶莹光泽 + 悬停聚焦环
    let sheen = Gradient::new_linear((r.x0, r.y0), (r.x0, r.y0 + r.height() * 0.52)).with_stops([
        (0.0, rgba(0xFFFFFF, 0.30)),
        (1.0, rgba(0xFFFFFF, 0.0)),
    ]);
    ui.scene.fill(Fill::NonZero, Affine::IDENTITY, &sheen, None, &shape);

    ui.scene.stroke(
        &Stroke::new(if hovered { 2.0 } else { 0.9 }),
        Affine::IDENTITY,
        rgba(0xFFFFFF, if hovered { 0.94 } else { 0.46 }),
        None,
        &shape,
    );

    // 4. 居中精工纯白矢量徽标
    let cx = r.center().x;
    let cy = r.center().y;
    let s = (r.width().min(r.height()) * 0.46).clamp(14., 32.);
    let white = draw::alpha(0xFFFFFF, 0.96);
    let soft_w = draw::alpha(0xFFFFFF, 0.28);
    let stroke = Stroke::new((s * 0.11).clamp(1.6, 3.0)).with_caps(Cap::Round);

    match entry.glyph {
        AppGlyph::Folder => {
            let tab = rect(cx - s * 0.50, cy - s * 0.36, s * 0.42, s * 0.18);
            let body = rect(cx - s * 0.50, cy - s * 0.24, s, s * 0.64);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, white, None, &RoundedRect::from_rect(tab, s * 0.08));
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, white, None, &RoundedRect::from_rect(body, s * 0.14));
        }
        AppGlyph::Terminal => {
            let mut prompt = BezPath::new();
            prompt.move_to((cx - s * 0.36, cy - s * 0.24));
            prompt.line_to((cx - s * 0.06, cy));
            prompt.line_to((cx - s * 0.36, cy + s * 0.24));
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &prompt);
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &Line::new((cx + s * 0.05, cy + s * 0.24), (cx + s * 0.38, cy + s * 0.24)));
        }
        AppGlyph::Browser => {
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &Circle::new((cx, cy), s * 0.46));
            let mut needle = BezPath::new();
            needle.move_to((cx + s * 0.24, cy - s * 0.24));
            needle.line_to((cx + s * 0.06, cy + s * 0.06));
            needle.line_to((cx - s * 0.24, cy + s * 0.24));
            needle.line_to((cx - s * 0.06, cy - s * 0.06));
            needle.close_path();
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, white, None, &needle);
        }
        AppGlyph::Settings => {
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &Circle::new((cx, cy), s * 0.28));
            for k in 0..6 {
                let a = k as f64 * std::f64::consts::TAU / 6.0;
                ui.scene.stroke(
                    &stroke,
                    Affine::IDENTITY,
                    white,
                    None,
                    &Line::new(
                        (cx + a.cos() * s * 0.32, cy + a.sin() * s * 0.32),
                        (cx + a.cos() * s * 0.46, cy + a.sin() * s * 0.46),
                    ),
                );
            }
        }
        AppGlyph::Note => {
            let page = rect(cx - s * 0.38, cy - s * 0.44, s * 0.76, s * 0.88);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, white, None, &RoundedRect::from_rect(page, s * 0.12));
            for dy in [-0.14, 0.06, 0.24] {
                ui.scene.stroke(
                    &Stroke::new(1.5).with_caps(Cap::Round),
                    Affine::IDENTITY,
                    draw::alpha(entry.grad_bot, 0.72),
                    None,
                    &Line::new((cx - s * 0.20, cy + s * dy), (cx + s * 0.20, cy + s * dy)),
                );
            }
        }
        AppGlyph::Calc => {
            let disp = rect(cx - s * 0.34, cy - s * 0.38, s * 0.68, s * 0.22);
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, soft_w, None, &RoundedRect::from_rect(disp, s * 0.06));
            for row in 0..2 {
                for col in 0..2 {
                    let kc = (cx - s * 0.18 + col as f64 * s * 0.36, cy + s * 0.05 + row as f64 * s * 0.28);
                    let dot_c = if row == 1 && col == 1 { draw::color(0xFF9F0A) } else { white };
                    ui.scene.fill(Fill::NonZero, Affine::IDENTITY, dot_c, None, &Circle::new(kc, s * 0.11));
                }
            }
        }
        AppGlyph::Capture => {
            let o = s * 0.36;
            let l = s * 0.20;
            for (sx, sy) in [(-1., -1.), (1., -1.), (-1., 1.), (1., 1.)] {
                let mut p = BezPath::new();
                p.move_to((cx + sx * o - sx * l, cy + sy * o));
                p.line_to((cx + sx * o, cy + sy * o));
                p.line_to((cx + sx * o, cy + sy * o - sy * l));
                ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &p);
            }
            ui.scene.fill(Fill::NonZero, Affine::IDENTITY, white, None, &Circle::new((cx, cy), s * 0.14));
        }
        AppGlyph::Monitor => {
            let mut wave = BezPath::new();
            wave.move_to((cx - s * 0.44, cy + s * 0.06));
            wave.line_to((cx - s * 0.18, cy + s * 0.06));
            wave.line_to((cx - s * 0.04, cy - s * 0.28));
            wave.line_to((cx + s * 0.12, cy + s * 0.26));
            wave.line_to((cx + s * 0.24, cy + s * 0.02));
            wave.line_to((cx + s * 0.44, cy + s * 0.02));
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &wave);
        }
        AppGlyph::Clock => {
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &Circle::new((cx, cy), s * 0.44));
            ui.scene.stroke(&stroke, Affine::IDENTITY, white, None, &Line::new((cx, cy), (cx, cy - s * 0.24)));
            ui.scene.stroke(&stroke, Affine::IDENTITY, draw::color(0xFF9F0A), None, &Line::new((cx, cy), (cx + s * 0.20, cy + s * 0.10)));
        }
        AppGlyph::Initial(ch) => {
            let txt = ch.to_string();
            let fs = (r.height() * 0.42).clamp(14., 28.) as f32;
            ui.center(&txt, r, fs, 0xFFFFFF, true);
        }
    }
}

fn todo_editor(
    ui: &mut Ui,
    r: Rect,
    x: f64,
    y: f64,
    w: f64,
    editor: &crate::views::TodoEdit,
    accent: u32,
    dark: bool,
    fg: u32,
    muted: u32,
    time: f64,
) {
    let panel_top = y + 30.;
    let panel_h = (r.y1 - panel_top - 10.).max(110.);
    subtle_tile(ui, rect(x, panel_top, w, panel_h), 16., accent, dark);
    ui.label(
        if editor.id.is_some() { "编辑待办" } else { "新建待办" },
        x + 12.,
        panel_top + 10.,
        13.,
        fg,
        true,
        w - 24.,
    );
    let fw = (w - 20.).max(60.);
    let title = rect(x + 10., panel_top + 50., fw, 44.);
    editor_field(
        ui,
        title,
        crate::views::TodoField::Title,
        &editor.title,
        editor.field,
        &editor.preedit,
        accent,
        dark,
        fg,
        muted,
        time,
    );
    if panel_h >= 200. {
        let half = ((fw - 8.) / 2.).max(40.);
        let date = rect(x + 10., panel_top + 100., half, 34.);
        let clock = rect(x + 18. + half, panel_top + 100., half, 34.);
        editor_field(
            ui,
            date,
            crate::views::TodoField::Date,
            &editor.date,
            editor.field,
            &editor.preedit,
            accent,
            dark,
            fg,
            muted,
            time,
        );
        editor_field(
            ui,
            clock,
            crate::views::TodoField::Time,
            &editor.time,
            editor.field,
            &editor.preedit,
            accent,
            dark,
            fg,
            muted,
            time,
        );
    }
    if let Some(error) = &editor.error {
        ui.label(error, x + 12., r.y1 - 66., 12., 0xD93025, false, w - 24.);
    }
    let bw = (fw - 8.) / 2.;
    ui.button(
        rect(x + 10., r.y1 - 44., bw, 34.),
        "取消",
        None,
        Action::TodoCancel,
        true,
        true,
    );
    ui.button(
        rect(x + 18. + bw, r.y1 - 44., bw, 34.),
        "保存",
        None,
        Action::TodoSave,
        false,
        true,
    );
}

fn editor_field(
    ui: &mut Ui,
    r: Rect,
    field: crate::views::TodoField,
    value: &str,
    active: crate::views::TodoField,
    preedit: &str,
    accent: u32,
    dark: bool,
    fg: u32,
    muted: u32,
    time: f64,
) {
    let on = field == active;
    let fill = if ui.glass {
        if on {
            draw::alpha(accent, if dark { 0.22 } else { 0.14 })
        } else if dark {
            draw::alpha(0xFFFFFF, 0.08)
        } else {
            draw::alpha(0xFFFFFF, 0.36)
        }
    } else {
        draw::color(if on {
            mix(ui.s.container, accent, 0.10)
        } else {
            mix(ui.s.container, 0x0F172A, if dark { 0.05 } else { 0.035 })
        })
    };
    fill_alpha_rounded(ui, r, 10., fill);
    let rim = if on {
        draw::alpha(accent, 1.)
    } else {
        draw::alpha(if dark { 0xFFFFFF } else { 0x0F172A }, if dark { 0.14 } else { 0.10 })
    };
    ui.scene.stroke(
        &Stroke::new(if on { 1.4 } else { 0.8 }),
        Affine::IDENTITY,
        rim,
        None,
        &RoundedRect::from_rect(r, 10.),
    );
    let ty = r.y0 + (r.height() - 16.) / 2.;
    let composed = if preedit.is_empty() {
        value.to_owned()
    } else {
        format!("{value}{preedit}")
    };
    if composed.is_empty() {
        ui.label(
            match field {
                crate::views::TodoField::Title => "输入待办标题",
                crate::views::TodoField::Date => "2026-11-25",
                crate::views::TodoField::Time => "18:30",
            },
            r.x0 + 10.,
            ty,
            12.,
            muted,
            false,
            r.width() - 20.,
        );
    } else {
        ui.label(&composed, r.x0 + 10., ty, 12., fg, false, r.width() - 20.);
    }
    if !preedit.is_empty() {
        let base = ui.measure_alpha(value, 12., false);
        let width = ui.measure_alpha(preedit, 12., false).max(1.);
        let available = (r.width() - 20. - base).max(0.);
        if available > 0.5 {
            draw::fill_rounded(
                ui.scene,
                rect(
                    r.x0 + 10. + base.min(r.width() - 20.),
                    r.y0 + r.height() - 8.,
                    width.min(available),
                    1.,
                ),
                0.5,
                accent,
            );
        }
    }
    if on && (time * 2.).rem_euclid(2.) < 1. {
        let tw = ui.measure_alpha(&composed, 12., false).min(r.width() - 22.);
        draw::fill_rounded(
            ui.scene,
            rect(r.x0 + 10. + tw, r.y0 + 9., 1.4, r.height() - 18.),
            0.7,
            accent,
        );
    }
    ui.hit(r, "编辑字段", Action::TodoField(field), true);
}

pub(crate) fn week_days(date: dotisle_domain::desktop_widgets::Date) -> [u32; 7] {
    let start = date.day as i32 - date.weekday() as i32;
    let previous = dotisle_domain::desktop_widgets::Date {
        year: if date.month == 1 { date.year - 1 } else { date.year },
        month: if date.month == 1 { 12 } else { date.month - 1 },
        ..date
    }
    .days();
    std::array::from_fn(|i| {
        let day = start + i as i32;
        if day < 1 {
            (previous as i32 + day) as u32
        } else if day > date.days() as i32 {
            day as u32 - date.days()
        } else {
            day as u32
        }
    })
}

fn week(ui: &mut Ui, x: f64, y: f64, w: f64, date: dotisle_domain::desktop_widgets::Date, fg: u32, blue: u32, dark: bool) {
    let cw = w / 7.;
    for (i, day) in week_days(date).iter().enumerate() {
        let xx = x + i as f64 * cw;
        let today = i == date.weekday();
        if today {
            let pill = rect(xx + 2., y, cw - 4., 68.);
            let grad = Gradient::new_linear((pill.x0, pill.y0), (pill.x0, pill.y1)).with_stops([
                (0.0, draw::alpha(mix(blue, 0xFFFFFF, 0.16), if ui.glass { 0.92 } else { 1.0 })),
                (1.0, draw::alpha(blue, if ui.glass { 0.92 } else { 1.0 })),
            ]);
            ui.scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &grad,
                None,
                &RoundedRect::from_rect(pill, 14.),
            );
        }
        let wd_col = if today {
            0xEBF5FF
        } else if i >= 5 {
            mix(fg, 0x8E8E93, if dark { 0.35 } else { 0.45 })
        } else {
            fg
        };
        ui.center(["一", "二", "三", "四", "五", "六", "日"][i], rect(xx, y + 7., cw, 18.), 12., wd_col, today);
        ui.center(&day.to_string(), rect(xx, y + 32., cw, 26.), 17., if today { 0xFFFFFF } else { fg }, true);
    }
}

pub(crate) fn device_icon(ui: &mut Ui, (x, y): (f64, f64), kind: &str, ink: u32) {
    use vello::{kurbo::BezPath, peniko::Fill};
    let mut path = BezPath::new();
    match kind {
        "mouse" => {
            draw::outline_rounded(ui.scene, rect(x + 5., y, 14., 24.), 7., ink, 1.6);
            path.move_to((x + 12., y + 3.));
            path.line_to((x + 12., y + 9.));
        }
        "keyboard" => {
            draw::outline_rounded(ui.scene, rect(x, y + 4., 24., 16.), 3., ink, 1.5);
            for i in 0..4 {
                for j in 0..2 {
                    draw::circle(ui.scene, x + 5. + i as f64 * 4.5, y + 9. + j as f64 * 4., 0.8, ink);
                }
            }
            path.move_to((x + 6., y + 17.));
            path.line_to((x + 18., y + 17.));
        }
        _ => {
            path.move_to((x + 4., y + 14.));
            path.line_to((x + 4., y + 9.));
            path.curve_to((x + 4., y - 1.), (x + 20., y - 1.), (x + 20., y + 9.));
            path.line_to((x + 20., y + 14.));
            draw::fill_rounded(ui.scene, rect(x + 2., y + 10., 5., 11.), 2.5, ink);
            draw::fill_rounded(ui.scene, rect(x + 17., y + 10., 5., 11.), 2.5, ink);
        }
    }
    ui.scene.stroke(&Stroke::new(1.6), Affine::IDENTITY, draw::color(ink), None, &path);
    let _ = Fill::NonZero;
}

pub(crate) fn usage_duration(ms: f64) -> String {
    let m = (ms.max(0.) / 60000.) as u64;
    if m >= 60 {
        format!("{}小时 {}分", m / 60, m % 60)
    } else {
        format!("{m}分钟")
    }
}
