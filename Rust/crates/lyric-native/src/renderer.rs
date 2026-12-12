//! Vello island painter. The v2 layout, activity model, hit targets and motion are retained.
use crate::{
    layout::{Layout, Rect},
    motion::Frame,
};
use dotisle_render::draw::{Icon, LyricHalo, Text};
use std::{
    collections::HashMap,
    path::Path,
    sync::Arc,
    time::{Duration, Instant},
};
use vello::{
    kurbo::{Affine, BezPath, Cap, Circle, Join, Line, RoundedRect, Stroke},
    peniko::{Blob, Color, Fill, Gradient, ImageAlphaType, ImageData, ImageFormat, Mix},
    Scene as VScene,
};
use windows::{
    core::{Error, Result, HRESULT},
    Win32::Foundation::HWND,
};
fn err(e: impl ToString) -> Error {
    Error::new(HRESULT(0x80004005u32 as i32), e.to_string())
}
fn vr(r: Rect) -> vello::kurbo::Rect {
    vello::kurbo::Rect::new(r.x, r.y, r.x + r.w, r.y + r.h)
}
pub fn color(argb: u32) -> Color {
    Color::from_rgba8(
        (argb >> 16) as u8,
        (argb >> 8) as u8,
        argb as u8,
        (argb >> 24) as u8,
    )
}
fn mix_rgb(a: u32, b: u32, t: f64) -> u32 {
    let t = t.clamp(0., 1.);
    let ch = |shift: u32| -> u32 {
        let av = ((a >> shift) & 255) as f64;
        let bv = ((b >> shift) & 255) as f64;
        (av + (bv - av) * t).round().clamp(0., 255.) as u32
    };
    (ch(16) << 16) | (ch(8) << 8) | ch(0)
}
/// Material route that owns each independent-popup render entry point. Keeping
/// the route explicit lets regression tests cover the island scene, bottom OSD
/// and taskbar top popup separately instead of only the boolean gate.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum PopupRoute {
    Island,
    BottomOsd,
    TopPopup,
}
fn popup_shell_route(route: PopupRoute, surface: crate::surface::Surface, content: bool) -> bool {
    match route {
        PopupRoute::Island | PopupRoute::TopPopup => content && surface.popup_shell(),
        PopupRoute::BottomOsd => surface.popup_shell(),
    }
}

/// Fade one set of text out before the other enters the same screen space.
fn popup_content_weights(mix: f64) -> (f64, f32) {
    const HANDOFF: f64 = 0.4;
    let mix = mix.clamp(0., 1.);
    let outgoing = ((HANDOFF - mix) / HANDOFF).max(0.);
    let incoming = ((mix - HANDOFF) / (1. - HANDOFF)).max(0.);
    (outgoing, incoming as f32)
}

/// Leave the taskbar microstrip alone but share the regular island shell once
/// the taskbar flyout opens. Popups own a separate material route.
fn a1_shell_route(
    is_popup: bool,
    is_taskbar_widget: bool,
    high_contrast: bool,
    reveal: f64,
    compact: Material,
    expanded: Material,
) -> bool {
    !is_popup && !is_taskbar_widget && !high_contrast
        && if reveal < 0.001 { compact == Material::SmokedCrystal } else { expanded == Material::SmokedCrystal }
}

/// Which base shell pipeline owns this paint. The collapsed strip and the
/// expanded card may carry different material choices, so blend their weights
/// by expansion amount. A pure choice (and any same-material morph) therefore
/// stays on one pipeline for the whole transition instead of flashing the
/// smoked crystal shell when the user picked an older material.
fn surface_uses_smoked_crystal(s: &crate::surface::Surface) -> bool {
    let amount = crate::motion::blend(s.reveal, 0.05, 0.92).max(s.overlay.clamp(0., 1.));
    let smoked = (if s.compact == Material::SmokedCrystal { 1. - amount } else { 0. })
        + (if s.material == Material::SmokedCrystal { amount } else { 0. });
    smoked > 0.5
}

/// Defense in depth for every radius that still reaches the GPU. If a caller
/// hands the painter a zero/NaN radius (legacy stored value, a hand-built
/// Scene, an interrupted morph origin), fall back to the shell's own half
/// height instead of painting a square. A degenerate zero-size shape has no
/// arc to paint and stays at 0.
fn paint_safe_radius(radius: f64, shape: Rect) -> f64 {
    if radius.is_finite() && radius >= 0.5 {
        radius
    } else {
        shape.w.min(shape.h).max(0.) / 2.
    }
}

pub struct PreparedCover {
    image: ImageData,
    pub seed: Option<u32>,
}
impl PreparedCover {
    pub fn save_preview(&self, path: &Path) -> std::result::Result<(), String> {
        image::save_buffer(
            path,
            self.image.data.data(),
            self.image.width,
            self.image.height,
            image::ColorType::Rgba8,
        )
        .map_err(|e| e.to_string())
    }
}
/// One text draw recorded by the popup-centering QA probe: the layout rect the
/// painter handed to the text engine plus the measured advance, so a preview
/// can report the painted box of every line without guessing from pixels.
#[derive(Clone, Debug)]
pub struct TextProbe {
    pub text: String,
    pub rect: Rect,
    pub size: f64,
    pub weight: u16,
    pub align: f64,
    pub width: f64,
    /// Draw origin `line_fixed` used for this line; the glyph baseline is
    /// `rect` centre + 0.34 × size (the same optical anchor the painter uses).
    pub baseline: f64,
}

/// One solid/image/vector draw recorded by the QA probe so popup previews can
/// report the painted icon containers, not just text.
#[derive(Clone, Debug)]
pub struct DrawProbe {
    pub kind: &'static str,
    pub rect: Rect,
    pub color: u32,
}

pub struct Renderer {
    transport_ink: Option<(u32, Vec<u32>, u32)>,
    window: HWND,
    gpu: crate::vello_surface::Surface,
    canvas: VScene,
    text: Text,
    /// QA-only: populated while a popup preview asks for text geometry; every
    /// production entry point leaves it `None` so the hot path costs nothing.
    text_probe: Option<Vec<TextProbe>>,
    draw_probe: Option<Vec<DrawProbe>>,
    lyric_halo: LyricHalo,
    blurred_cover: Option<(u32, ImageData)>,
    cover: Option<ImageData>,
    previous_cover: Option<ImageData>,
    notification_icon: Option<ImageData>,
    notification_avatar: Option<ImageData>,
    device_images: HashMap<String, ImageData>,
    cover_palette: crate::cover_color::CoverPalette,
    paint_palette: crate::cover_color::CoverPalette,
    cover_seed: Option<u32>,
    dynamic_resolved: Option<dotisle_domain::dynamic_color::Resolved>,
    color_motion: dotisle_domain::dynamic_color::RoleMotion,
    m3_cache: Option<(u32, bool, dotisle_domain::monet::Scheme)>,
    cover_changed: Instant,
    flip_from: f64,
    /// True while the last painted collapsed capsule had an overflowing live
    /// lyric line scrolling; the owner reads it to keep the frame loop awake.
    pub(crate) lyric_marquee: bool,
    pub body_line_spacing: f64,
    pub body_baseline: f64,
    pub width: u32,
    pub height: u32,
    pub dpi: f32,
}
impl Renderer {
    pub unsafe fn new(hwnd: HWND, width: u32, height: u32, dpi: f32, font: &Path) -> Result<Self> {
        let gpu = crate::vello_surface::Surface::new_island(hwnd, width, height).map_err(err)?;
        let mut text = Text::empty();
        text.register_windows_ui_fonts();
        text.register(font).map_err(err)?;
        // 保留 Google Sans Flex 作为非 Windows 默认系统字体缺失时的安全回退。
        for name in dotisle_render::draw::LATIN_FONTS {
            let _ = text.register(&font.with_file_name(name));
        }
        // Register the Japanese fallback only when text first requires it.
        let japanese = font.with_file_name("NotoSansJP.ttf");
        text.defer_japanese(japanese);

        Ok(Self {
            transport_ink: None,
            window: hwnd,
            gpu,
            canvas: VScene::new(),
            text,
            text_probe: None,
            draw_probe: None,
            lyric_halo: LyricHalo::default(),
            color_motion: Default::default(),
            m3_cache: None,
            blurred_cover: None,
            cover: None,
            previous_cover: None,
            notification_icon: None,
            notification_avatar: None,
            device_images: HashMap::new(),
            cover_palette: Default::default(),
            paint_palette: Default::default(),
            cover_seed: None,
            dynamic_resolved: None,
            cover_changed: Instant::now() - Duration::from_secs(1),
            flip_from: 0.,
            lyric_marquee: false,
            body_line_spacing: 1.448,
            body_baseline: 1.16,
            width,
            height,
            dpi,
        })
    }
    fn fill(&mut self, r: Rect, radius: f64, c: u32) {
        if self.draw_probe.is_some() && r.w > 0. && r.h > 0. {
            if let Some(probe) = &mut self.draw_probe {
                probe.push(DrawProbe { kind: "fill", rect: r, color: c });
            }
        }
        if r.w > 0. && r.h > 0. {
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                color(c),
                None,
                &RoundedRect::from_rect(vr(r), radius),
            );
        }
    }
    fn outline(&mut self, r: Rect, radius: f64, c: u32, width: f64) {
        self.canvas.stroke(
            &Stroke::new(width),
            Affine::IDENTITY,
            color(c),
            None,
            &RoundedRect::from_rect(vr(r), radius),
        );
    }
    fn line(&mut self, a: (f64, f64), b: (f64, f64), c: u32, width: f64) {
        self.canvas.stroke(
            &Stroke::new(width).with_caps(vello::kurbo::Cap::Round),
            Affine::IDENTITY,
            color(c),
            None,
            &Line::new(a, b),
        );
    }
    fn ring(&mut self, x: f64, y: f64, r: f64, c: u32, width: f64) {
        self.canvas.stroke(
            &Stroke::new(width),
            Affine::IDENTITY,
            color(c),
            None,
            &Circle::new((x, y), r),
        );
    }
    /// Determinate byte progress or an indeterminate rotating arc; never a fake percentage.
    fn update_ring(
        &mut self,
        x: f64,
        y: f64,
        radius: f64,
        progress: f64,
        time: f64,
        animate: bool,
        accent: u32,
    ) {
        let track = self.m3_cache.map(|(_, _, c)| c.outline).unwrap_or(0x43534c);
        self.ring(x, y, radius, 0xff000000 | track, 3.);
        let fraction = if progress < 0. {
            0.22
        } else {
            progress.clamp(0., 1.)
        };
        let start = if progress < 0. && animate {
            time / 1200. * std::f64::consts::TAU
        } else {
            -std::f64::consts::FRAC_PI_2
        };
        if fraction >= 0.9999 {
            self.ring(x, y, radius, accent, 3.);
            return;
        }
        if fraction <= 0. {
            return;
        }
        let mut path = BezPath::new();
        let steps = (fraction * 120.).ceil().max(2.) as usize;
        for i in 0..=steps {
            let angle = start + fraction * std::f64::consts::TAU * i as f64 / steps as f64;
            let p = (x + radius * angle.cos(), y + radius * angle.sin());
            if i == 0 {
                path.move_to(p)
            } else {
                path.line_to(p)
            }
        }
        self.canvas.stroke(
            &Stroke::new(3.).with_caps(Cap::Round),
            Affine::IDENTITY,
            color(accent),
            None,
            &path,
        );
    }
    fn clip(&mut self, r: Rect, radius: f64, alpha: f32) {
        self.canvas.push_layer(
            Mix::Normal,
            alpha.clamp(0., 1.),
            Affine::IDENTITY,
            &RoundedRect::from_rect(vr(r), radius),
        );
    }
    fn text_at(&mut self, text: &str, r: Rect, size: f64, weight: i32, c: u32, align: f64) {
        if r.w <= 0. || r.h <= 0. {
            return;
        }
        if self.text_probe.is_some() {
            let weight = weight.clamp(0, 1000) as u16;
            let width = self.text.measure_weighted(text, size as f32, weight).min(r.w);
            let baseline = r.y + r.h / 2. + size * 0.34
                - self.text.fixed_baseline(text, size as f32, weight);
            if let Some(probe) = &mut self.text_probe {
                probe.push(TextProbe {
                    text: text.to_owned(),
                    rect: r,
                    size,
                    weight,
                    align,
                    width,
                    baseline,
                });
            }
        }
        // Baseline anchoring keeps every installed family at the same optical centre.
        self.text.line_fixed(
            &mut self.canvas,
            text,
            vr(r),
            size as f32,
            c,
            weight.clamp(0, 1000) as u16,
            align,
        );
    }
    fn text_mono(&mut self, text: &str, r: Rect, size: f64, weight: i32, c: u32, align: f64) {
        if r.w <= 0. || r.h <= 0. {
            return;
        }
        self.text.line_face(
            &mut self.canvas,
            "Space Mono",
            text,
            vr(r),
            size as f32,
            c,
            weight.clamp(0, 1000) as u16,
            align,
        );
    }
    fn text_line(&mut self, text: &str, r: Rect, size: f64, weight: i32, c: u32) {
        self.text_at(text, r, size, weight, c, 0.);
    }
    /// 超长文本在右端安全省略，避免使用会击穿黑曜石外壳露白的 DestOut 混合模式。
    fn text_line_fade(&mut self, text: &str, r: Rect, size: f64, weight: i32, c: u32, align: f64) {
        if text.is_empty() || r.w <= 0. || r.h <= 0. {
            return;
        }
        let clamped_w = weight.clamp(0, 600) as u16;
        let measured = self.text.measure_weighted(text, size as f32, clamped_w);
        if measured <= r.w {
            self.text_at(text, r, size, clamped_w as i32, c, align);
            return;
        }
        let clipped = self.elided_line(text, r.w, size as f32, clamped_w);
        self.text_at(&clipped, r, size, clamped_w as i32, c, align);
    }
    fn image(&mut self, image: &ImageData, r: Rect, radius: f64, opacity: f32) {
        if let Some(probe) = &mut self.draw_probe {
            probe.push(DrawProbe { kind: "image", rect: r, color: 0 });
        }
        self.clip(r, radius, opacity);
        dotisle_render::draw::image(&mut self.canvas, image, vr(r), radius);
        self.canvas.pop_layer();
    }
    fn icon(&mut self, kind: Icon, r: Rect, c: u32) {
        if let Some(probe) = &mut self.draw_probe {
            probe.push(DrawProbe { kind: "icon", rect: r, color: c });
        }
        self.clip(r, 0., (c >> 24) as f32 / 255.);
        if matches!(kind, Icon::Focus) {
            dotisle_render::control_icons::icon(
                &mut self.canvas,
                kind,
                r.x,
                r.y,
                r.w,
                c & 0xffffff,
            );
        } else {
            dotisle_render::draw::icon(&mut self.canvas, kind, r.x, r.y, r.w, c & 0xffffff);
        }
        self.canvas.pop_layer();
    }
    fn collect(&mut self, draw: impl FnOnce(&mut Self)) -> VScene {
        let outer = std::mem::take(&mut self.canvas);
        draw(self);
        std::mem::replace(&mut self.canvas, outer)
    }
    pub fn set_font_family(&mut self, family: &str) {
        self.text.set_family(family);
    }
    /// Enable/disable QA text recording. Popup previews enable it and read the
    /// boxes after each render; production never touches it.
    pub fn set_text_probe(&mut self, on: bool) {
        self.text_probe = on.then(Vec::new);
        self.draw_probe = on.then(Vec::new);
    }
    pub fn clear_text_probe(&mut self) {
        if let Some(probe) = &mut self.text_probe {
            probe.clear();
        }
        if let Some(probe) = &mut self.draw_probe {
            probe.clear();
        }
    }
    pub fn take_text_probe(&mut self) -> Vec<TextProbe> {
        self.text_probe.as_mut().map(std::mem::take).unwrap_or_default()
    }
    pub fn take_draw_probe(&mut self) -> Vec<DrawProbe> {
        self.draw_probe.as_mut().map(std::mem::take).unwrap_or_default()
    }
    pub unsafe fn measure_line(&mut self, text: &str, size: f64) -> Result<f64> {
        Ok(self.text.measure(text, size as f32, false))
    }
    /// Weight-aware width for text that is painted at a non-default weight.
    pub unsafe fn measure_line_weighted(&mut self, text: &str, size: f64, weight: u16) -> Result<f64> {
        Ok(self.text.measure_weighted(text, size as f32, weight))
    }
    pub fn status_indicator(&mut self, _label: &str, dot: Rect, text: Rect) -> Rect {
        let center = text.y + text.h / 2.;
        Rect::new(dot.x, center - dot.h / 2., dot.w, dot.h)
    }
    pub fn compact_metrics(&self, font: f64, double: bool, scale: f64) -> (f64, f64, f64) {
        crate::compact::group_metrics(font, self.body_line_spacing, scale, double)
    }
    pub fn compact_height(&self, font: f64, double: bool, scale: f64) -> f64 {
        crate::compact::capsule_height(font, self.body_line_spacing, scale, double)
    }
    fn decode(
        bytes: &[u8],
        max_side: u32,
    ) -> std::result::Result<ImageData, Box<dyn std::error::Error>> {
        let mut reader =
            image::ImageReader::new(std::io::Cursor::new(bytes)).with_guessed_format()?;
        reader.limits(image::Limits::default());
        let image = reader.decode()?;
        let image = if image.width().max(image.height()) > max_side {
            image.thumbnail(max_side, max_side)
        } else {
            image
        }.into_rgba8();
        let (w, h) = image.dimensions();
        Ok(ImageData {
            data: Blob::new(Arc::new(image.into_raw())),
            format: ImageFormat::Rgba8,
            alpha_type: ImageAlphaType::Alpha,
            width: w,
            height: h,
        })
    }
    pub fn prepare_cover(
        bytes: Option<&[u8]>,
    ) -> std::result::Result<Option<PreparedCover>, String> {
        let decoded = bytes
            .map(|bytes| Self::decode(bytes, 512))
            .transpose()
            .map_err(|e| e.to_string())?;
        Ok(decoded.map(|image| {
            let small = image::ImageBuffer::<image::Rgba<u8>, _>::from_raw(image.width, image.height, image.data.data())
                .map(|rgba| image::imageops::thumbnail(&rgba, 64, 64));
            let seed = small
                .as_ref()
                .and_then(|p| dotisle_domain::monet::seed(p.as_raw()));
            PreparedCover {
                image,
                seed,
            }
        }))
    }
    pub fn apply_cover(&mut self, prepared: Option<PreparedCover>) {
        let phase = (self.flip_from
            + (1. - self.flip_from) * self.cover_changed.elapsed().as_secs_f64() / 0.28)
            .clamp(0., 1.);
        if self.previous_cover.is_none() {
            self.previous_cover = self.cover.clone();
            self.flip_from = 0.;
        } else if phase >= 0.5 {
            self.previous_cover = self.cover.clone();
            self.flip_from = 1. - phase;
        } else {
            self.flip_from = phase;
        }
        self.cover = None;
        self.blurred_cover = None;
        self.cover_palette = Default::default();
        self.cover_seed = None;
        if let Some(p) = prepared {
            self.cover_seed = p.seed;
            if let Some(seed) = p.seed {
                let roles = dotisle_domain::dynamic_color::roles(seed, true, true, false);
                self.cover_palette = crate::cover_color::CoverPalette {
                    background: roles.surface_container_high,
                    accent: roles.primary,
                };
            }
            self.paint_palette = self.cover_palette;
            self.cover = Some(p.image);
        }
        self.cover_changed = Instant::now();
    }
    pub fn artwork_seed(&self) -> Option<u32> {
        self.cover_seed
    }
    pub fn clear_track_cover(&mut self) {
        self.cover = None;
        self.previous_cover = None;
        self.blurred_cover = None;
        self.cover_seed = None;
        self.cover_palette = Default::default();
        self.paint_palette = Default::default();
        self.flip_from = 1.;
    }
    pub unsafe fn set_cover(
        &mut self,
        bytes: Option<&[u8]>,
    ) -> std::result::Result<(), Box<dyn std::error::Error>> {
        let prepared = Self::prepare_cover(bytes)?;
        self.apply_cover(prepared);
        Ok(())
    }
    pub(crate) fn decode_notification_icon(bytes: &[u8]) -> std::result::Result<ImageData, Box<dyn std::error::Error>> {
        Self::decode(bytes, 256)
    }
    pub unsafe fn set_notification_icon(
        &mut self,
        bytes: Option<&[u8]>,
    ) -> std::result::Result<(), Box<dyn std::error::Error>> {
        self.notification_icon = None;
        self.notification_avatar = None;
        self.notification_icon = bytes.map(Self::decode_notification_icon).transpose()?;
        Ok(())
    }
    pub fn set_notice_images(&mut self, notice: &crate::notifications::Notice) {
        self.notification_icon = notice.fallback_icon().and_then(|bytes| Self::decode_notification_icon(bytes).ok());
        // QQ's optional sender avatar remains visible as a badge on the app icon.
        self.notification_avatar = notice.source_id.as_ref().and(notice.icon.as_deref())
            .and_then(|bytes| Self::decode_notification_icon(bytes).ok());
    }
    pub fn refresh_notification_icon(&mut self, notice: &crate::notifications::Notice, icons: &mut crate::app_icon::Cache) -> bool {
        let pixels = crate::app_icon::pixels(42. * f64::from(self.dpi) / 96.);
        let Some(image) = icons.get(notice.icon_source(), pixels).image() else { return false };
        if self.notification_icon.as_ref().is_some_and(|old| old.data.id() == image.data.id()) {
            return false;
        }
        self.notification_icon = Some(image);
        true
    }
    pub fn material_theme(&self, material: Material, cover_background: bool) -> MaterialTheme {
        MaterialTheme {
            roles: self.dynamic_resolved.map(|v| v.roles),
            material,
            cover_background,
            palette: self.paint_palette,
            cover: if cover_background { self.cover.clone() } else { None },
            high_contrast: false,
        }
    }
    pub unsafe fn set_material_theme(&mut self, theme: &MaterialTheme) -> Result<()> {
        if let Some(roles) = theme.roles {
            let mut resolved = dotisle_domain::dynamic_color::resolve(
                dotisle_domain::dynamic_color::Source::Custom,
                None,
                None,
                0x496b55,
                true,
                false,
            );
            resolved.roles = roles;
            self.dynamic_resolved = Some(resolved);
            self.m3_cache = Some((resolved.seed, true, roles.ui()));
        }
        self.cover_palette = theme.palette;
        self.paint_palette = theme.palette;
        self.blurred_cover = None;
        self.cover = theme.cover.clone();
        Ok(())
    }
    pub fn preview_palette(&self) -> (u32, u32) {
        (self.paint_palette.background, self.paint_palette.accent)
    }
    pub fn preview_art(&self, path: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
        if let Some(image) = &self.cover {
            if let Some(p) = path.parent() {
                std::fs::create_dir_all(p)?;
            }
            image::save_buffer(
                path,
                image.data.data(),
                image.width,
                image.height,
                image::ColorType::Rgba8,
            )?;
        }
        Ok(())
    }
    fn cover(&mut self, r: Rect, radius: f64, opacity: f32) {
        if let Some(image) = self.cover.clone() {
            self.image(&image, r, radius, opacity);
        } else {
            let tones = self
                .m3_cache
                .map(|(_, _, c)| c)
                .unwrap_or_else(|| dotisle_domain::dynamic_color::scheme(0x496b55, true));
            self.fill(r, radius, 0xff000000 | tones.secondary_container);
            let size = r.w * 0.56;
            self.icon(
                Icon::Music,
                Rect::new(r.x + (r.w - size) / 2., r.y + (r.h - size) / 2., size, size),
                0xff000000 | tones.on_secondary_container,
            );
        }
    }
    fn flipping_cover(&mut self, r: Rect, radius: f64, s: &Scene<'_>) {
        let t = if s.animate {
            (self.flip_from + (1. - self.flip_from) * s.cover_age_ms / 280.).clamp(0., 1.)
        } else {
            1.
        };
        if t >= 1. || self.previous_cover.is_none() {
            self.cover(r, radius, s.cover_opacity as f32);
            return;
        }
        let sx = (std::f64::consts::PI * t).cos().abs().max(0.018);
        let sy = 1. - 0.06 * (std::f64::consts::PI * t).sin();
        let image = if t < 0.5 {
            self.previous_cover.clone()
        } else {
            self.cover.clone()
        };
        let part = self.collect(|a| {
            if let Some(image) = image {
                a.image(&image, r, radius, s.cover_opacity as f32);
            } else {
                a.cover(r, radius, s.cover_opacity as f32);
            }
        });
        let cx = r.x + r.w / 2.;
        let cy = r.y + r.h / 2.;
        self.canvas.append(
            &part,
            Some(
                Affine::translate((cx, cy))
                    * Affine::scale_non_uniform(sx, sy)
                    * Affine::translate((-cx, -cy)),
            ),
        );
    }
    fn surface_spec(s: &Scene<'_>) -> crate::surface::Surface {
        crate::surface::Surface {
            material: s.material,
            compact: if s.mini {
                s.mini_capsule
            } else {
                s.classic_capsule
            },
            reveal: s.frame.card_reveal,
            overlay: s.notification_mix.max(s.osd_mix).max(s.alert_mix),
            mini: s.mini,
            transparent: s.transparent,
            cover_background: s.expanded_cover_background,
            compact_cover_background: s.cover_background,
            cover_overlay: s.cover_overlay && !s.dynamic_high_contrast,
            card_frost: s.acrylic_card_frost,
            card_opacity: if s.dynamic_high_contrast {
                0.
            } else {
                s.acrylic_card_opacity
            },
            capsule_frost: s.acrylic_capsule_frost,
            capsule_opacity: if s.dynamic_high_contrast {
                0.
            } else {
                s.acrylic_capsule_opacity
            },
            high_contrast: s.dynamic_high_contrast,
        }
    }
    fn music_surface_spec(s: &Scene<'_>) -> crate::surface::Surface {
        let mut surface = Self::surface_spec(s);
        let immersion = lyric_core::music_layout::immersion_amount(
            s.music_layout,
            s.music_mix,
            s.custom_geometry.is_some(),
        );
        if s.panel.is_none()
            && s.notification.is_none()
            && s.osd.is_none() && s.alert.is_none()
            && immersion > 0.
            && !s.dynamic_high_contrast
        {
            // 音乐展开卡尊重用户的材质选择：玄墨水晶继续保持自身烟熏水晶外壳，
            // 曜光玻璃 / 亚克力走恢复后的旧材质管线，不再被强制改成其他材质。
            // 封面叠层与磨砂增强仍统一施加，让三种材质下的音乐卡都保留封面氛围。
            surface.cover_background = s.expanded_cover_background;
            surface.cover_overlay = s.cover_overlay;
            surface.card_frost = surface.card_frost + (64. - surface.card_frost) * immersion;
            surface.card_opacity = surface.card_opacity + (62. - surface.card_opacity) * immersion;
        }
        surface
    }
    fn material_surface(&mut self, r: Rect, radius: f64, s: crate::surface::Surface) {
        self.material_surface_impl(r, radius, s, None, LightFieldCtx::default());
    }
    /// 材质分派：玄墨水晶（SmokedCrystal）走 5.5.5 烟熏水晶管线；
    /// 耀光玻璃（LightField）与亚克力（AcrylicClassic）走 5.5.2 旧材质管线。
    /// 收起态与展开态可能配置了不同材质，因此用展开量混合两端权重；纯材质选择
    /// 和同材质 morph 全程只会命中同一条管线，不会在过渡中闪回另一种外壳。
    fn material_surface_impl(&mut self, r: Rect, radius: f64, s: crate::surface::Surface, curve: Option<&BezPath>, ctx: LightFieldCtx) {
        if surface_uses_smoked_crystal(&s) {
            self.smoked_crystal_surface_impl(r, radius, s, curve, ctx);
        } else {
            self.classic_material_surface_impl(r, radius, s, curve, ctx);
        }
    }
    /// 5.5.2 旧材质管线：曜光玻璃的垂直纵深冰雾渐变，或亚克力的底色渐变 +
    /// 左上柔和天光散射 + 克制主色氛围辉光。这条管线不叠加 5.5.5 的烟熏水晶层，
    /// 恢复后的外观与旧版本保持一致。
    fn classic_material_surface_impl(&mut self, r: Rect, radius: f64, s: crate::surface::Surface, curve: Option<&BezPath>, ctx: LightFieldCtx) {
        if let Some(path) = curve {
            self.canvas.push_clip_layer(Affine::IDENTITY, path);
        } else {
            self.clip(r, radius, 1.);
        }
        let clipped_rect = curve.is_none();
        let shape_radius = 0.;
        let p = s.paint(self.paint_palette);
        let argb = |alpha: f64, rgb: u32| -> Color {
            color((((alpha.clamp(0., 1.) * 255.).round() as u32) << 24) | (rgb & 0xffffff))
        };
        if p.light_field > 0.99 {
            // 曜光视效（Lumen Glass, LightField）基底：上墨黑丝绒 -> 下通透冰雾玻璃（垂直纵深渐透）
            let gradient = if r.h > 64. {
                Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                    (0.00, color(0xF3050609)),
                    (0.42, color(0xE607090F)),
                    (0.74, color(0xB812182B)),
                    (1.00, color(0x941E2844)),
                ])
            } else {
                Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                    (0.00, color(0xED050609)),
                    (0.55, color(0xD60A0D16)),
                    (1.00, color(0xB8182138)),
                ])
            };
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &gradient,
                None,
                &RoundedRect::from_rect(vr(r), shape_radius),
            );
        } else {
            let gradient = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h))
                .with_stops([color(p.top), color(p.bottom)]);
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &gradient,
                None,
                &RoundedRect::from_rect(vr(r), shape_radius),
            );
            // 升级版亚克力物理环境光层：左上柔和天光散射 + 极克制主色氛围辉光
            if matches!(s.material, Material::AcrylicClassic) || matches!(s.compact, Material::AcrylicClassic) {
                let sky_sheen = Gradient::new_linear((r.x, r.y), (r.x + r.w * 0.45, r.y + r.h))
                    .with_stops([
                        (0.00, color(0x16FFFFFF)),
                        (0.38, color(0x06FFFFFF)),
                        (1.00, color(0x00FFFFFF)),
                    ]);
                self.canvas.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    &sky_sheen,
                    None,
                    &RoundedRect::from_rect(vr(r), shape_radius),
                );
                if p.tint > 0.01 {
                    let aura = Gradient::new_radial(
                        (r.x + r.w * 0.18, r.y + r.h * 0.24),
                        (r.w * 0.65).max(110.) as f32,
                    )
                    .with_stops([
                        (0.0, color((((0.14 * p.tint).clamp(0., 0.24) * 255.) as u32) << 24 | (self.paint_palette.accent & 0xffffff))),
                        (1.0, color(0x00000000)),
                    ]);
                    self.canvas.fill(
                        Fill::NonZero,
                        Affine::IDENTITY,
                        &aura,
                        None,
                        &RoundedRect::from_rect(vr(r), shape_radius),
                    );
                }
            }
        }
        if p.cover_alpha > 0.001 {
            if let Some(image) = self.cover.clone() {
                // 根据当前展开态选择对应滑块磨砂度（收起态读 capsule_frost，展开态读 card_frost）
                let target_frost = active_cover_frost(p.amount, s.card_frost, s.capsule_frost);
                let blur_key = target_frost.round() as u32;
                if self
                    .blurred_cover
                    .as_ref()
                    .is_none_or(|(key, _)| *key != blur_key)
                {
                    if let Some(rgba) = image::RgbaImage::from_raw(
                        image.width,
                        image.height,
                        image.data.data().to_vec(),
                    ) {
                        let small = if rgba.width().max(rgba.height()) > 192 {
                            image::imageops::thumbnail(&rgba, 192, 192)
                        } else {
                            rgba
                        };
                        let sigma = acrylic_cover_sigma(target_frost, small.width().max(small.height()));
                        let blurred = if sigma > 0.0 {
                            image::imageops::blur(&small, sigma)
                        } else {
                            small
                        };
                        let (w, h) = blurred.dimensions();
                        let mut pixels = blurred.into_raw();
                        for c in pixels.chunks_exact_mut(4) {
                            let r_f = c[0] as f32 / 255.;
                            let g_f = c[1] as f32 / 255.;
                            let b_f = c[2] as f32 / 255.;
                            let lum = 0.2126 * r_f + 0.7152 * g_f + 0.0722 * b_f;
                            c[0] = tone_acrylic_cover_channel(lum, r_f);
                            c[1] = tone_acrylic_cover_channel(lum, g_f);
                            c[2] = tone_acrylic_cover_channel(lum, b_f);
                        }
                        self.blurred_cover = Some((
                            blur_key,
                            ImageData {
                                data: Blob::new(Arc::new(pixels)),
                                width: w,
                                height: h,
                                ..image.clone()
                            },
                        ));
                    }
                }
                let image = self
                    .blurred_cover
                    .as_ref()
                    .map(|(_, i)| i.clone())
                    .unwrap_or(image);
                self.image(&image, r, shape_radius, p.cover_alpha as f32);
                // 按封面叠层强度比例缩放的柔和可读性护罩，避免低叠层压黑或完全遮盖封面细节
                let scrim_w = p.cover_alpha.powf(0.65) * (1. - 0.14 * p.light_field);
                let strip_add = 0.10 * (1. - p.amount);
                let stop_a = |base: f64, cap: f64| -> u32 {
                    (((base + strip_add) * scrim_w).clamp(0., cap) * 255.).round() as u32
                };
                let base_rgb = crate::cover_color::mix(0x0B0F16, self.paint_palette.background, (0.34 * p.tint).clamp(0., 0.45));
                let deep_rgb = crate::cover_color::mix(0x06080D, self.paint_palette.background, (0.20 * p.tint).clamp(0., 0.30));
                let scrim = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                    (0.00, color((stop_a(0.14, 0.62) << 24) | base_rgb)),
                    (0.52, color((stop_a(0.24, 0.70) << 24) | base_rgb)),
                    (1.00, color((stop_a(0.38, 0.78) << 24) | deep_rgb)),
                ]);
                self.canvas.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    &scrim,
                    None,
                    &RoundedRect::from_rect(vr(r), shape_radius),
                );
            }
        }
        let morph_env = if ctx.reveal > 0.02 && ctx.reveal < 0.98 {
            (std::f64::consts::PI * ctx.reveal).sin().powf(0.85)
        } else {
            0.
        };
        let pulse = morph_env;
        let box_shape = RoundedRect::from_rect(vr(r), shape_radius);
        let color_mix = (p.tint.max(p.cover_alpha)).clamp(0., 1.);
        let album_glow_hi = mix_rgb(0xB9D4FF, self.paint_palette.accent, 0.78 * color_mix);
        let album_glow_mid = mix_rgb(0x8BAEFF, self.paint_palette.accent, 0.82 * color_mix);
        if p.light_field > 0.001 {
            let lf = p.light_field;
            // 1. 曜光玻璃底部透镜内部全反射集光（开启封面取色/叠层时平滑融入专辑主题辉光）
            let bottom_glow = Gradient::new_radial(
                (r.x + r.w * 0.5, r.y + r.h * 1.06),
                (r.w * 0.58).max(90.) as f32,
            )
            .with_stops([
                (0.00, argb(0.18 * lf, album_glow_hi)),
                (0.48, argb(0.075 * lf, album_glow_mid)),
                (1.00, argb(0.0, album_glow_mid)),
            ]);
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &bottom_glow, None, &box_shape);
        }
        let ripple_eff = p
            .light_field
            .max(if matches!(s.material, Material::AcrylicClassic) || matches!(s.compact, Material::AcrylicClassic) { 0.80 } else { 0. });
        if ripple_eff > 0.001 {
            let ripple_tint = if p.light_field > 0.5 {
                mix_rgb(0xCFEFFF, self.paint_palette.accent, 0.70 * color_mix)
            } else {
                mix_rgb(0xFFFFFF, self.paint_palette.accent, 0.50)
            };
            if morph_env > 0.02 {
                let breath = Gradient::new_radial(
                    (r.x + r.w * 0.5, r.y + r.h * 0.5),
                    (r.w * 0.55).max(80.) as f32,
                )
                .with_stops([
                    (0.0, argb(0.10 * morph_env * ripple_eff, ripple_tint)),
                    (1.0, argb(0.0, ripple_tint)),
                ]);
                self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &breath, None, &box_shape);
            }
        }
        if p.frost > 0.001 {
            let f_top = (p.frost * 0.075).clamp(0., 0.09);
            let f_mid = f_top * 0.32;
            let frost = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, argb(f_top, 0xFFFFFF)),
                (0.38, argb(f_mid, 0xFFFFFF)),
                (1.00, color(0x00ffffff)),
            ]);
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &frost,
                None,
                &RoundedRect::from_rect(vr(r), shape_radius),
            );
        }
        let edge = Rect::new(r.x + 0.5, r.y + 0.5, (r.w - 1.).max(1.), (r.h - 1.).max(1.));
        if curve.is_some() || clipped_rect {
            self.canvas.pop_layer();
        }
        if p.light_field > 0.001 {
            let lf = p.light_field;
            let boost = (1.0 + 0.32 * pulse) * lf;
            let rim_col = |base_a: f64, rgb: u32| -> Color {
                color((((base_a * boost).clamp(0., 0.85) * 255.).round() as u32) << 24 | (rgb & 0xffffff))
            };
            // 纯净克制的曲面透镜双棱折射边：顶缘微亮冰白、中腰隐入暗透、底缘凝聚清冷折射边
            let rim_grad = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, rim_col(0.22, 0xFFFFFF)),
                (0.35, rim_col(0.06, 0xFFFFFF)),
                (0.75, rim_col(0.18, 0xCFE3FF)),
                (1.00, rim_col(0.46, 0xDCEEFF)),
            ]);
            let inner_rim = color((((0.06 * lf).clamp(0., 1.) * 255.).round() as u32) << 24 | 0xFFFFFF);
            if let Some(path) = curve {
                self.canvas.stroke(&Stroke::new(1.05), Affine::IDENTITY, &rim_grad, None, path);
                self.canvas.stroke(&Stroke::new(0.6), Affine::IDENTITY, inner_rim, None, path);
            } else {
                let outer_rr = RoundedRect::from_rect(vr(edge), (radius - 0.5).max(0.));
                let inner_rr = RoundedRect::from_rect(
                    vr(Rect::new(r.x + 1.1, r.y + 1.1, (r.w - 2.2).max(1.), (r.h - 2.2).max(1.))),
                    (radius - 1.1).max(0.),
                );
                self.canvas.stroke(&Stroke::new(1.05), Affine::IDENTITY, &rim_grad, None, &outer_rr);
                self.canvas.stroke(&Stroke::new(0.6), Affine::IDENTITY, inner_rim, None, &inner_rr);
            }
            return;
        }
        if let Some(path) = curve {
            let top_rim = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, color(((46. + 22. * p.reflection) as u32) << 24 | 0xFFFFFF)),
                (0.35, color(((16. + 10. * p.reflection) as u32) << 24 | 0xFFFFFF)),
                (1.00, color(((22. + 18. * p.reflection) as u32) << 24 | 0xDCE8FF)),
            ]);
            self.canvas.stroke(&Stroke::new(0.95), Affine::IDENTITY, &top_rim, None, path);
            return;
        }
        // 精细双层物理内倒角高光棱边（提升亚克力与弹窗玻璃质感）
        let acrylic_rim = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
            (0.00, color(((44. + 26. * p.reflection) as u32) << 24 | 0xFFFFFF)),
            (0.45, color(((14. + 12. * p.reflection) as u32) << 24 | 0xFFFFFF)),
            (1.00, color(((22. + 22. * p.reflection) as u32) << 24 | 0xDCE8FF)),
        ]);
        self.canvas.stroke(
            &Stroke::new(0.95),
            Affine::IDENTITY,
            &acrylic_rim,
            None,
            &RoundedRect::from_rect(vr(edge), (radius - 0.5).max(0.)),
        );
        self.outline(
            Rect::new(r.x + 1.3, r.y + 1.3, (r.w - 2.6).max(1.), (r.h - 2.6).max(1.)),
            (radius - 1.3).max(0.),
            0x14000000,
            0.7,
        );
    }
    /// ColorOS 17 深色烟熏水晶（Dark Smoked Crystal）Z 轴统一材质渲染管线：
    /// Z0 封面折射采样（saturate 2.35 × brightness 0.58，模糊半径 <= 20px）
    /// Z1 四段垂直中性烟熏水晶渐变遮罩（0% 0.96 -> 30% 0.82 -> 60% 0.52 -> 100% 0.34/0.42，严禁人工蓝紫底色染色）
    /// Z2 随指弥散光层（150px 径向纯白 9%）
    /// Z5 状态涟漪层（420ms ease-out 单圈纯白薄光环）
    /// Z6 光学边框层（亮底无硬白边仅近场 120px 1px 柔亮边；OLED/高对比态 1px rgba(255,255,255,0.14)）
    fn smoked_crystal_surface_impl(&mut self, r: Rect, radius: f64, s: crate::surface::Surface, curve: Option<&BezPath>, ctx: LightFieldCtx) {
        use dotisle_render::tokens::cos17;
        if let Some(path) = curve {
            self.canvas.push_clip_layer(Affine::IDENTITY, path);
        } else {
            self.clip(r, radius, 1.);
        }
        let clipped_rect = curve.is_none();
        let shape_radius = 0.;
        let p = s.paint(self.paint_palette);
        let argb = |alpha: f64, rgb: u32| -> Color {
            color((((alpha.clamp(0., 1.) * 255.).round() as u32) << 24) | (rgb & 0xffffff))
        };
        let box_shape = RoundedRect::from_rect(vr(r), shape_radius);

        // Z0: 若开启封面叠层，先以烟熏水晶光学公式 (saturate 2.35 * brightness 0.58) 渲染模糊封面折射底
        let has_cover_bg = p.cover_alpha > 0.001 && self.cover.is_some();
        if has_cover_bg {
            if let Some(image) = self.cover.clone() {
                let target_frost = active_cover_frost(p.amount, s.card_frost, s.capsule_frost);
                let blur_key = target_frost.round() as u32;
                if self
                    .blurred_cover
                    .as_ref()
                    .is_none_or(|(key, _)| *key != blur_key)
                {
                    if let Some(rgba) = image::RgbaImage::from_raw(
                        image.width,
                        image.height,
                        image.data.data().to_vec(),
                    ) {
                        let small = if rgba.width().max(rgba.height()) > 192 {
                            image::imageops::thumbnail(&rgba, 192, 192)
                        } else {
                            rgba
                        };
                        let sigma = acrylic_cover_sigma(target_frost, small.width().max(small.height()));
                        let blurred = if sigma > 0.0 {
                            image::imageops::blur(&small, sigma)
                        } else {
                            small
                        };
                        let (w, h) = blurred.dimensions();
                        let mut pixels = blurred.into_raw();
                        for c in pixels.chunks_exact_mut(4) {
                            let r_f = c[0] as f32 / 255.;
                            let g_f = c[1] as f32 / 255.;
                            let b_f = c[2] as f32 / 255.;
                            let lum = 0.2126 * r_f + 0.7152 * g_f + 0.0722 * b_f;
                            c[0] = tone_acrylic_cover_channel(lum, r_f);
                            c[1] = tone_acrylic_cover_channel(lum, g_f);
                            c[2] = tone_acrylic_cover_channel(lum, b_f);
                        }
                        self.blurred_cover = Some((
                            blur_key,
                            ImageData {
                                data: Blob::new(Arc::new(pixels)),
                                width: w,
                                height: h,
                                ..image.clone()
                            },
                        ));
                    }
                }
                // 先铺中性暗底避免半透明封面透出锯齿
                self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0xEB040406), None, &box_shape);
                let image = self
                    .blurred_cover
                    .as_ref()
                    .map(|(_, i)| i.clone())
                    .unwrap_or(image);
                self.image(&image, r, shape_radius, p.cover_alpha as f32);
            }
        }

        // Z1: ColorOS 17 四段垂直中性烟熏水晶遮罩（严禁任何蓝/紫/靛蓝底色染色）
        // 0% rgba(0,0,0,0.96) -> 30% rgba(4,4,6,0.82) -> 60% rgba(12,12,14,0.52) -> 100% rgba(16,16,18,0.34/0.42)
        // 无底层封面折射时适当提高中下段不透明度，确保在纯白窗口上呈现干净深炭灰（对比度 >= 7:1）
        let smoked_grad = if has_cover_bg {
            let bot_a = if ctx.white_safe { 0.42 } else { 0.34 };
            Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, color(cos17::GLASS_STOP_0)),
                (0.30, color(cos17::GLASS_STOP_30)),
                (0.60, color(cos17::GLASS_STOP_60)),
                (1.00, argb(bot_a, 0x101012)),
            ])
        } else if p.light_field > 0.5 || s.transparent {
            let bot_rgb = if ctx.oled_rim { 0x2A2A2E } else { 0x101012 };
            let bot_a = if ctx.oled_rim { 0.62 } else { 0.78 };
            Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, color(cos17::GLASS_STOP_0)),
                (0.30, color(0xEA040406)),
                (0.60, color(0xD40C0C0E)),
                (1.00, argb(bot_a, bot_rgb)),
            ])
        } else {
            let bot_rgb = if ctx.oled_rim { 0x2A2A2E } else { 0x101012 };
            Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, color(cos17::GLASS_STOP_0)),
                (0.30, color(0xEF040406)),
                (0.60, color(0xDC0C0C0E)),
                (1.00, argb(0.82, bot_rgb)),
            ])
        };
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &smoked_grad, None, &box_shape);

        // Z2: 随指弥散光层（150px 径向纯白 9%，仅鼠标悬停在卡片内显露）
        if let Some((cx, cy)) = ctx.cursor_pos {
            if r.contains(cx, cy) {
                let cursor_glow = Gradient::new_radial((cx, cy), 150.0).with_stops([
                    (0.00, argb(0.09, 0xFFFFFF)),
                    (0.50, argb(0.035, 0xFFFFFF)),
                    (1.00, color(0x00FFFFFF)),
                ]);
                self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &cursor_glow, None, &box_shape);
            }
        }

        let edge = Rect::new(r.x + 0.5, r.y + 0.5, (r.w - 1.).max(1.), (r.h - 1.).max(1.));
        if curve.is_some() || clipped_rect {
            self.canvas.pop_layer();
        }

        // Z6: 光学边框层（纯黑 OLED 显现 1px rgba(255,255,255,0.14)；指针悬停显露 120px 近场柔亮边）
        if ctx.oled_rim {
            if let Some(path) = curve {
                self.canvas.stroke(&Stroke::new(1.0), Affine::IDENTITY, color(cos17::OLED_INNER_RIM), None, path);
            } else {
                self.outline(edge, (radius - 0.5).max(0.), cos17::OLED_INNER_RIM, 1.0);
            }
        }
        if let Some((cx, cy)) = ctx.cursor_pos {
            if r.contains(cx, cy) {
                let near_rim = Gradient::new_radial((cx, cy), 120.0).with_stops([
                    (0.00, argb(0.36, 0xFFFFFF)),
                    (0.55, argb(0.12, 0xFFFFFF)),
                    (1.00, color(0x00FFFFFF)),
                ]);
                if let Some(path) = curve {
                    self.canvas.stroke(&Stroke::new(1.0), Affine::IDENTITY, &near_rim, None, path);
                } else {
                    self.canvas.stroke(
                        &Stroke::new(1.0),
                        Affine::IDENTITY,
                        &near_rim,
                        None,
                        &RoundedRect::from_rect(vr(edge), (radius - 0.5).max(0.)),
                    );
                }
            }
        }
    }
    /// 统一绘制 5 柱动态音乐音浪：播放时结合频谱与多相位波形大振幅跳动，暂停时静息收落。
    fn paint_wave_bars(
        &mut self,
        origin_x: f64,
        center_y: f64,
        col: u32,
        bar_w: f64,
        step: f64,
        heights: [f64; 5],
        s: &Scene<'_>,
    ) {
        let freqs = [175., 142., 128., 156., 188.];
        let phases = [0.0, 1.15, 2.35, 3.6, 4.8];
        let band_idx = [0usize, 0, 1, 2, 2];
        for (i, base_h) in heights.into_iter().enumerate() {
            let scale = if s.playing && s.has_track {
                let act = s.activity_scales[band_idx[i]].clamp(0.25, 1.0);
                let wave = if s.animate {
                    0.30 + 0.70 * (0.5 + 0.5 * (s.time_ms / freqs[i] + phases[i]).sin())
                } else {
                    0.85
                };
                (0.35 * act + 0.65 * wave).clamp(0.28, 1.0)
            } else {
                0.34
            };
            let bh = (base_h * scale).max(bar_w + 1.0);
            self.fill(
                Rect::new(origin_x + i as f64 * step, center_y - bh * 0.5, bar_w, bh),
                bar_w * 0.5,
                col,
            );
        }
    }

    fn lyric_weight(obsidian: bool, size: f64) -> u16 {
        if obsidian || size >= 19. { 600 } else { 500 }
    }

    /// Collapsed-capsule lyric marquee: hold at the start, scroll at a readable
    /// constant speed, hold at the end, then restart from the start.
    pub(crate) const LYRIC_MARQUEE_DWELL_S: f64 = 1.2;
    pub(crate) const LYRIC_MARQUEE_SPEED_DIP_S: f64 = 42.;

    /// Horizontal draw offset for the current lyric line at `elapsed_ms` since
    /// the line arrived. A line that fits never moves. The last glyph is shown
    /// for the full end dwell; the next cycle starts at the origin again.
    pub(crate) fn lyric_marquee_offset(overflow: f64, elapsed_ms: f64) -> f64 {
        if !(overflow > 0.) || !overflow.is_finite() {
            return 0.;
        }
        let travel = overflow / Self::LYRIC_MARQUEE_SPEED_DIP_S;
        let cycle = Self::LYRIC_MARQUEE_DWELL_S * 2. + travel;
        let phase = (elapsed_ms.max(0.) / 1000.) % cycle;
        if phase <= Self::LYRIC_MARQUEE_DWELL_S {
            0.
        } else if phase < Self::LYRIC_MARQUEE_DWELL_S + travel {
            (phase - Self::LYRIC_MARQUEE_DWELL_S) * Self::LYRIC_MARQUEE_SPEED_DIP_S
        } else {
            overflow
        }
    }

    fn expanded_lyric_sizes(s: &Scene<'_>) -> (f64, f64) {
        let immersion = lyric_core::music_layout::immersion_amount(s.music_layout, s.music_mix, s.custom_geometry.is_some());
        if Self::obsidian_layout(s) && Self::obsidian_music(s) {
            (17_f64.max(s.font_size + 3.), 13.)
        } else if immersion > 0.5 {
            ((s.font_size + 2.) * (1. - immersion) + (s.font_size + 6.).clamp(20., 23.) * immersion, 12.5)
        } else if s.custom_geometry.is_none() && (s.music_mix - 2.).abs() < 0.35 {
            (19_f64.max(s.font_size + 5.), 12.5)
        } else if s.custom_geometry.is_none() && (s.music_mix - 1.).abs() < 0.35 {
            (18_f64.max(s.font_size + 4.), 12.5)
        } else {
            (s.font_size + 2., 12.5)
        }
    }

    fn translation_row(&mut self, text: &str, motion: crate::lyric_presentation::TranslationFrame<'_>, r: Rect, size: f64, ink: u32, align: f64) {
        for (line, alpha) in [(motion.previous, motion.outgoing), (text, motion.mix)] {
            if !line.is_empty() && alpha > 0.001 && r.w > 0. && r.h > 0. {
                self.clip(r, 0., alpha as f32);
                self.text_at(line, r, size, 400, ink, align);
                self.canvas.pop_layer();
            }
        }
    }

    fn lyric_stack(&mut self, mut original: Rect, mut translated: Rect, size: f64, translated_size: f64,
        align: f64, ink: u32, muted: u32, translation: &str, motion: crate::lyric_presentation::TranslationFrame<'_>, s: &Scene<'_>, marquee: bool) {
        let offset = (translated.y + translated.h - original.y - original.h).max(0.) * (1. - motion.presence) / 2.;
        original.y += offset;
        translated.y += offset;
        self.music_lyric(s.lyric, original, size, align, ink, s, marquee);
        self.translation_row(translation, motion, translated, translated_size, muted, align);
    }

    fn music_lyric(&mut self, text: &str, r: Rect, size: f64, align: f64, ink: u32, s: &Scene<'_>, marquee: bool) {
        if text.trim().is_empty() || r.w <= 0. || r.h <= 0. {
            return;
        }
        let weight = 600_u16;
        let full_w = self.text.measure_weighted(text, size as f32, weight);
        let hl = s.highlight.clamp(0., 1.);
        // 收起态胶囊的实时歌词由自己的时钟驱动：整行超宽即滚动（暂停播放也滚），
        // 展开卡片与 mini 胶囊保留 5.5.5 原有溢出行为；关闭动画时胶囊回退为尾部省略号。
        let overflow = (full_w - r.w).max(0.);
        let scrolling = if marquee {
            s.animate && overflow > 0.
        } else {
            overflow > 1.0 && s.animate
        };
        let capsule_marquee = marquee && scrolling;
        if capsule_marquee {
            self.lyric_marquee = true;
        }
        let elided = marquee && !scrolling && overflow > 0.;
        let display = if elided {
            std::borrow::Cow::Owned(self.elided_line(text, r.w, size as f32, weight))
        } else {
            std::borrow::Cow::Borrowed(text)
        };
        let draw_w = if elided {
            self.text
                .measure_weighted(display.as_ref(), size as f32, weight)
                .min(r.w)
        } else {
            full_w
        };
        let scroll = if capsule_marquee {
            Self::lyric_marquee_offset(overflow, s.lyric_age_ms)
        } else if scrolling {
            let pause_s = 1.2_f64;
            let travel_s = overflow / 28.0;
            let cycle_s = pause_s + travel_s + pause_s;
            let age_s = (s.lyric_age_ms / 1000.0).max(0.0);
            let t_in_cycle = age_s % cycle_s;
            if t_in_cycle <= pause_s {
                0.0
            } else if t_in_cycle <= pause_s + travel_s {
                (t_in_cycle - pause_s) * 28.0
            } else {
                overflow
            }
        } else {
            0.0
        };
        let x = if capsule_marquee {
            r.x - scroll
        } else if !marquee && overflow > 1.0 {
            r.x - scroll
        } else {
            r.x + (r.w - draw_w) * align
        };
        let raw_phase = if s.animate {
            (s.lyric_age_ms / 240.).clamp(0., 1.)
        } else {
            1.
        };
        let phase = 1. - (1. - raw_phase).powi(4);
        let y = r.y + 3. * (1. - phase);
        let glyph_width = if capsule_marquee {
            full_w + 8.
        } else if elided {
            draw_w + 2.
        } else {
            (full_w + 8.).max(r.w)
        };
        let glyph_box = vr(Rect::new(x, y, glyph_width, r.h));

        let primary_ink = 0xff000000 | (ink & 0xffffff);
        if !s.has_track || hl <= 0.005 {
            let steady_color = if s.has_track {
                primary_ink
            } else {
                0xA6000000 | (ink & 0xffffff)
            };
            self.clip(Rect::new(r.x, r.y, r.w, r.h + 5.), 0., phase as f32);
            self.text.line_fixed(
                &mut self.canvas,
                display.as_ref(),
                glyph_box,
                size as f32,
                steady_color,
                weight,
                0.,
            );
            self.canvas.pop_layer();
            return;
        }

        let boundary = x + full_w * hl;
        let unplayed_ink = 0xB8000000 | (ink & 0xffffff);
        let split_x = boundary.clamp(r.x, r.x + r.w);
        for (clip, c) in [
            (
                Rect::new(r.x, r.y, (split_x - r.x).max(0.), r.h + 5.),
                primary_ink,
            ),
            (
                Rect::new(split_x, r.y, (r.x + r.w - split_x).max(0.), r.h + 5.),
                unplayed_ink,
            ),
        ] {
            if clip.w > 0. {
                self.clip(clip, 0., phase as f32);
                self.text.line_fixed(
                    &mut self.canvas,
                    display.as_ref(),
                    glyph_box,
                    size as f32,
                    c,
                    weight,
                    0.,
                );
                self.canvas.pop_layer();
            }
        }
    }
    fn compact_music(&mut self, s: &Scene<'_>) {
        let tones = self.m3(s);
        let c = s.layout.capsule;
        let a1 = s.classic_capsule != Material::LightField && !s.dynamic_high_contrast;
        let cover = if a1 {
            s.layout.compact_cover_a1(s.layout_scale)
        } else {
            s.layout.compact_cover(s.layout_scale)
        };
        self.cover(cover, if a1 { 15. } else { 6. }, s.cover_opacity as f32);
        let is_lf = matches!(s.classic_capsule, Material::LightField);
        if is_lf || a1 {
            self.outline(cover, if a1 { 15. } else { 6. }, 0x38FFFFFF, 0.85);
        }
        let live_lyric = s.has_lyric || s.demo && s.has_track && !s.lyric.trim().is_empty();
        let (left, right) = crate::compact::text_insets(a1);
        let viewport = Rect::new(c.x + left, c.y, (c.w - left - right).max(20.), c.h);
        let primary_ink = if a1 { 0xff000000 | (s.text_color & 0xffffff) } else { 0xff000000 | tones.on_surface };
        let secondary_ink = if a1 { 0xb3000000 | (s.text_color & 0xffffff) } else { 0xff000000 | tones.on_surface_variant };
        if a1 && !live_lyric && !s.title.trim().is_empty() {
            let artist_size = (s.font_size * 0.9).clamp(10., 13.);
            let title_width = self.text.measure_weighted(s.title, s.font_size as f32, 600).min(viewport.w);
            self.text_at(s.title, Rect::new(viewport.x, viewport.y, title_width, viewport.h), s.font_size, 600, primary_ink, 0.);
            let space = (viewport.w - title_width - 8.).max(0.);
            self.text_at(s.artist, Rect::new(viewport.x + title_width + 8., viewport.y, space, viewport.h), artist_size, 400, secondary_ink, 0.);
        } else {
            let mut lyric = *s;
            lyric.material = s.classic_capsule;
            lyric.custom_geometry = None;
            lyric.music_mix = 0.;
            let bilingual_size = crate::compact::classic_lyric_size(s.font_size, a1, true);
            let single_size = crate::compact::classic_lyric_size(s.font_size, a1, false);
            let size = single_size + (bilingual_size - single_size) * s.compact_translation.presence;
            let (_, line, second) = self.compact_metrics(bilingual_size, true, s.layout_scale);
            let line = line.min(21.);
            let second = second.min(15.);
            let top = viewport.y + (viewport.h - line - second - 1.) / 2.;
            self.lyric_stack(
                Rect::new(viewport.x, top, viewport.w, line),
                Rect::new(viewport.x, top + line + 1., viewport.w, second),
                size, (s.font_size * 0.78).clamp(9., 11.5), 0.5, primary_ink, secondary_ink,
                s.compact_secondary, s.compact_translation, &lyric, true,
            );
        }
        if a1 {
            // A1 收起态 5 柱音浪：真实多频大振幅跃动，暂停态温和收敛。
            let wave_rgb = s.progress_color & 0xffffff;
            let wave_tint = if wave_rgb == 0xFFFFFF || wave_rgb == 0xDDF6FF {
                0xF2C75C
            } else {
                wave_rgb
            };
            let a = ((255. * s.activity_opacity.max(0.88)) as u32) << 24;
            self.paint_wave_bars(
                c.x + c.w - 28.,
                c.y + c.h * 0.5,
                a | wave_tint,
                2.2,
                3.6,
                [8., 15., 20., 13., 7.],
                s,
            );
        } else if is_lf {
            // 曜光视效胶囊态 4 柱律动声波（开启专辑动态取色时柔和承接专辑亮色，否则保持冰白）
            let scales = [
                s.activity_scales[0],
                s.activity_scales[0] * 0.4 + s.activity_scales[1] * 0.6,
                s.activity_scales[1],
                s.activity_scales[2],
            ];
            let heights = [9., 14., 11., 7.];
            let bar_tint = s.progress_color & 0xffffff;
            let custom_accent = bar_tint != 0xFFFFFF && bar_tint != 0xDDF6FF;
            let palette = if custom_accent {
                [
                    crate::cover_color::mix(bar_tint, 0xFFFFFF, 0.55),
                    crate::cover_color::mix(bar_tint, 0xFFFFFF, 0.35),
                    crate::cover_color::mix(bar_tint, 0xFFFFFF, 0.15),
                    bar_tint,
                ]
            } else {
                [0xFFFFFFu32, 0xF0F9FF, 0xDFF3FF, 0xCBEBFF]
            };
            let a = ((255. * s.activity_opacity) as u32) << 24;
            for i in 0..4 {
                let bh = heights[i] * scales[i];
                self.fill(
                    Rect::new(c.x + c.w - 25. + i as f64 * 4., c.y + c.h / 2. - bh / 2., 2.1, bh),
                    1.05,
                    a | palette[i],
                );
            }
        } else {
            for (i, h) in [10., 14., 8.].iter().enumerate() {
                let scale = s.activity_scales[i];
                self.fill(
                    Rect::new(
                        c.x + c.w - 22. + i as f64 * 4.,
                        c.y + c.h / 2. - h * scale / 2.,
                        2.,
                        h * scale,
                    ),
                    1.,
                    ((255. * s.activity_opacity) as u32) << 24 | (s.progress_color & 0xffffff),
                );
            }
        }
    }
    fn resident_compact(&mut self, s: &Scene<'_>) {
        let c = s.layout.capsule;
        let v = s.resident;
        let tones = self.m3(s);
        let ink = if s.mini && s.mini_light_field {
            s.mini_ink
        } else {
            0xff000000 | tones.on_surface
        };
        let font = if s.mini { crate::compact::mini_font_size(s.font_size) } else { 14. };
        let gutter = if s.mini { 10. } else { 16. };
        if v.page == crate::resident::Page::Time && !s.mini {
            let size = 18.;
            self.icon(Icon::Island, Rect::new(c.x + gutter, c.y + (c.h - size) / 2., size, size), 0xff000000 | tones.primary);
        }
        if matches!(v.page, crate::resident::Page::Device(_)) {
            let right = if s.mini { 36. } else { 52. };
            let name = self.elided_line(&v.label, c.w - gutter * 2. - right, font as f32, 500);
            self.text_at(&name, Rect::new(c.x + gutter, c.y, c.w - gutter * 2. - right, c.h), font, 500, ink, 0.);
            self.text_at(&v.battery, Rect::new(c.x + c.w - gutter - right, c.y, right, c.h), font, 600, ink, 1.);
        } else {
            self.text_at(&v.label, Rect::new(c.x + gutter, c.y, c.w - 2. * gutter, c.h), font, 600, ink, 0.5);
        }
    }
    /// 绘制紧凑时钟线性图标，替代 A3 常驻微条的胶囊符号与呼吸点。
    fn paint_clock_icon(&mut self, cx: f64, cy: f64, radius: f64, col: u32) {
        self.ring(cx, cy, radius, col, 1.5);
        self.line((cx, cy), (cx, cy - radius * 0.55), col, 1.5);
        self.line((cx, cy), (cx + radius * 0.45, cy + radius * 0.15), col, 1.5);
    }

    /// 绘制右箭头 `›` 指示符（用于 A3 待办微条，替代冗余文字徽章）。
    fn paint_chevron_right(&mut self, r: Rect, col: u32) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5;
        let dx = r.w * 0.16;
        let dy = r.h * 0.28;
        let mut p = BezPath::new();
        p.move_to((cx - dx * 0.5, cy - dy));
        p.line_to((cx + dx, cy));
        p.line_to((cx - dx * 0.5, cy + dy));
        let stroke = Stroke::new(1.7).with_caps(Cap::Round).with_join(vello::kurbo::Join::Round);
        self.canvas.stroke(&stroke, Affine::IDENTITY, color(col), None, &p);
    }

    /// A3 常驻时间/性能微条（§5.2）：左中性时钟图标，主行 `HH:MM · M月D日 周X`，副行 `CPU · 内存`，无橙点。
    fn paint_taskbar_resident_strip(
        &mut self,
        c: Rect,
        s: &Scene<'_>,
        ink: u32,
        muted: u32,
        badge_bg: u32,
        badge_rim: u32,
    ) {
        let badge_sz = (c.h - 10.).clamp(24., 28.);
        let badge_r = Rect::new(c.x + 6., c.y + (c.h - badge_sz) / 2., badge_sz, badge_sz);
        self.fill(badge_r, 8., badge_bg);
        self.outline(badge_r, 8., badge_rim, 0.75);
        self.paint_clock_icon(badge_r.x + badge_sz * 0.5, badge_r.y + badge_sz * 0.5, 7.0, ink);

        let text_x = badge_r.x + badge_r.w + 9.;
        let tw = (c.x + c.w - text_x - 12.).max(48.);
        let st = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
        let week = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][(st.wDayOfWeek as usize).min(6)];
        let top_raw = if matches!(s.resident.page, crate::resident::Page::Device(_)) && !s.resident.label.is_empty() {
            s.resident.label.clone()
        } else if !s.resident.clock.is_empty() {
            format!("{} · {}月{}日 {}", s.resident.clock, st.wMonth, st.wDay, week)
        } else {
            format!("{:02}:{:02} · {}月{}日 {}", st.wHour, st.wMinute, st.wMonth, st.wDay, week)
        };
        let sub_raw = if matches!(s.resident.page, crate::resident::Page::Device(_)) && !s.resident.battery.is_empty() {
            format!("电量 {}", s.resident.battery)
        } else if !s.resident.cpu.is_empty() && !s.resident.memory.is_empty() {
            format!("CPU {} · 内存 {}", s.resident.cpu, s.resident.memory)
        } else {
            "点屿常驻 · 点击展开面板".into()
        };
        let top_line = self.elided_line(&top_raw, tw, 13.5, 600);
        let bot_line = self.elided_line(&sub_raw, tw, 12.0, 400);
        self.text_at(&top_line, Rect::new(text_x, c.y + 2.5, tw, 18.0), 13.5, 600, ink, 0.);
        self.text_at(&bot_line, Rect::new(text_x, c.y + 19.5, tw, 15.0), 12.0, 400, muted, 0.);
    }

    /// 任务栏模式底面：支持完全原生融入 Windows 任务栏的「透明融入」及「轻透胶囊」两种风格（§5.2）。
    fn taskbar_widget_surface(&mut self, r: Rect, radius: f64, s: &Scene<'_>) {
        let hovered = s.taskbar_hovered;
        let pressed = s.pressed > 0;
        if s.taskbar_transparent {
            if hovered || pressed {
                if s.taskbar_light {
                    self.fill(r, radius, if pressed { 0x82ffffff } else { 0x62ffffff });
                    self.outline(r, radius, 0x1c0f172a, 0.75);
                } else {
                    self.fill(r, radius, if pressed { 0x26ffffff } else { 0x18ffffff });
                    self.outline(r, radius, 0x28ffffff, 0.75);
                }
            }
            return;
        }
        // §5.2 浅色微条向 #F2F6FA @ 92% 靠拢，描边 rgba(15,23,42,0.08)。
        if s.taskbar_light {
            let fill_col = if pressed {
                0xFA_F6_F9_FC
            } else if hovered {
                0xF0_FF_FF_FF
            } else {
                dotisle_render::tokens::A3_LIGHT_PILL_BG
            };
            self.fill(r, radius, fill_col);
            self.outline(
                r,
                radius,
                if hovered { 0x20_0F_17_2A } else { dotisle_render::tokens::A3_LIGHT_PILL_BORDER },
                1.,
            );
        } else {
            let top_a: u32 = if pressed { 0xf2 } else if hovered { 0xdb } else { 0xe3 };
            let bot_a: u32 = if pressed { 0xf6 } else if hovered { 0xf2 } else { 0xeb };
            let top_rgb = if pressed { 0x1b212e } else if hovered { 0x1e2432 } else { 0x12151e };
            let bot_rgb = if pressed { 0x151a25 } else if hovered { 0x1e2432 } else { 0x0d1119 };
            let grad = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.0, color((top_a << 24) | top_rgb)),
                (1.0, color((bot_a << 24) | bot_rgb)),
            ]);
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &grad,
                None,
                &RoundedRect::from_rect(vr(r), radius),
            );
            self.outline(r, radius, if hovered { 0x34ffffff } else { 0x22ffffff }, 1.);
        }
    }
    /// 任务栏模式高颜值微条内容：播放时直显实时逐字歌词与副行，专注/待办/常驻遵循 §5.2 统一语义与布局。
    fn taskbar_widget_view(&mut self, s: &Scene<'_>) {
        let c = s.layout.capsule;
        let light_ui = s.taskbar_light;
        let tk = dotisle_render::tokens::ThemeTokens::for_theme(!light_ui);
        let ink = tk.text_primary;
        let muted = tk.text_secondary;
        let accent_col = if light_ui {
            dotisle_render::tokens::A3_LIGHT_MUSIC_TEXT
        } else {
            tk.sem_music
        };
        let accent_rgb = accent_col & 0x00ff_ffff;
        let icon_badge_bg = if light_ui { 0x120f172a } else { 0x14ffffff };
        let icon_badge_rim = if light_ui { 0x140f172a } else { 0x18ffffff };
        // §5.2 进度丝：y 从微条底边往上 5..3 (高 2 DIP，底边距底边 3 DIP)，文字区与进度丝严格分离不重叠
        let rail_end_x = c.x + c.w - (c.h * 0.5).max(16.);
        let rail_y = c.y + c.h - 5.0;

        // 1. 活动/常驻状态面板
        if let Some(p) = s.panel {
            if p.kind == crate::resident::KIND || (!s.has_track && p.kind != 1 && p.kind != 2 && p.kind != 3) {
                self.paint_taskbar_resident_strip(c, s, ink, muted, icon_badge_bg, icon_badge_rim);
                return;
            }
            let (glyph, tint, badge_bg) = if p.kind == 1 {
                (Icon::Focus, tk.sem_focus, tk.sem_icon_bg(tk.sem_focus))
            } else if p.kind == 2 {
                (Icon::Check, tk.sem_health, tk.sem_icon_bg(tk.sem_health))
            } else {
                (Icon::Import, accent_col, icon_badge_bg)
            };
            let badge_sz = (c.h - 10.).clamp(24., 28.);
            let badge_r = Rect::new(c.x + 6., c.y + (c.h - badge_sz) / 2., badge_sz, badge_sz);
            self.fill(badge_r, 8., badge_bg);
            self.icon(
                glyph,
                Rect::new(badge_r.x + (badge_sz - 16.) / 2., badge_r.y + (badge_sz - 16.) / 2., 16., 16.),
                tint,
            );
            let show_chevron = p.kind == 2 && c.w >= 160.;
            let trailing_reserve = if show_chevron { 24. } else { 12. };
            let text_x = badge_r.x + badge_r.w + 9.;
            let tw = (c.x + c.w - text_x - trailing_reserve).max(40.);
            let top_size = if p.kind == 1 { 15.0_f32 } else { 14.0_f32 };
            let top_txt = self.elided_line(&p.value, tw, top_size, 600);
            let sub_txt = self.elided_line(&p.title, tw, 12.0, 400);
            let top_y = if p.kind == 1 { c.y + 0.5 } else { c.y + 1.5 };
            let sub_y = if p.kind == 1 { c.y + 15.0 } else { c.y + 18.5 };
            self.text_at(&top_txt, Rect::new(text_x, top_y, tw, 18.0), top_size as f64, 600, ink, 0.);
            self.text_at(&sub_txt, Rect::new(text_x, sub_y, tw, 14.0), 12.0, 400, muted, 0.);
            if show_chevron {
                self.paint_chevron_right(
                    Rect::new(c.x + c.w - 26., c.y + (c.h - 16.) * 0.5, 16., 16.),
                    tk.text_tertiary,
                );
            }
            if p.kind == 1 && p.progress > 0.005 {
                let rail_w = (rail_end_x - text_x).max(20.);
                let rail = Rect::new(text_x, rail_y, rail_w, 2.0);
                self.fill(rail, 1.0, if light_ui { 0x140f172a } else { 0x18ffffff });
                let pw = (rail.w * p.progress.clamp(0., 1.)).max(2.);
                self.fill(Rect::new(rail.x, rail.y, pw, rail.h), 1.0, tk.sem_focus);
            }
            return;
        }

        // 2. 无曲目、无面板时的常驻兜底
        if !s.has_track {
            self.paint_taskbar_resident_strip(c, s, ink, muted, icon_badge_bg, icon_badge_rim);
            return;
        }

        // 3. 播放态任务栏逐字歌词条
        let cover_sz = (c.h - 10.).clamp(24., 28.);
        let cover_rect = Rect::new(c.x + 6., c.y + (c.h - cover_sz) / 2., cover_sz, cover_sz);
        if self.cover.is_some() && s.cover_opacity > 0.01 {
            self.cover(cover_rect, 6., s.cover_opacity as f32);
        } else {
            self.fill(cover_rect, 6., icon_badge_bg);
            self.icon(
                Icon::Music,
                Rect::new(cover_rect.x + 6., cover_rect.y + 6., cover_sz - 12., cover_sz - 12.),
                accent_col,
            );
        }
        self.outline(cover_rect, 6., if light_ui { 0x140f172a } else { 0x18ffffff }, 0.75);

        let show_controls = s.taskbar_hovered;
        let btns = crate::layout::taskbar_widget_buttons(c);
        let right_bound = if show_controls {
            for (id, r) in btns {
                let hovered = s.hover == id;
                let pressed = s.pressed == id;
                if id == 4 {
                    // §5.2 暂停钮 32px 正圆底 rgba(255,255,255,0.12)（浅色 8% 墨黑）
                    let bg = if light_ui {
                        if pressed { 0x260f172a } else if hovered { 0x1c0f172a } else { 0x140f172a }
                    } else if pressed {
                        0x33ffffff
                    } else if hovered {
                        0x28ffffff
                    } else {
                        0x1fffffff
                    };
                    self.fill(r, r.w / 2., bg);
                } else if hovered || pressed {
                    let bg = if light_ui {
                        if pressed { 0x220f172a } else { 0x120f172a }
                    } else if pressed {
                        0x30ffffff
                    } else {
                        0x1cffffff
                    };
                    self.fill(r, r.w / 2., bg);
                }
                let glyph = match id {
                    3 => dotisle_render::transport_icons::Glyph::Prev,
                    5 => dotisle_render::transport_icons::Glyph::Next,
                    _ if s.playing => dotisle_render::transport_icons::Glyph::Pause,
                    _ => dotisle_render::transport_icons::Glyph::Play,
                };
                let g_sz = if id == 4 { 16. } else { 15. };
                let g_rect = Rect::new(r.x + (r.w - g_sz) / 2., r.y + (r.h - g_sz) / 2., g_sz, g_sz);
                let icon_col = if id == 4 || hovered {
                    ink
                } else if light_ui {
                    0xff334155
                } else {
                    0xd0ffffff
                };
                dotisle_render::transport_icons::paint_icon(
                    &mut self.canvas,
                    glyph,
                    s.transport_theme,
                    vr(g_rect),
                    icon_col,
                );
            }
            btns[0].1.x - 8.
        } else {
            let scales = [
                s.activity_scales[0],
                s.activity_scales[0] * 0.4 + s.activity_scales[1] * 0.6,
                s.activity_scales[1],
                s.activity_scales[2],
            ];
            let heights = [8., 13., 10., 6.5];
            let wave_a = ((235. * s.activity_opacity.max(if s.playing { 0.85 } else { 0.35 })) as u32) << 24;
            for i in 0..4 {
                let bh = (heights[i] * if s.playing { scales[i] } else { 0.45 }).max(3.0);
                self.fill(
                    Rect::new(c.x + c.w - 23. + i as f64 * 4.0, c.y + c.h / 2. - bh / 2., 2.0, bh),
                    1.0,
                    wave_a | accent_rgb,
                );
            }
            c.x + c.w - 29.
        };

        let text_x = cover_rect.x + cover_rect.w + 9.;
        let text_w = (right_bound - text_x).max(48.);
        let has_real_lyric = !s.lyric.trim().is_empty() && s.lyric != "打开播放器，开始一首音乐";
        let main_raw = if has_real_lyric {
            s.lyric
        } else if !s.title.is_empty() {
            s.title
        } else {
            "点屿音乐"
        };
        let sub_raw = if has_real_lyric { s.compact_secondary } else { "" };

        let main_elided = self.elided_line(main_raw, text_w, 13.5, 600);
        let main_w = self.text.measure_weighted(&main_elided, 13.5, 600).min(text_w);
        let main_x = text_x + (text_w - main_w) / 2.;
        let raw_phase = if s.animate {
            (s.lyric_age_ms / 240.).clamp(0., 1.)
        } else {
            1.
        };
        let phase = 1. - (1. - raw_phase).powi(4);
        let main_y = c.y + (c.h - 18.) * 0.5 - 7. * s.compact_translation.presence + 3.0 * (1. - phase);
        let main_box = Rect::new(main_x, main_y, main_w + 2., 16.0);

        if has_real_lyric && s.highlight > 0.005 {
            let boundary = main_x + main_w * s.highlight.clamp(0., 1.);
            let unplayed = if light_ui { 0x9064748b } else { 0x7affffff };
            for (clip, col) in [
                (Rect::new(text_x, c.y, (boundary - text_x).max(0.), c.h), accent_col),
                (Rect::new(boundary, c.y, (text_x + text_w - boundary).max(0.), c.h), unplayed),
            ] {
                if clip.w > 0. {
                    self.clip(clip, 0., phase as f32);
                    self.text.line_fixed(&mut self.canvas, &main_elided, vr(main_box), 13.5, col, 600, 0.);
                    self.canvas.pop_layer();
                }
            }
        } else {
            self.text_at(&main_elided, main_box, 13.5, 600, ink, 0.);
        }
        self.translation_row(sub_raw, s.compact_translation, Rect::new(text_x, main_y + 15., text_w, 13.5), 12., muted, 0.5);

        // §5.2 底部 2 DIP 进度丝：y = 底边往上 4 DIP，右止于圆角内避免裁切
        let rail_h = 2.0;
        let rail = Rect::new(text_x, rail_y, (rail_end_x - text_x).max(20.), rail_h);
        self.fill(rail, 1.0, if light_ui { 0x140f172a } else { 0x18ffffff });
        let pw = (rail.w * s.progress.clamp(0., 1.)).max(2.);
        let prog = Rect::new(rail.x, rail.y, pw, rail.h);
        let pgrad = Gradient::new_linear((prog.x, prog.y), (prog.x + prog.w, prog.y)).with_stops([
            (0.0, color(0x88000000 | accent_rgb)),
            (1.0, color(accent_col)),
        ]);
        self.canvas.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            &pgrad,
            None,
            &RoundedRect::from_rect(vr(prog), 1.0),
        );
    }
    fn quota_arc(&mut self, x: f64, y: f64, radius: f64, width: f64, value: Option<f64>, tone: u32, track: u32) {
        self.ring(x,y,radius,track,width);
        let Some(percent)=value.filter(|p|*p>0.) else{return;};
        if percent>=100. {self.ring(x,y,radius,tone,width);return;}
        let arc=vello::kurbo::Arc::new((x,y),(radius,radius),-std::f64::consts::FRAC_PI_2,std::f64::consts::TAU*percent/100.,0.);
        self.canvas.stroke(&Stroke::new(width).with_caps(Cap::Round),Affine::IDENTITY,color(tone),None,&arc);
    }
    fn quota_tile(&mut self, tile: &crate::agent_island::Tile, x: f64, y: f64, r: f64, ink: u32, hour: u32, week: u32, track: u32) {
        use crate::agent_island::Agent;
        if tile.is_relay() || tile.is_source() && tile.hour.is_none() && tile.week.is_none() && tile.fallback_tokens().is_none() || tile.agent() == Some(Agent::Harness) {
            self.ring(x,y,r,track,(r*0.12).clamp(1.6,3.));
        } else if let Some(buckets) = tile.antigravity {
            self.quota_arc(x,y,r,(r*0.12).clamp(1.5,3.5),tile.hour,hour,track);
            self.quota_arc(x,y,r*0.74,(r*0.10).clamp(1.3,3.),tile.week,week,track);
            let shared = buckets.shared.into_iter().flatten().min_by(f64::total_cmp);
            self.quota_arc(x,y,r*0.50,(r*0.09).clamp(1.15,2.6),shared,ink,track);
        } else if let Some(token) = tile.fallback_tokens() {
            self.quota_arc(x,y,r,(r*0.14).clamp(1.8,4.),Some(100. * token.remaining as f64 / token.total as f64),hour,track);
        } else {
            self.quota_arc(x,y,r,(r*0.14).clamp(1.8,4.),tile.hour,hour,track);
            self.quota_arc(x,y,r*0.71,(r*0.12).clamp(1.6,3.),tile.week,week,track);
        }
        let k=r*0.35;
        match tile.agent().or_else(|| tile.relay_trigger().filter(|_| !tile.is_relay())) {
            None => {
                let stroke = (r * 0.09).max(1.);
                self.outline(Rect::new(x-k,y-k*0.64,k*2.,k*1.28),k*0.28,ink,stroke);
                self.line((x+k*0.28,y),(x+k*0.65,y),ink,stroke);
            }
            Some(Agent::Codex) => {
                let rect=Rect::new(x-k,y-k*0.72,k*2.,k*1.44);
                self.outline(rect,k*0.36,ink, (r*0.075).max(1.));
                self.line((x-k*0.51,y-k*0.25),(x-k*0.16,y),ink,1.);
                self.line((x-k*0.16,y),(x-k*0.51,y+k*0.25),ink,1.);
                self.line((x+k*0.08,y+k*0.25),(x+k*0.51,y+k*0.25),ink,1.);
            }
            Some(Agent::ZCode) => {
                let x0=x-k*0.72;let x1=x+k*0.72;let y0=y-k*0.62;let y1=y+k*0.62;
                let stroke=(r*0.092).max(1.);
                self.line((x0,y0),(x1,y0),ink,stroke);
                self.line((x1,y0),(x0,y1),ink,stroke);
                self.line((x0,y1),(x1,y1),ink,stroke);
            }
            Some(Agent::Harness) => {
                let w = (r * 0.105).max(1.);
                self.line((x-k,y+k*0.15),(x-k*0.62,y-k*0.21),ink,w);
                self.line((x-k*0.62,y-k*0.21),(x+k*0.45,y-k*0.25),ink,w);
                self.line((x+k*0.45,y-k*0.25),(x+k,y-k*0.72),ink,w);
                self.line((x+k*0.45,y-k*0.25),(x+k*0.9,y+k*0.54),ink,w);
                self.line((x+k*0.45,y-k*0.25),(x+k*0.18,y+k*0.6),ink,w);
                self.line((x+k*0.18,y+k*0.6),(x-k*0.65,y+k*0.55),ink,w);
            }
            Some(Agent::Cursor) => {
                let w = (r * 0.102).max(1.);
                self.line((x-k*0.7,y-k*0.82),(x+k*0.84,y),ink,w);
                self.line((x+k*0.84,y),(x-k*0.65,y+k*0.82),ink,w);
                self.line((x-k*0.65,y+k*0.82),(x-k*0.7,y-k*0.82),ink,w);
            }
            Some(Agent::Antigravity) => {
                let k = r*0.22;
                let stroke = (r*0.075).max(1.);
                self.line((x-k,y+k*0.68),(x,y-k*0.78),ink,stroke);
                self.line((x,y-k*0.78),(x+k,y+k*0.68),ink,stroke);
                self.line((x-k*0.43,y+k*0.27),(x+k*0.43,y+k*0.27),ink,stroke);
            }
            Some(Agent::Claude) => {
                for i in 0..10 {
                    let a=i as f64*std::f64::consts::TAU/10.;
                    let (dy,dx)=a.sin_cos();
                    let l=k*(if i%3==0 {0.78}else{1.});
                    self.line((x+dx*k*0.18,y+dy*k*0.18),(x+dx*l,y+dy*l),ink,(r*0.075).max(1.));
                }
            }
            Some(agent) => {
                let glyph = agent.name().chars().next().unwrap_or('A').to_string();
                self.text_at(&glyph,Rect::new(x-k,y-k,k*2.,k*2.),(r*0.45).clamp(6.,10.),650,ink,0.5);
            }
        }
    }
    fn quota_label(v: Option<f64>) -> String { v.map_or_else(||"—".to_owned(),|p|format!("{p:.0}%")) }
    fn agent_compact(&mut self, s: &Scene<'_>) {
        let r=s.layout.capsule;
        let dark=!s.layout.is_taskbar() || !s.taskbar_light;
        let (ink,muted,hour,week,track)=Self::quota_colors(dark);
        if s.agent.tiles.is_empty() {
            self.text_at("Codex 等待回答",r,12.,600,ink,0.5);
            return;
        }
        if r.h<25. { self.text_at("AI 额度",r,9.,600,ink,0.5); return; }
        let tiles = s.agent.visible_tiles();
        let n=tiles.len() as f64; let lane=(r.w/n).min(186.); let left=r.x+(r.w-lane*n)/2.;
        for (i,tile) in tiles.iter().enumerate(){
            let x=left+i as f64*lane;
            if lane<100. {self.quota_tile(tile,x+lane/2.,r.y+r.h/2.,13.,ink,hour,week,track);continue;}
            self.quota_tile(tile,x+23.,r.y+r.h/2.,13.,ink,hour,week,track);
            let text_w=(lane-39.).max(1.);
            let harness = tile.agent() == Some(crate::agent_island::Agent::Harness);
            let title=if harness { "Harness" } else if s.agent.prompt.is_some()&&tile.agent()==Some(crate::agent_island::Agent::Codex) {"Codex · 待答"}else{tile.title()};
            let title=self.elided_line(title,text_w,11.,600);
            self.text_line(&title,Rect::new(x+44.,r.y+r.h/2.-14.,text_w,15.),11.,600,ink);
            let value = if harness || tile.is_relay() {
                tile.wallet.first().cloned().unwrap_or_else(|| "余额 —".into())
            } else if tile.antigravity.is_some() {
                tile.wallet.first().cloned().unwrap_or_else(||
                    format!("G 5h {} · 周 {}", Self::quota_label(tile.hour), Self::quota_label(tile.week)))
            } else if let Some(token) = tile.fallback_tokens() {
                token.compact_label()
            } else if tile.is_source() && tile.hour.is_none() && tile.week.is_none() {
                tile.wallet.first().cloned().unwrap_or_else(|| "额度 —".into())
            } else if tile.agent() == Some(crate::agent_island::Agent::ZCode) && tile.hour.is_none() && tile.week.is_none() {
                "—".into()
            } else { format!("5h {} · 周 {}",Self::quota_label(tile.hour),Self::quota_label(tile.week)) };
            let value=self.elided_line(&value,text_w,9.,500);
            self.text_line(&value,Rect::new(x+44.,r.y+r.h/2.+1.,text_w,14.),9.,500,muted);
        }
    }
    fn quota_colors(_dark: bool) -> (u32,u32,u32,u32,u32) {
        use dotisle_render::tokens::cos17;
        (cos17::TEXT_PRIMARY, cos17::TEXT_SECONDARY, cos17::OPPO_BLUE, 0xffa78bfa, cos17::PROGRESS_TRACK)
    }
    fn agent_card(&mut self, s: &Scene<'_>) {
        use crate::agent_island as a;
        use dotisle_render::tokens::cos17;
        let r=Rect::new(0.,0.,s.layout.card.w,s.layout.card.h);
        let dark=s.expressive_dark;
        let (ink,muted,hour,week,track)=Self::quota_colors(dark);
        // ColorOS 17 中性微透磁贴与交互态（严禁人工蓝灰底色）
        let background = cos17::BTN_SUBTLE_BG;
        let selection = cos17::BTN_NEUTRAL_HOVER;
        let v=s.agent;
        let close=a::close(r);
        self.a1_close_button(s, a::COLLAPSE, close);
        if let Some(q)=v.question(){
            let count=v.prompt.as_ref().map_or(1,|p|p.questions.len());
            let head=format!("Codex 等待回答 · {}/{}",v.page+1,count);
            self.text_line(&head,Rect::new(18.,12.,r.w-70.,22.),11.5,500,cos17::TEXT_EYEBROW);
            // Fit the actual request, not a generic confirmation label.
            let mut lines=Vec::new();
            for paragraph in q.text.split('\n') {
                let mut line=String::new();
                for c in paragraph.chars() {
                    line.push(c);
                    if self.text.measure_weighted(&line,12.5,500)>r.w-36. && line.chars().count()>1 {
                        line.pop(); lines.push(line); line=String::from(c);
                    }
                }
                lines.push(line);
            }
            for (i,line) in lines.iter().take(2).enumerate() {
                self.text_line(line,Rect::new(18.,34.+i as f64*15.,r.w-36.,15.),12.5,500,ink);
            }
            for (i,label) in q.labels.iter().enumerate(){
                let bounds=a::option(r,i);
                let selected=!v.editing&&v.answer().contains(label);
                self.fill(bounds,10.,if selected { cos17::OPPO_BLUE } else if s.hover==a::OPTION+i as i32 { selection } else { background });
                if selected{self.icon(Icon::Check,Rect::new(bounds.x+8.,bounds.y+4.,12.,12.),ink);}
                let label = self.elided_line(label, bounds.w - 34., 11.5, 500);
                self.text_line(&label,Rect::new(bounds.x+24.,bounds.y,bounds.w-32.,bounds.h),11.5,500,ink);
            }
            if q.custom {
                let bounds=a::custom(r);
                self.fill(bounds,10.,if v.editing{selection}else{background});
                if v.editing {self.outline(bounds,10.,hour,1.);}
                let line=if v.editing {
                    let value=String::from_utf16_lossy(&v.draft);
                    let tail: String=value.chars().rev().take(32).collect::<Vec<_>>().into_iter().rev().collect();
                    format!("{tail}│")
                }else{v.answer().iter().find(|val|!q.labels.contains(val)).cloned().unwrap_or_else(||"输入自定义回复…".into())};
                self.text_line(&line,Rect::new(bounds.x+12.,bounds.y,bounds.w-24.,bounds.h),11.5,500,if v.editing{ink}else{muted});
            }
            for (label,bounds,enabled) in [("‹",a::prev(r),v.page>0),("›",a::next(r),v.page+1<count),("发送回复",a::send(r),v.can_send())] {
                let is_send=label=="发送回复";
                if !is_send&&count==1 {continue;}
                self.fill(bounds,bounds.h*0.5,if is_send&&enabled{hour}else{cos17::BTN_NEUTRAL_BG});
                self.text_at(label,bounds,if is_send{11.5}else{15.},600,if is_send&&enabled{ink}else if enabled{ink}else{muted},0.5);
            }
            if !v.feedback.is_empty(){
                let x=if count>1 {108.}else{18.};
                self.text_line(v.feedback,Rect::new(x,r.h-32.,(r.w-x-118.).max(1.),22.),11.,500,muted);
            }
            return;
        }
        self.text_line("AI 额度",Rect::new(18.,12.,r.w-64.,22.),11.5,500,cos17::TEXT_EYEBROW);
        let tiles = v.visible_tiles();
        for (i,tile) in tiles.iter().enumerate(){
            let b = a::tile_rect(r, i, tiles.len());
            self.fill(b,14.,background);
            self.quota_tile(tile,b.x+32.,b.y+39.,21.,ink,hour,week,track);
            let w = (b.w - 66.).max(0.);
            let harness = tile.agent() == Some(a::Agent::Harness);
            if let Some(buckets) = tile.antigravity {
                let title = self.elided_line(tile.title(), w, 12., 600);
                self.text_line(&title,Rect::new(b.x+58.,b.y+4.,w,18.),12.,600,ink);
                if buckets.count() == 0 {
                    for (i, line) in tile.wallet.iter().take(2).enumerate() {
                        let line = self.elided_line(line, w, 11., 500);
                        self.text_line(&line, Rect::new(b.x+58., b.y+26.+i as f64*16., w, 15.), 11., 500, muted);
                    }
                    continue;
                }
                let gemini = format!("5h {} · 周 {}",Self::quota_label(buckets.gemini[0]),Self::quota_label(buckets.gemini[1]));
                let shared = if buckets.shared[1].is_some() {
                    format!("5h {} · 周 {}",Self::quota_label(buckets.shared[0]),Self::quota_label(buckets.shared[1]))
                } else { format!("5h {}",Self::quota_label(buckets.shared[0])) };
                for (i,(text,color,weight)) in [("Gemini",muted,500),(gemini.as_str(),ink,600),
                    ("Claude / GPT",muted,500),(shared.as_str(),ink,600)].into_iter().enumerate() {
                    let line=self.elided_line(text,w,10.,weight);
                    self.text_line(&line,Rect::new(b.x+58.,b.y+22.+i as f64*13.,w,13.),10.,i32::from(weight),color);
                }
                continue;
            }
            let title = self.elided_line(tile.title(), w, if harness { 12. } else {13.}, 600);
            self.text_line(&title,Rect::new(b.x+58.,b.y+8.,w,20.),if harness { 12. } else {13.},600,ink);
            if tile.is_relay() {
                let primary = self.elided_line(tile.wallet.first().map(String::as_str).unwrap_or("余额 —"),w,11.5,500);
                self.text_line(&primary,Rect::new(b.x+58.,b.y+31.,w,16.),11.5,500,ink);
                let mode = tile.relay_trigger().map_or("定时检测", a::Agent::name);
                let secondary = self.elided_line(tile.wallet.get(1).map(String::as_str).unwrap_or(mode),w,11.,400);
                self.text_line(&secondary,Rect::new(b.x+58.,b.y+50.,w,16.),11.,400,muted);
            } else if harness {
                let line1 = format!("余额 {}", tile.wallet.first().map(String::as_str).unwrap_or("—"));
                self.text_line(&line1,Rect::new(b.x+58.,b.y+31.,w,16.),11.5,500,ink);
                if let Some(balance) = tile.wallet.get(1) {
                    self.text_line(balance,Rect::new(b.x+58.,b.y+50.,w,16.),11.,400,muted);
                }
            } else if let Some(token) = tile.fallback_tokens() {
                let exact = token.remaining_label();
                let line1 = self.elided_line(&exact, w, 11.5, 500);
                let line1 = if line1 == exact { line1 } else { token.compact_label() };
                self.text_line(&line1,Rect::new(b.x+58.,b.y+31.,w,16.),11.5,500,ink);
                let line2 = format!("总量 {}", token.total);
                let line2 = self.elided_line(&line2,w,11.,400);
                self.text_line(&line2,Rect::new(b.x+58.,b.y+50.,w,16.),11.,400,muted);
            } else if tile.is_source() && tile.hour.is_none() && tile.week.is_none() {
                for (i,line) in tile.wallet.iter().take(2).enumerate() {
                    let line=self.elided_line(line,w,11.5,500);
                    self.text_line(&line,Rect::new(b.x+58.,b.y+31.+i as f64*18.,w,16.),11.5,500,if i==0 {ink} else {muted});
                }
            } else if tile.agent() == Some(a::Agent::ZCode) && tile.hour.is_none() && tile.week.is_none() {
                self.text_line("—",Rect::new(b.x+58.,b.y+31.,w,16.),11.5,500,muted);
            } else {
                self.text_line(&format!("5 小时 {}",Self::quota_label(tile.hour)),Rect::new(b.x+58.,b.y+31.,w,16.),11.5,500,ink);
                self.text_line(&format!("本周   {}",Self::quota_label(tile.week)),Rect::new(b.x+58.,b.y+50.,w,16.),11.5,500,muted);
            }
        }
        if v.quota_pages() > 1 {
            for (id, button, label, enabled) in [
                (a::QUOTA_PREV, a::prev(r), "‹", v.quota_page() > 0),
                (a::QUOTA_NEXT, a::next(r), "›", v.quota_page()+1 < v.quota_pages()),
            ] {
                self.fill(button,button.h*0.5,if enabled && s.hover==id {selection} else {cos17::BTN_NEUTRAL_BG});
                self.text_at(label,button,15.,600,if enabled {ink} else {muted},0.5);
            }
            self.text_line(&format!("{} / {}",v.quota_page()+1,v.quota_pages()),Rect::new(108.,r.h-32.,r.w-126.,22.),11.5,500,cos17::TEXT_TIMESTAMP);
        }
    }
    fn compact_view(&mut self, s: &Scene<'_>) {
        if s.panel.is_some_and(|p|p.kind==crate::agent_island::KIND) {
            self.agent_compact(s);
            return;
        }
        if s.layout.is_taskbar() {
            self.taskbar_widget_view(s);
            return;
        }
        let mut compact = *s;
        compact.expressive_dark = true;
        let s = &compact;
        let a1_compact_panel = !s.mini
            && s.classic_capsule != Material::LightField
            && !s.dynamic_high_contrast;
        if s.panel.is_some_and(|p| p.kind == crate::resident::KIND) {
            if a1_compact_panel {
                self.a1_resident_compact(s);
            } else {
                self.resident_compact(s);
            }
            return;
        }
        if a1_compact_panel {
            if let Some(panel) = s.panel.filter(|p| (1..=4).contains(&p.kind)) {
                self.a1_panel_compact(s, panel);
                return;
            }
        }
        if let Some(panel) = s.panel.filter(|p| p.kind == 1) {
            if let Some(timer) = panel.timer.as_ref().filter(|timer| !timer.indefinite) {
                let tones = self.m3(s);
                crate::liquid_timer::paint(
                    &mut self.canvas,
                    vr(s.layout.capsule),
                    s.capsule_radius,
                    panel.progress,
                    timer.elapsed_ms as f64,
                    0xff000000 | tones.primary,
                    s.animate,
                );
            }
        }
        if s.mini {
            let tones = self.m3(s);
            let c = s.layout.capsule;
            let accent = if s.panel.is_some() {
                0xff000000 | tones.primary
            } else {
                s.progress_color
            };
            let moving = s.panel.map(|p| p.running).unwrap_or(s.playing);
            let breath = if moving && s.animate {
                0.68 + 0.32 * (s.time_ms / 2800. * std::f64::consts::TAU).sin()
            } else {
                0.8
            };
            let dot = 3.2 + breath * 1.2;
            self.fill(
                Rect::new(c.x + 11. - dot / 2., c.y + (c.h - dot) / 2., dot, dot),
                dot / 2.,
                ((255. * breath) as u32) << 24 | (accent & 0xffffff),
            );
            let label = s
                .panel
                .map(|p| format!("{}  {}", p.title, p.value))
                .unwrap_or_else(|| s.lyric.to_string());
            let mini_font = crate::compact::mini_font_size(s.font_size);
            let mini_ink = if s.mini_light_field {
                s.mini_ink
            } else {
                0xff000000 | tones.on_surface
            };
            if s.panel.is_none() {
                let text = Rect::new(c.x + 22., c.y, c.w - 44., c.h);
                let mut lyric = *s;
                lyric.material = s.mini_capsule;
                lyric.music_mix = 4.;
                self.music_lyric(s.lyric, text, mini_font, 0.5, mini_ink, &lyric, false);
            } else if s.timer_mono && s.panel.is_some_and(|p| p.kind == 1) {
                self.text_mono(
                    &label,
                    Rect::new(c.x + 22., c.y, c.w - 44., c.h),
                    mini_font,
                    500,
                    mini_ink,
                    0.5,
                );
            } else {
                self.text_at(
                    &label,
                    Rect::new(c.x + 22., c.y, c.w - 44., c.h),
                    mini_font,
                    500,
                    mini_ink,
                    0.5,
                );
            }
            return;
        }
        if let Some(p) = s.panel {
            let tones = self.m3(s);
            let c = s.layout.capsule;
            let cy = c.y + c.h / 2.;
            let accent = 0xff000000 | tones.primary;
            if p.kind == 3 {
                self.update_ring(c.x + 22., cy, 10., p.progress, s.time_ms, s.animate, accent);
            } else {
                self.icon(
                    if p.kind == 1 {
                        Icon::Focus
                    } else if p.kind == 2 {
                        Icon::Check
                    } else {
                        Icon::Import
                    },
                    Rect::new(c.x + 12., cy - 10., 20., 20.),
                    accent,
                );
            }
            if p.kind == 3 {
                self.text_at(
                    &p.title,
                    Rect::new(c.x + 42., cy - 16., c.w - 56., 19.),
                    11.,
                    600,
                    0xff000000 | tones.on_surface,
                    0.,
                );
                self.text_at(
                    &p.subtitle,
                    Rect::new(c.x + 42., cy + 4., c.w - 56., 14.),
                    9.,
                    400,
                    accent,
                    0.,
                );
            } else {
                if p.kind == 1 && s.timer_mono {
                    self.text_mono(
                        &p.value,
                        Rect::new(c.x + 40., cy - 17., c.w - 70., 19.),
                        14.,
                        600,
                        0xff000000 | tones.on_surface,
                        0.5,
                    );
                } else {
                    self.text_at(
                        &p.value,
                        Rect::new(c.x + 40., cy - 17., c.w - 70., 19.),
                        14.,
                        600,
                        0xff000000 | tones.on_surface,
                        0.5,
                    );
                }
                self.text_at(
                    &p.title,
                    Rect::new(c.x + 40., cy + 3., c.w - 70., 13.),
                    9.,
                    400,
                    accent,
                    0.5,
                );
            }
            if p.kind != 3 {
                let a = if p.running && s.animate {
                    0.7 + 0.3 * (s.time_ms / 2400. * std::f64::consts::TAU).sin()
                } else {
                    0.65
                };
                self.fill(
                    Rect::new(c.x + c.w - 18., cy - 3., 6., 6.),
                    3.,
                    ((255. * a) as u32) << 24 | (accent & 0xffffff),
                );
            }
        } else {
            let tones = self.m3(s);
            let mut music = *s;
            music.progress_color = s.progress_color;
            if s.lyric_cover_color {
                let mut accent = s.progress_color;
                for _ in 0..12 {
                    if crate::cover_color::contrast(accent, tones.container) >= 3. {
                        break;
                    }
                    accent = 0xff000000 | crate::cover_color::mix(accent, tones.on_surface, 0.15);
                }
                music.progress_color = accent;
            }
            self.compact_music(&music);
        }
    }
    fn music_surface_samples(&self, s: &Scene<'_>) -> Vec<u32> {
        let p = Self::music_surface_spec(s).paint(self.paint_palette);
        let (shape, _) =
            s.layout
                .morph_shape_with_radii(s.frame.card_reveal, s.capsule_radius, s.radius);
        let scale = (shape.w / s.layout.card.w)
            .min(shape.h / s.layout.card.h)
            .max(0.0001);
        let tx = shape.x + (shape.w - s.layout.card.w * scale) / 2.;
        let ty =
            shape.y + (shape.h - s.layout.card.h * scale) / 2. + s.frame.content_offset_y * scale;
        let g = Self::expanded_music_geometry(s);
        let image = if p.cover_alpha > 0.001 {
            self.blurred_cover
                .as_ref()
                .map(|(_, i)| i)
                .or(self.cover.as_ref())
        } else {
            None
        };
        let mut samples = Vec::new();
        for (id, r) in g.buttons {
            if ![3, 5].contains(&id) {
                continue;
            }
            for dx in [-7., 0., 7.] {
                for dy in [-7., 0., 7.] {
                    let x = tx + (r.x + r.w / 2. + dx) * scale;
                    let y = ty + (r.y + r.h / 2. + dy) * scale;
                    let t = ((y - shape.y) / shape.h.max(1.)).clamp(0., 1.);
                    let base = crate::cover_color::mix(p.top, p.bottom, t);
                    let alpha = (p.top >> 24) as f64 / 255.;
                    for under in [0x000000, 0xffffff] {
                        let mut bg = crate::cover_color::mix(under, base, alpha);
                        if let Some(image) = image {
                            let fit = (shape.w / image.width as f64)
                                .max(shape.h / image.height as f64)
                                .max(0.0001);
                            let ix = ((x
                                - (shape.x + shape.w / 2. - image.width as f64 * fit / 2.))
                                / fit)
                                .floor()
                                .clamp(0., image.width.saturating_sub(1) as f64)
                                as usize;
                            let iy = ((y
                                - (shape.y + shape.h / 2. - image.height as f64 * fit / 2.))
                                / fit)
                                .floor()
                                .clamp(0., image.height.saturating_sub(1) as f64)
                                as usize;
                            let at = (iy * image.width as usize + ix) * 4;
                            if let Some(pixel) = image.data.data().get(at..at + 4) {
                                let rgb = (pixel[0] as u32) << 16
                                    | (pixel[1] as u32) << 8
                                    | pixel[2] as u32;
                                bg = crate::cover_color::mix(
                                    bg,
                                    rgb,
                                    p.cover_alpha * pixel[3] as f64 / 255.,
                                );
                            }
                            let scrim_w = p.cover_alpha.powf(0.65) * (1. - 0.14 * p.light_field);
                            let scrim_a = ((0.14 + 0.24 * t + 0.10 * (1. - p.amount)) * scrim_w).clamp(0., 0.78);
                            let scrim = crate::cover_color::mix(
                                0x0B0F16,
                                self.paint_palette.background,
                                (0.34 * p.tint).clamp(0., 0.45),
                            );
                            bg = crate::cover_color::mix(bg, scrim, scrim_a);
                        }
                        bg = crate::cover_color::mix(bg, 0xffffff, p.frost * 15. / 255. * (1. - t));
                        samples.push(bg);
                        if alpha >= 1. {
                            break;
                        }
                    }
                }
            }
        }
        samples
    }
    fn music_control_ink(&mut self, s: &Scene<'_>) -> u32 {
        let preferred = s.component_color & 0xffffff;
        let samples = self.music_surface_samples(s);
        if let Some((old, bg, ink)) = &self.transport_ink {
            if *old == preferred && *bg == samples {
                return *ink;
            }
        }
        let ink = dotisle_domain::music_controls::tinted_on_surfaces(&samples, preferred);
        self.transport_ink = Some((preferred, samples, ink));
        ink
    }
    pub fn transport_diagnostics(&self) -> serde_json::Value {
        self.transport_ink.as_ref().map(|(preferred,samples,ink)|serde_json::json!({"preferred":format!("#{preferred:06X}"),"foreground":format!("#{ink:06X}"),"backgrounds":samples,"minimumContrast":samples.iter().map(|bg|crate::cover_color::contrast(*ink,*bg)).fold(f64::INFINITY,f64::min),"minimumStateContrast":samples.iter().flat_map(|bg|[0.,0.08,0.12].map(move|alpha|crate::cover_color::contrast(*ink,crate::cover_color::mix(*bg,*ink,alpha)))).fold(f64::INFINITY,f64::min)})).unwrap_or(serde_json::Value::Null)
    }
    fn button(&mut self, id: i32, r: Rect, s: &Scene<'_>) {
        use dotisle_render::tokens::cos17;
        use dotisle_render::transport_icons::{paint_icon, Glyph};
        let disabled = ([3, 4, 5].contains(&id) && !s.has_track)
            || (id == 2 && !s.floating)
            || (id == 9 && !s.favorite_enabled)
            || (id == 6 && !s.translation_button);
        let feedback = s.feedback.get(id as usize).copied().unwrap_or(0.);
        // 铁律 5：按钮按压缩放严格锁定 scale(0.89)
        let press = if s.pressed == id { cos17::BUTTON_PRESS_SCALE } else { 1. };
        let mix = if s.animate {
            s.play_shape.clamp(0., 1.)
        } else if s.playing {
            1.
        } else {
            0.
        };
        let base_ink = if disabled { 0x4DFFFFFF } else { cos17::TEXT_PRIMARY };
        use dotisle_render::transport::{background, Colors, TransportTheme};
        let theme = s.transport_theme;
        let accent = 0xff000000 | s.component_color;
        let themed = !disabled && theme != TransportTheme::Layered;
        let colors = if themed && matches!(id, 3..=5) {
            let tones = self.m3(s);
            let control = 0xff000000 | self.music_control_ink(s);
            Some(Colors {
                accent: if matches!(theme, TransportTheme::Sand | TransportTheme::Mist | TransportTheme::Whitespace | TransportTheme::Halo) { control } else { accent },
                on_accent: if crate::cover_color::contrast(accent, 0x17201d) > crate::cover_color::contrast(accent, 0xffffff) { 0xff17201d } else { 0xffffffff },
                control,
                tonal: 0xff000000 | tones.secondary_container,
                ink_fill: 0xff000000 | tones.on_surface,
            })
        } else { None };
        if id == 4 {
            let disk_sz = r.w.min(r.h) * press;
            let disk = Rect::new(
                r.x + (r.w - disk_sz) * 0.5,
                r.y + (r.h - disk_sz) * 0.5,
                disk_sz,
                disk_sz,
            );
            let fill_col = if disabled {
                0x14FFFFFF
            } else if s.pressed == id {
                cos17::BTN_NEUTRAL_PRESSED
            } else if s.hover == id {
                cos17::BTN_NEUTRAL_HOVER
            } else {
                cos17::BTN_NEUTRAL_BG
            };
            if !disabled && matches!(theme, TransportTheme::Layered | TransportTheme::Reef | TransportTheme::Halo) {
                let strength = if s.hover == id { 0x70 } else if s.playing { 0x54 } else { 0x30 };
                self.canvas.draw_blurred_rounded_rect(Affine::IDENTITY, vr(disk),
                    color((strength << 24) | (accent & 0xffffff)), disk.h * 0.5, 9.);
            }
            let ink = if let Some(colors) = colors {
                background(&mut self.canvas, id, vr(disk), theme, colors, mix)
            } else {
                self.fill(disk, disk.h * 0.5, fill_col);
                base_ink
            };
            let size = (disk_sz * 0.55).min(22. * press);
            let icon = Rect::new(r.x + (r.w - size) / 2., r.y + (r.h - size) / 2., size, size);
            if mix < 0.999 {
                self.clip(icon, 0., (1. - mix) as f32);
                paint_icon(
                    &mut self.canvas,
                    Glyph::Play,
                    theme,
                    vr(icon),
                    ink,
                );
                self.canvas.pop_layer();
            }
            if mix > 0.001 {
                self.clip(icon, 0., mix as f32);
                paint_icon(
                    &mut self.canvas,
                    Glyph::Pause,
                    theme,
                    vr(icon),
                    ink,
                );
                self.canvas.pop_layer();
            }
            return;
        }

        // 其余侧键（喜欢/上一首/下一首/音频输出等）：常态无框，悬停/按压浮现克制中性薄雾，绝无蓝青光晕
        let base_ink = colors.map_or(base_ink, |colors| background(&mut self.canvas, id, vr(r), theme, colors, mix));
        if !disabled && (s.hover == id || s.pressed == id || feedback > 0.005) {
            let bg_col = if s.pressed == id {
                0x29FFFFFF
            } else if s.hover == id {
                0x1AFFFFFF
            } else {
                (((feedback as f64 * 1.1).clamp(0., 0.14) * 255.) as u32) << 24 | 0xFFFFFF
            };
            self.fill(r, r.h * 0.5, bg_col);
        }

        let size = (if matches!(id, 3 | 5 | 9 | 16) { 21.5 } else { 18.0 }) * press;
        let icon = Rect::new(r.x + (r.w - size) / 2., r.y + (r.h - size) / 2., size, size);
        // 柔和底影防融底（模拟 drop-shadow(0 1px 4px rgba(0,0,0,0.32))）
        if !disabled {
            self.canvas.draw_blurred_rounded_rect(
                Affine::translate((0., 1.)),
                vr(icon),
                color(0x30000000),
                size * 0.35,
                2.5,
            );
        }
        if id == 16 {
            self.speaker_filled(icon, base_ink, s.volume_level, s.volume_muted);
            return;
        }
        if id == 9 {
            let heart_col = if s.favorite_enabled {
                cos17::LIKE_ACTIVE_RED
            } else {
                base_ink
            };
            if themed {
                paint_icon(&mut self.canvas, Glyph::Heart, theme, vr(icon), heart_col);
            } else {
                self.heart_filled(icon, heart_col);
            }
            return;
        }
        let glyph = match id {
            3 => Glyph::Prev,
            5 => Glyph::Next,
            7 => Glyph::Settings,
            6 => Glyph::Translate,
            _ => return,
        };
        if id == 6 && disabled {
            return;
        }
        paint_icon(&mut self.canvas, glyph, theme, vr(icon), base_ink);
    }
    fn obsidian_layout(s: &Scene<'_>) -> bool {
        s.custom_geometry.is_none() && s.music_mix.abs() < 0.35
    }

    fn music_console(s: &Scene<'_>) -> bool {
        s.custom_geometry.is_none() && lyric_core::music_layout::shows_music_console(s.music_mix)
    }

    fn music_console_header(&mut self, s: &Scene<'_>, w: f64) {
        let source = match s.music_source {
            "Netease" => "网易云音乐",
            "QQMusic" => "QQ 音乐",
            "" => "音乐",
            label => label,
        };
        let source_pill = Rect::new(17., 14., 100., 22.);
        self.fill(source_pill, 11., 0x20ffffff);
        self.a1_music_note(Rect::new(27., 19., 12., 12.), 0xffdedee2);
        self.text_line_fade(source, Rect::new(44., 16., 65., 18.), 11., 400, 0xffdedee2, 0.);
        if let Some(device) = s.audio_device.filter(|name| !name.trim().is_empty()) {
            let device = clean_audio_device_name(device);
            let width = (w - 255.).min(self.text.measure_weighted(device, 11., 400) + 36.);
            self.fill(Rect::new(124., 14., width, 22.), 11., 0x20ffffff);
            self.headphones(Rect::new(134., 19., 12., 12.), 0xffdedee2);
            self.text_line_fade(device, Rect::new(152., 16., width - 34., 18.), 11., 400, 0xffdedee2, 0.);
        }
        let tabs = lyric_core::music_layout::music_console_tabs(w);
        self.fill(Rect::new(tabs[0].x, tabs[0].y, tabs[0].w * 2., tabs[0].h), 12., 0x26ffffff);
        for (i, (tab, label)) in tabs.into_iter().zip(["控台", "歌词"]).enumerate() {
            let selected = (i == 1) == s.music_console_lyrics;
            if selected {
                self.fill(Rect::new(tab.x + 2., tab.y + 2., tab.w - 4., tab.h - 4.), 10., 0xfffafafa);
            }
            self.text_at(label, tab, 11., if selected { 600 } else { 400 }, if selected { 0xff131419 } else { 0xffaaaab1 }, 0.5);
        }
    }

    fn obsidian_music(s: &Scene<'_>) -> bool {
        s.custom_geometry.is_none()
            && s.music_mix <= 2.35
            && s.material != Material::LightField
            && !s.dynamic_high_contrast
    }

    fn a1_state_accent(&mut self, s: &Scene<'_>) -> u32 {
        if s.panel.is_some() {
            0xff000000 | self.m3(s).primary
        } else {
            let rgb = s.progress_color & 0xffffff;
            if rgb == 0xffffff || rgb == 0xddf6ff {
                0xfff2a85c
            } else {
                0xff000000 | rgb
            }
        }
    }
    /// ColorOS 17 深色烟熏水晶外壳（共享给收起胶囊、卫星与全部展开卡片）。
    /// 严禁人工蓝紫底色染色：使用纯黑到深炭灰四段垂直遮罩，并叠加随指 150px 弥散光、
    /// 420ms 纯白单圈薄涟漪与 OLED 1px 中性细玻璃边。
    fn a1_shell(
        &mut self,
        shape: Rect,
        radius: f64,
        path: Option<&BezPath>,
        alpha: f32,
        _state_accent: u32,
        ctx: LightFieldCtx,
    ) {
        use dotisle_render::tokens::cos17;
        let argb = |a: f64, rgb: u32| -> Color {
            color((((a.clamp(0., 1.) * 255.).round() as u32) << 24) | (rgb & 0xffffff))
        };
        if let Some(path) = path {
            self.canvas.push_layer(Mix::Normal, alpha, Affine::IDENTITY, path);
        } else {
            self.clip(shape, radius, alpha);
        }
        let rr = RoundedRect::from_rect(vr(shape), radius);
        let fill_brush = |canvas: &mut VScene, grad: &Gradient| {
            if let Some(path) = path {
                canvas.fill(Fill::NonZero, Affine::IDENTITY, grad, None, path);
            } else {
                canvas.fill(Fill::NonZero, Affine::IDENTITY, grad, None, &rr);
            }
        };
        // Z1: 四段垂直中性烟熏水晶渐变（0% 0.96 -> 30% 0.82 -> 60% 0.52 -> 100% 深炭灰微透）
        // 在无系统级实时背景采样路径下保持中性深炭灰高对比（纯白窗对比度 >= 7:1），严禁蓝紫染色。
        let bot_rgb = if ctx.oled_rim { 0x2A2A2E } else { 0x101012 };
        let body = Gradient::new_linear((shape.x, shape.y), (shape.x, shape.y + shape.h)).with_stops([
            (0.00, color(cos17::GLASS_STOP_0)),
            (0.30, color(0xEE040406)),
            (0.60, color(0xDC0C0C0E)),
            (1.00, argb(if ctx.oled_rim { 0.80 } else { 0.86 }, bot_rgb)),
        ]);
        fill_brush(&mut self.canvas, &body);

        // Z2: 随指弥散光层（150px 径向纯白 9%）
        if let Some((cx, cy)) = ctx.cursor_pos {
            if shape.contains(cx, cy) {
                let glow = Gradient::new_radial((cx, cy), 150.0).with_stops([
                    (0.00, argb(0.09, 0xFFFFFF)),
                    (0.50, argb(0.035, 0xFFFFFF)),
                    (1.00, color(0x00FFFFFF)),
                ]);
                fill_brush(&mut self.canvas, &glow);
            }
        }

        self.canvas.pop_layer();

        // Z6: 光学边框层（OLED 1px rgba(255,255,255,0.14) + 指针 120px 近场柔亮边）
        let edge = Rect::new(shape.x + 0.5, shape.y + 0.5, (shape.w - 1.).max(1.), (shape.h - 1.).max(1.));
        if ctx.oled_rim {
            if let Some(path) = path {
                self.canvas.stroke(&Stroke::new(1.0), Affine::IDENTITY, color(cos17::OLED_INNER_RIM), None, path);
            } else {
                self.outline(edge, (radius - 0.5).max(0.), cos17::OLED_INNER_RIM, 1.0);
            }
        }
        if let Some((cx, cy)) = ctx.cursor_pos {
            if shape.contains(cx, cy) {
                let near_rim = Gradient::new_radial((cx, cy), 120.0).with_stops([
                    (0.00, argb(0.36, 0xFFFFFF)),
                    (0.55, argb(0.12, 0xFFFFFF)),
                    (1.00, color(0x00FFFFFF)),
                ]);
                if let Some(path) = path {
                    self.canvas.stroke(&Stroke::new(1.0), Affine::IDENTITY, &near_rim, None, path);
                } else {
                    self.canvas.stroke(
                        &Stroke::new(1.0),
                        Affine::IDENTITY,
                        &near_rim,
                        None,
                        &RoundedRect::from_rect(vr(edge), (radius - 0.5).max(0.)),
                    );
                }
            }
        }
    }

    fn obsidian_lyric_wave(&mut self, g: &lyric_core::music_layout::MusicGeometry, s: &Scene<'_>) {
        let wave_rgb = s.progress_color & 0xffffff;
        let meter_color = if Self::obsidian_music(s) {
            if wave_rgb != 0xffffff && wave_rgb != 0xddf6ff {
                0xff000000 | crate::cover_color::mix(wave_rgb, 0xFFE0A8, 0.45)
            } else {
                dotisle_render::tokens::ThemeTokens::DARK.sem_music
            }
        } else {
            s.progress_color
        };
        if s.has_track {
            self.paint_wave_bars(
                g.status_dot.x,
                g.status_dot.y + g.status_dot.h * 0.5,
                meter_color,
                2.1,
                3.5,
                [6., 11., 16., 11., 6.],
                s,
            );
        }
    }

    fn expanded_music_geometry(s: &Scene<'_>) -> lyric_core::music_layout::MusicGeometry {
        s.custom_geometry.unwrap_or_else(|| {
            lyric_core::music_layout::expanded_music_geometry(
                s.layout.card.w,
                s.music_layout,
                s.music_mix,
                s.layout_scale,
                s.font_size,
                s.music_console_lyrics,
            )
        })
    }

    /// ColorOS 17 Tier L 音乐播放与实时歌词展开卡（404 × 168px，r = 30px，padding: 16 18 14 18）：
    /// - Band 1 顶部信息带 (50px)：50×50 封面 (r=12) + 实时歌词 (17.5px/600/#FFF) + 歌名歌手 (13.5px/56% 白) + 30×30 音源红标 (#E60026)
    /// - Band 2 中部追光进度带 (28px)：当前时间 + 纯白光学追光条 + 总时长 (11.5px/58% 白/tnum)
    /// - Band 3 底部媒体控制带 (52px)：喜欢 — 上一首 — 52×52 中性磨砂播放/暂停 — 下一首 — 音频输出
    fn music_expanded(&mut self, s: &Scene<'_>) {
        use dotisle_render::tokens::cos17;
        let w = s.layout.card.w;
        let console = Self::music_console(s);
        let g = Self::expanded_music_geometry(s);
        let immersion = lyric_core::music_layout::immersion_amount(
            s.music_layout,
            s.music_mix,
            s.custom_geometry.is_some(),
        );

        if s.animate && s.has_track && (0.0..RIPPLE_MS).contains(&s.track_age_ms) {
            let cover = if immersion < 0.999 { g.cover } else { Rect::default() };
            for (delay, strength) in [(0., 1.), (RIPPLE_DELAY_MS, 0.36)] {
                let Some((origin, radius, opacity)) = cover_wave(w, s.layout.card.h, cover, s.track_age_ms - delay) else { continue };
                let spread = (radius * 0.72).min(96.);
                let outer = radius + spread * 0.6;
                let stop = |offset: f64, alpha: f64| {
                    let intensity = (255. * alpha * strength * opacity).round() as u32;
                    (((radius + spread * offset) / outer) as f32, color(intensity << 24 | 0xffffff))
                };
                let glow = Gradient::new_radial(origin, outer as f32).with_stops([
                    stop(-1.25, 0.), stop(-0.85, 0.025), stop(-0.45, 0.095),
                    stop(-0.15, 0.175), stop(0., 0.19), stop(0.18, 0.13),
                    stop(0.4, 0.032), stop(0.6, 0.),
                ]);
                self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &glow, None, &Circle::new(origin, outer));
            }
        }

        // Band 1 · 左槽：50×50px 专辑封面（r = 12px）
        if g.cover.w > 0. && immersion < 0.999 {
            if s.animate && !s.dynamic_high_contrast && self.cover.is_some() {
                paint_cover_bloom(&mut self.canvas, g.cover, s.cover_age_ms, 1. - immersion);
            }
            let cr = crate::layout::cover_corner_radius(s.radius, g.cover.w, g.cover.h);
            self.canvas.draw_blurred_rounded_rect(
                Affine::translate((0., 3.)),
                vr(g.cover),
                color(0x38000000),
                cr,
                6.,
            );
            self.clip(g.cover, 0., (1. - immersion) as f32);
            self.flipping_cover(g.cover, cr, s);
            self.canvas.pop_layer();
        }

        // Band 1 · 中槽：第 1 行实时歌词（17.5px / 600 / #FFFFFF），第 2 行歌名 - 歌手（13.5px / 56% 白）
        let primary_line = if s.has_lyric && !s.lyric.trim().is_empty() {
            s.lyric
        } else if !s.title.trim().is_empty() {
            s.title
        } else {
            "等待播放"
        };
        self.music_lyric(primary_line, g.lyric, 17.5, g.align, cos17::TEXT_PRIMARY, s, false);

        let meta_line = if s.card_translation.mix > 0.05 && !s.secondary.trim().is_empty() && s.has_lyric {
            s.secondary.to_owned()
        } else if !s.title.trim().is_empty() && !s.artist.trim().is_empty() {
            format!("{} - {}", s.title.trim(), s.artist.trim())
        } else if !s.title.trim().is_empty() {
            s.title.trim().to_owned()
        } else {
            s.artist.trim().to_owned()
        };
        if !meta_line.is_empty() && g.title.w > 0. {
            self.text_line_fade(&meta_line, g.title, 13.5, 400, cos17::TEXT_SECONDARY, g.align);
        }

        // Band 1 · 右槽：Console 模式下紧凑切换胶囊；标准模式下 30×30px 音源角标（r = 8px, #E60026）
        if console {
            let tabs = lyric_core::music_layout::music_console_tabs(w);
            self.fill(
                Rect::new(tabs[0].x, tabs[0].y, tabs[0].w * 2., tabs[0].h),
                12.,
                cos17::TAG_PILL_BG,
            );
            for (i, (tab, label)) in tabs.into_iter().zip(["控台", "歌词"]).enumerate() {
                let selected = (i == 1) == s.music_console_lyrics;
                if selected {
                    self.fill(
                        Rect::new(tab.x + 2., tab.y + 2., tab.w - 4., tab.h - 4.),
                        10.,
                        cos17::BTN_NEUTRAL_HOVER,
                    );
                }
                self.text_at(
                    label,
                    tab,
                    11.,
                    if selected { 600 } else { 400 },
                    if selected { cos17::TEXT_PRIMARY } else { cos17::TEXT_SECONDARY },
                    0.5,
                );
            }
        } else if g.status_dot.w >= 24. {
            let badge = g.status_dot;
            // 有当前播放器的应用图标时直接显示它；取不到才回退到红底音符角标。
            if s.has_track && s.music_source_icon.is_some() {
                if let Some(icon) = s.music_source_icon {
                    self.image(icon, badge, 8., 1.);
                }
            } else {
                let badge_bg = if s.has_track { cos17::MUSIC_BADGE_RED } else { cos17::BTN_NEUTRAL_BG };
                self.fill(badge, 8., badge_bg);
                self.a1_music_note(
                    Rect::new(badge.x + 7., badge.y + 7., badge.w - 14., badge.h - 14.),
                    cos17::TEXT_PRIMARY,
                );
            }
        }

        if s.controls_opacity <= 0.001 {
            return;
        }
        self.clip(
            Rect::new(0., 0., w, g.height),
            0.,
            s.controls_opacity as f32,
        );

// Band 2 · 中部追光进度带（专辑色追光条 + 等宽时间戳）
        let component = if s.lyric_cover_color && s.progress_thumb == dotisle_render::progress::ThumbStyle::None
            && matches!(s.progress_bar, dotisle_render::progress::BarStyle::Normal | dotisle_render::progress::BarStyle::Thin) {
            crate::cover_color::mix(0xFFF9EF, s.progress_color & 0xffffff, 0.16)
        } else { s.component_color };
        let look = playback_look(component);
        let wave = if s.animate { s.play_shape.clamp(0., 1.) } else { 0. };
        let phase = if s.animate { s.time_ms / 1000. } else { 0. };
        let spin = if s.progress_thumb_spin && s.animate { s.time_ms / 1000. * 0.25 } else { 0. };
        let thumb = if s.pressed == 10 { 16. } else { 14. };
        let progress_active = s.hover == 10 || s.pressed == 10;
        if g.track.w > 0. {
            paint_playback_progress(
                &mut self.canvas,
                g.track,
                s.progress,
                phase,
                thumb,
                wave,
                spin,
                look,
                s.progress_bar,
                s.progress_thumb,
                s.progress_glow && !s.seek_offer,
                true,
                progress_active,
                s.pressed == 10,
            );
            self.text_line(&time(s.elapsed), g.elapsed, 11.5, 400, cos17::TEXT_TIMESTAMP);
            self.text_at(
                &if s.duration > 0. { time(s.duration) } else { "--:--".into() },
                g.total,
                11.5,
                400,
                cos17::TEXT_TIMESTAMP,
                1.,
            );
            if s.seek_offer && g.progress_hit.w > 0. {
                let r = g.seek_chip;
                if s.seek_confirm {
                    let (cancel, confirm) = lyric_core::music_layout::seek_confirm_pair(r);
                    self.fill(cancel, cancel.h / 2., cos17::BTN_NEUTRAL_BG);
                    self.text_at("取消", cancel, 12., 600, cos17::TEXT_PRIMARY, 0.5);
                    self.fill(confirm, confirm.h / 2., cos17::OPPO_BLUE);
                    self.text_at("查看说明", confirm, 12., 600, cos17::TEXT_PRIMARY, 0.5);
                } else {
                    self.fill(r, r.h / 2., cos17::BTN_NEUTRAL_BG);
                    self.text_at("连接说明", r, 12., 600, cos17::TEXT_PRIMARY, 0.5);
                }
            }
        }

        for (id, r) in g.buttons {
            if r.w <= 0. || id == 2 && s.a1_music {
                continue;
            }
            if id == 6 {
                if !s.translation_button {
                    continue;
                }
                let hot = s.hover == id || s.pressed == id;
                let tag = Rect::new(r.x + (r.w - 20.) * 0.5, r.y + (r.h - 18.) * 0.5, 20., 18.);
                self.fill(tag, 5., if hot { cos17::BTN_NEUTRAL_HOVER } else { cos17::TAG_PILL_BG });
                self.text_at(
                    "词",
                    tag,
                    10.5,
                    500,
                    if s.translation_enabled { cos17::TEXT_PRIMARY } else { cos17::TEXT_SECONDARY },
                    0.5,
                );
                continue;
            }
            self.button(id, r, s);
        }

        if crate::volume::popup_visible(s.hover, s.pressed) && g.volume_rail.w > 0. {
            let panel = g.volume_hit;
            self.fill(panel, 17., 0xfa1e1e22);
            self.outline(panel, 17., 0x38ffffff, 1.);
            if let Some(level) = s.volume_level {
                let rail = g.volume_rail;
                let fraction = if s.volume_muted { 0. } else { level as f64 / 100. };
                let label = if s.volume_muted { "静音".into() } else { format!("{level}%") };
                self.text_at(&label, Rect::new(panel.x + 5., panel.y + 7., 38., 20.), 11., 600, cos17::TEXT_PRIMARY, 0.5);
                self.fill(rail, 2., 0x40ffffff);
                let filled = rail.w * fraction;
                if filled > 0. {
                    self.fill(Rect::new(rail.x, rail.y, filled, rail.h), 2., look.fg);
                }
                let radius = if s.pressed == crate::volume::RAIL { 6. } else { 5. };
                self.fill(Rect::new(rail.x + filled - radius, rail.y + 2. - radius, radius * 2., radius * 2.), radius, 0xffffffff);
            } else {
                self.text_at("暂无可用的音频设备", Rect::new(panel.x, panel.y + 7., panel.w, 20.), 11., 500, cos17::TEXT_PRIMARY, 0.5);
            }
        } else if s.translation_tooltip && s.hover == 6 && s.translation_button {
            if let Some((_, r)) = g.buttons.iter().find(|(id, _)| *id == 6) {
                let label: String = if s.translation_enabled {
                    "隐藏翻译 · 已开启".into()
                } else {
                    "显示翻译 · 已关闭".into()
                };
                let tw = 128.;
                let x = (r.x + r.w / 2. - tw / 2.).clamp(12., w - tw - 12.);
                let tip = Rect::new(x, r.y - 34., tw, 28.);
                self.fill(tip, 10., 0xE6141416);
                self.outline(tip, 10., cos17::OLED_INNER_RIM, 1.0);
                self.text_at(&label, Rect::new(tip.x, tip.y + 4., tip.w, 20.), 11., 500, cos17::TEXT_PRIMARY, 0.5);
            }
        }
        self.canvas.pop_layer();
    }
    #[allow(dead_code)]
    fn a1_transport_triangle(&mut self, r: Rect, prev: bool, ink: u32) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5;
        let total_w = 14.;
        let h = 9.;
        let gap = 1.6;
        let tw = (total_w - gap) * 0.5;
        for i in 0..2 {
            let start = cx - total_w * 0.5 + i as f64 * (tw + gap);
            let mut p = BezPath::new();
            let top = -h * 0.5;
            let bottom = h * 0.5;
            let shoulder = 0.8;
            p.move_to((0., top + shoulder));
            p.curve_to((tw * 0.55, top + 0.1), (tw - 0.8, -0.8), (tw, 0.));
            p.curve_to((tw - 0.8, 0.8), (tw * 0.55, bottom - 0.1), (0., bottom - shoulder));
            p.close_path();
            let transform = if prev {
                Affine::translate((start + tw, cy)) * Affine::scale_non_uniform(-1., 1.)
            } else {
                Affine::translate((start, cy))
            };
            self.canvas.fill(Fill::NonZero, transform, color(ink), None, &p);
        }
    }

    fn speaker_filled(&mut self, r: Rect, ink: u32, level: Option<u8>, muted: bool) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5;
        let unit = r.w / 24.;
        let mut body = BezPath::new();
        body.move_to((cx - 9. * unit, cy - 3.5 * unit));
        body.line_to((cx - 4. * unit, cy - 3.5 * unit));
        body.line_to((cx + 2. * unit, cy - 8. * unit));
        body.line_to((cx + 2. * unit, cy + 8. * unit));
        body.line_to((cx - 4. * unit, cy + 3.5 * unit));
        body.line_to((cx - 9. * unit, cy + 3.5 * unit));
        body.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(ink), None, &body);
        if muted || level == Some(0) {
            let mut slash = BezPath::new();
            slash.move_to((cx - 2. * unit, cy - 6. * unit));
            slash.line_to((cx + 10. * unit, cy + 6. * unit));
            self.canvas.stroke(&Stroke::new(1.35 * unit), Affine::IDENTITY, color(ink), None, &slash);
            return;
        }
        // A filled body with one arc at low/normal level and a second arc once
        // the real endpoint is loud enough; the glyph never invents a level.
        let mut wave = BezPath::new();
        wave.move_to((cx + 5. * unit, cy - 4. * unit));
        wave.curve_to(
            (cx + 10. * unit, cy - 1. * unit),
            (cx + 10. * unit, cy + 1. * unit),
            (cx + 5. * unit, cy + 4. * unit),
        );
        self.canvas.stroke(&Stroke::new(1.3 * unit), Affine::IDENTITY, color(ink), None, &wave);
        if level.is_some_and(|v| v >= 45) {
            let mut outer = BezPath::new();
            outer.move_to((cx + 7. * unit, cy - 6.5 * unit));
            outer.curve_to(
                (cx + 14. * unit, cy - 2. * unit),
                (cx + 14. * unit, cy + 2. * unit),
                (cx + 7. * unit, cy + 6.5 * unit),
            );
            self.canvas.stroke(&Stroke::new(1.15 * unit), Affine::IDENTITY, color(ink), None, &outer);
        }
    }

    fn a1_music_note(&mut self, r: Rect, ink: u32) {
        // 精致斜梁双连八分音符：自然椭圆符头 + 圆角细音柱 + 倾斜横梁，小尺寸下依旧通透锐利。
        let u = r.w.min(r.h) / 14.;
        let ox = r.x + (r.w - 14. * u) * 0.5;
        let oy = r.y + (r.h - 14. * u) * 0.5;
        let head = |cx: f64, cy: f64| {
            let rx = 2.15 * u;
            let ry = 1.65 * u;
            Affine::translate((ox + cx * u, oy + cy * u))
                * Affine::rotate(-0.32)
                * Affine::scale_non_uniform(rx, ry)
        };
        let unit_circle = Circle::new((0., 0.), 1.0);
        self.canvas.fill(Fill::NonZero, head(3.5, 11.1), color(ink), None, &unit_circle);
        self.canvas.fill(Fill::NonZero, head(10.6, 9.7), color(ink), None, &unit_circle);

        let mut stems = BezPath::new();
        stems.move_to((ox + 5.0 * u, oy + 10.6 * u));
        stems.line_to((ox + 5.0 * u, oy + 3.4 * u));
        stems.line_to((ox + 12.1 * u, oy + 2.0 * u));
        stems.line_to((ox + 12.1 * u, oy + 9.2 * u));
        self.canvas.stroke(
            &Stroke::new((1.3 * u).max(1.0)).with_caps(Cap::Round).with_join(Join::Round),
            Affine::IDENTITY,
            color(ink),
            None,
            &stems,
        );
        let mut beam = BezPath::new();
        beam.move_to((ox + 4.4 * u, oy + 3.2 * u));
        beam.line_to((ox + 12.7 * u, oy + 1.6 * u));
        beam.line_to((ox + 12.7 * u, oy + 3.7 * u));
        beam.line_to((ox + 4.4 * u, oy + 5.3 * u));
        beam.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(ink), None, &beam);
    }

    fn headphones(&mut self, r: Rect, ink: u32) {
        // 居中对称现代头戴耳机图标：圆弧头梁 + 双侧圆润胶囊耳罩。
        let side = r.w.min(r.h);
        let ox = r.x + (r.w - side) * 0.5;
        let oy = r.y + (r.h - side) * 0.5;
        let cx = ox + side * 0.5;
        let cy = oy + side * 0.56;
        let radius = side * 0.39;
        let mut band = BezPath::new();
        for step in 0..=18 {
            let a = std::f64::consts::PI * (1.0 - step as f64 / 18.0);
            let px = cx + a.cos() * radius;
            let py = cy - a.sin() * radius;
            if step == 0 {
                band.move_to((px, py + side * 0.08));
                band.line_to((px, py));
            } else {
                band.line_to((px, py));
            }
        }
        band.line_to((cx + radius, cy + side * 0.08));
        self.canvas.stroke(
            &Stroke::new((side * 0.135).max(1.3)).with_caps(Cap::Round).with_join(Join::Round),
            Affine::IDENTITY,
            color(ink),
            None,
            &band,
        );
        let cup_w = (side * 0.23).max(2.3);
        let cup_h = (side * 0.38).max(4.0);
        let cup_y = cy - side * 0.03;
        self.fill(Rect::new(cx - radius - cup_w * 0.32, cup_y, cup_w, cup_h), cup_w * 0.5, ink);
        self.fill(Rect::new(cx + radius - cup_w * 0.68, cup_y, cup_w, cup_h), cup_w * 0.5, ink);
    }

    fn heart_filled(&mut self, r: Rect, ink: u32) {
        let cx = r.x + r.w * 0.5;
        let cy = r.y + r.h * 0.5;
        let mut p = BezPath::new();
        p.move_to((cx, cy + 7.5));
        p.curve_to((cx - 10., cy - 1.), (cx - 7., cy - 8.), (cx, cy - 3.));
        p.curve_to((cx + 7., cy - 8.), (cx + 10., cy - 1.), (cx, cy + 7.5));
        p.close_path();
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(ink), None, &p);
    }

    /// 歌词翻译气泡图标：一体化平滑闭合对话气泡 + 居中圆端双横线，消除折角毛刺并居中对齐。
    fn lyric_bubble_icon(&mut self, r: Rect, ink: u32) {
        let side = r.w.min(r.h);
        let x0 = r.x + (r.w - side) * 0.5 + 1.8;
        let x1 = r.x + (r.w + side) * 0.5 - 1.8;
        let y0 = r.y + (r.h - side) * 0.5 + 2.3;
        let y1 = r.y + (r.h + side) * 0.5 - 3.6;
        let cr = 3.6;
        let mut p = BezPath::new();
        p.move_to((x0 + cr, y0));
        p.line_to((x1 - cr, y0));
        p.quad_to((x1, y0), (x1, y0 + cr));
        p.line_to((x1, y1 - cr));
        p.quad_to((x1, y1), (x1 - cr, y1));
        p.line_to((x0 + 6.4, y1));
        p.line_to((x0 + 2.8, y1 + 2.6));
        p.line_to((x0 + 3.2, y1));
        p.quad_to((x0, y1), (x0, y1 - cr));
        p.line_to((x0, y0 + cr));
        p.quad_to((x0, y0), (x0 + cr, y0));
        p.close_path();
        self.canvas.stroke(
            &Stroke::new(1.45).with_caps(Cap::Round).with_join(Join::Round),
            Affine::IDENTITY,
            color(ink),
            None,
            &p,
        );
        let bw = x1 - x0;
        let bh = y1 - y0;
        for (dy, frac) in [(0.36, 0.56), (0.65, 0.38)] {
            let ly = y0 + bh * dy;
            let mut dash = BezPath::new();
            dash.move_to((x0 + 3.1, ly));
            dash.line_to((x0 + 3.1 + bw * frac, ly));
            self.canvas.stroke(
                &Stroke::new(1.35).with_caps(Cap::Round),
                Affine::IDENTITY,
                color(ink),
                None,
                &dash,
            );
        }
    }

    fn tool_button(&mut self, id: i32, r: Rect, label: &str, s: &Scene<'_>) {
        self.m3_button(id, r, label, s, id == 30)
    }
    fn resident_expanded(&mut self, s: &Scene<'_>) {
        let v = s.resident;
        let w = s.layout.card.w;
        let tones = self.m3(s);
        let ink = 0xff000000 | tones.on_surface;
        let muted = 0xff000000 | tones.on_surface_variant;
        self.text_at(&v.clock, Rect::new(20., 13., w - 88., 34.), 24., 600, ink, 0.);
        self.activity_close_button(s, crate::resident::COLLAPSE, crate::layout::activity_close(w));
        for (i, (label, value)) in [("CPU", &v.cpu), ("内存", &v.memory)].into_iter().enumerate() {
            let width = (w - 50.) / 2.;
            let x = 20. + i as f64 * (width + 10.);
            self.fill(Rect::new(x, 53., width, 35.), 12., 0x16777777);
            self.text_at(label, Rect::new(x + 12., 53., width - 24., 35.), 12., 500, muted, 0.);
            self.text_at(value, Rect::new(x + 12., 53., width - 24., 35.), 13., 600, ink, 1.);
        }
        for (id, rect, label) in crate::resident::buttons(w) {
            self.m3_button(id, rect, label, s, id == crate::resident::FOCUS);
        }
        if !v.devices.is_empty() {
            self.fill(Rect::new(20., 146., w - 40., 1.), 0.5, 0x22777777);
            self.text_at("已连接设备", Rect::new(20., 152., w - 40., 23.), 11., 500, muted, 0.);
            for (i, row) in v.devices.iter().enumerate() {
                let y = 174. + i as f64 * 23.;
                let name = self.elided_line(&row.name, w - 100., 12., 500);
                self.text_at(&name, Rect::new(20., y, w - 100., 23.), 12., 500, ink, 0.);
                self.text_at(&row.battery, Rect::new(w - 70., y, 50., 23.), 12., 500, muted, 1.);
            }
            if v.more_devices > 0 {
                self.text_at(&format!("另有 {} 台已连接设备", v.more_devices),
                    Rect::new(20., 175. + v.devices.len() as f64 * 23., w - 40., 22.), 11., 400, muted, 0.);
            }
        }
    }
    fn tool_expanded(&mut self, s: &Scene<'_>, p: &crate::activities::Panel) {
        if p.kind == crate::gesture_practice::KIND {
            let w = s.layout.card.w;
            let c = self.m3(s);
            self.text_at(&p.title, Rect::new(20., 22., w - 40., 32.), 22., 600, 0xff000000 | c.on_surface, 0.);
            self.text_at("请按控制中心提示操作", Rect::new(20., 68., w - 40., 24.), 13., 400, 0xff000000 | c.on_surface_variant, 0.);
            if s.practice_move { self.m3_button(2, crate::gesture_practice::move_button(s.layout.card.h), "拖动移动", s, true); }
            return;
        }
        // 所有非高对比模式展开工具卡统一采用 ColorOS 17 烟熏水晶布局。
        let a1_panel = !s.dynamic_high_contrast;
        if a1_panel {
            match p.kind {
                1 => { self.a1_timer_expanded(s, p); return; }
                2 => { self.a1_todo_expanded(s, p); return; }
                3 => { self.a1_update_expanded(s, p); return; }
                4 => { self.a1_plugin_expanded(s, p); return; }
                crate::resident::KIND => { self.a1_resident_expanded(s); return; }
                _ => {}
            }
        }
        if p.kind == crate::resident::KIND {
            self.resident_expanded(s);
            return;
        }
        if p.kind==4 {
            let c=self.m3(s);let w=s.layout.card.w;let ink=0xff000000|c.on_surface;let muted=0xff000000|c.on_surface_variant;let accent=0xff000000|c.primary;
            self.activity_close_button(s,crate::layout::ACTIVITY_CLOSE,crate::layout::activity_close(w));
            self.text_at(&p.title,Rect::new(20.,18.,w-80.,22.),14.,600,ink,0.);let mut y=52.;
            for b in &p.blocks {let height=match b.kind.as_str(){"metric"=>56.,"progress"=>40.,"divider"=>12.,_=>28.};
                if b.kind=="divider"{self.fill(Rect::new(20.,y+5.,w-40.,1.),0.5,0x22777777);}
                else if b.kind=="progress"{self.text_at(&b.label,Rect::new(20.,y,w-40.,18.),11.,400,muted,0.);self.fill(Rect::new(20.,y+25.,w-40.,4.),2.,0x22777777);if b.value>0.{self.fill(Rect::new(20.,y+25.,(w-40.)*b.value,4.),2.,accent);}}
                else {self.text_at(&b.text,Rect::new(20.,y,w-40.,if b.kind=="metric"{32.}else{22.}),if b.kind=="metric"{26.}else{13.},500,ink,0.);if b.kind=="metric"{self.text_at(&b.label,Rect::new(20.,y+34.,w-40.,18.),11.,400,muted,0.);}}y+=height;
            }
        }else{self.expressive_tools(s, p)}
        let id=if p.kind==3{51}else{crate::layout::ACTIVITY_CLOSE};
        if s.translation_tooltip && s.hover==id {
            let w=s.layout.card.w;let close=if p.kind==3{crate::layout::update_close(w)}else{crate::layout::activity_close(w)};
            let label=p.delete_hint();let tw=(self.text.measure_weighted(label,11.,500)+24.).min(w-40.);
            let tip=Rect::new(w-20.-tw,close.y+close.h+6.,tw,30.);
            self.fill(tip,10.,0xffe9edef);
            self.text_at(label,Rect::new(tip.x+8.,tip.y+6.,tip.w-16.,18.),11.,500,0xff20272b,0.5);
        }
    }
    fn expanded_view(&mut self, s: &Scene<'_>) {
        let mut expanded = *s;
        expanded.mini = false;
        let s = &expanded;
        if s.panel.is_some_and(|p|p.kind==crate::agent_island::KIND) {
            self.agent_card(s);
        } else if let Some(p) = s.panel {
            self.tool_expanded(s, p)
        } else if s.music_queue_open {
            self.music_queue_expanded(s)
        } else {
            self.music_expanded(s)
        }
    }
    fn satellite(&mut self, s: &Scene<'_>, surface: crate::surface::Surface, a1_shell: bool, accent: u32, shadow: Color, shadow_mul: f64) {
        let r = s.layout.satellite();
        let reveal = (1. - s.frame.card_reveal / 0.06).clamp(0., 1.);
        if reveal <= 0. { return; }
        self.clip(Rect::new(r.x - 24., r.y - 24., r.w + 48., r.h + 48.), 0., reveal as f32);
        let tones = self.m3(s);
        self.island_shadow(r, r.h / 2., a1_shell, shadow_mul, shadow);
        if a1_shell {
            self.a1_shell(
                r,
                r.h / 2.,
                None,
                1.,
                accent,
                LightFieldCtx {
                    time_ms: s.time_ms,
                    reveal: 1.,
                    cursor_pos: s.cursor_pos,
                    oled_rim: s.expressive_dark,
                    white_safe: !s.expressive_dark,
                },
            );
        } else {
            self.material_surface(r, r.h / 2., surface);
        }
        let cx = r.x + r.w / 2.;
        let cy = r.y + r.h / 2.;
        let c = 0xff000000 | tones.on_secondary_container;
        // Secondary activity state is supplied by the owner; the icon never guesses from the primary panel.
        match s.auxiliary_kind {
            crate::agent_island::KIND => {
                let (_, _, hour, week, track) = Self::quota_colors(true);
                match s.agent.tiles.as_slice() {
                    [tile] => self.quota_tile(tile, cx, cy, 10., c, hour, week, track),
                    tiles => {
                        // This is a source count, not a fabricated quota reading.
                        self.ring(cx, cy, 10., c, 1.45);
                        if tiles.len() > 1 {
                            self.text_at(&tiles.len().to_string(), Rect::new(cx-9.,cy-8.,18.,16.),9.,650,c,0.5);
                        } else {
                            self.ring(cx, cy, 6.1, week, 1.3);
                        }
                    }
                }
            }
            3 => {
                if s.auxiliary_update_completed {
                    self.icon(
                        Icon::Check,
                        Rect::new(cx - 9., cy - 9., 18., 18.),
                        0xff9bd5ae,
                    );
                } else {
                    self.update_ring(
                        cx,
                        cy,
                        9.,
                        s.auxiliary_update_progress,
                        s.time_ms,
                        s.animate && s.auxiliary_running,
                        0xff9bd5ae,
                    );
                }
            }
            1 => {
                self.ring(cx, cy, 8., c, 1.4);
                let angle = if s.animate && s.auxiliary_running {
                    -std::f64::consts::FRAC_PI_2
                        + s.auxiliary_elapsed / 60000. * std::f64::consts::TAU
                } else {
                    -std::f64::consts::FRAC_PI_2
                };
                self.line(
                    (cx, cy),
                    (cx + angle.cos() * 5., cy + angle.sin() * 5.),
                    c,
                    1.4,
                );
                self.line((cx, cy), (cx + 4., cy + 2.), c, 1.4);
            }
            2 => self.icon(Icon::Check, Rect::new(cx - 9., cy - 9., 18., 18.), c),
            _ => {
                for (i, base) in [8., 14., 10.].iter().enumerate() {
                    let h = if s.animate && s.auxiliary_running {
                        6. + (s.time_ms / 270. + i as f64 * 1.4).sin().abs() * 9.
                    } else {
                        *base * 0.65
                    };
                    self.fill(
                        Rect::new(cx - 6. + i as f64 * 5., cy - h / 2., 2., h),
                        1.,
                        c,
                    );
                }
            }
        }
        self.canvas.pop_layer();
    }
    fn elided_line(&mut self,text:&str,width:f64,size:f32,weight:u16)->String{
        if self.text.measure_weighted(text,size,weight)<=width{return text.into()}
        // 「 · 」分隔的文案按整段取舍：宽度不够时先省掉末尾整段（如「小时预报」），
        // 绝不再把一段词从中间切成「小…」。
        if text.contains(" · "){
            let mut kept=String::new();
            for segment in text.split(" · "){
                let candidate=if kept.is_empty(){segment.to_owned()}else{format!("{kept} · {segment}")};
                if self.text.measure_weighted(&candidate,size,weight)<=width{kept=candidate}else{break}
            }
            if !kept.is_empty(){return kept}
        }
        let ends=text.char_indices().map(|(i,_)|i).chain(Some(text.len())).collect::<Vec<_>>();
        let available=(width-self.text.measure_weighted("…",size,weight)).max(0.);
        let(mut lo,mut hi)=(0,ends.len()-1);
        while lo<hi{let mid=(lo+hi+1)/2;if self.text.measure_weighted(&text[..ends[mid]],size,weight)<=available{lo=mid}else{hi=mid-1}}
        format!("{}…",&text[..ends[lo]])
    }
    fn copy_glyph(&mut self,r:Rect,ink:u32){
        let x=r.x+r.w*0.16;let y=r.y+r.h*0.12;
        self.line((x+r.w*0.48,y),(x,y),ink,1.5);
        self.line((x,y),(x,y+r.h*0.62),ink,1.5);
        self.outline(Rect::new(r.x+r.w*0.35,r.y+r.h*0.3,r.w*0.52,r.h*0.58),1.5,ink,1.5);
    }
    /// 绘制 A2 验证码未复制态的安全盾牌+居中对勾徽标。
    fn shield_check_glyph(&mut self, r: Rect, ink: u32) {
        let cx = r.x + r.w * 0.5;
        let top = r.y + r.h * 0.14;
        let w = r.w * 0.64;
        let h = r.h * 0.72;
        let mut shield = BezPath::new();
        shield.move_to((cx, top));
        shield.line_to((cx + w * 0.5, top + h * 0.18));
        shield.line_to((cx + w * 0.5, top + h * 0.48));
        shield.curve_to(
            (cx + w * 0.48, top + h * 0.76),
            (cx + w * 0.22, top + h * 0.92),
            (cx, top + h),
        );
        shield.curve_to(
            (cx - w * 0.22, top + h * 0.92),
            (cx - w * 0.48, top + h * 0.76),
            (cx - w * 0.5, top + h * 0.48),
        );
        shield.line_to((cx - w * 0.5, top + h * 0.18));
        shield.close_path();
        let stroke = Stroke::new(1.6).with_caps(Cap::Round).with_join(vello::kurbo::Join::Round);
        self.canvas.stroke(&stroke, Affine::IDENTITY, color(ink), None, &shield);
        let mut check = BezPath::new();
        let cy = top + h * 0.50;
        check.move_to((cx - w * 0.20, cy - h * 0.01));
        check.line_to((cx - w * 0.04, cy + h * 0.13));
        check.line_to((cx + w * 0.22, cy - h * 0.14));
        self.canvas.stroke(&stroke, Affine::IDENTITY, color(ink), None, &check);
    }
    /// 按字符追加指定字距绘制单行文本（用于 A2 验证码 +4% 字距与 3+3 分组清晰间隙）。
    fn draw_tracked_text(&mut self, text: &str, r: Rect, size: f32, weight: u16, argb: u32, tracking: f64) {
        let mut x = r.x;
        let mut buf = [0u8; 4];
        for ch in text.chars() {
            if ch == ' ' {
                x += (size as f64 * 0.28).max(5.5);
                continue;
            }
            let s = ch.encode_utf8(&mut buf);
            let adv = self.text.measure_weighted(s, size, weight);
            if x < r.x + r.w {
                self.text_line(s, Rect::new(x, r.y, (r.x + r.w - x).max(1.), r.h), size as f64, weight as i32, argb);
            }
            x += adv + tracking;
        }
    }

    /// 统一绘制 A2 弹窗左缘 `46×46 r=14` 语义色 20% 透明底容器（§5.1 无描边无光晕）。
    fn paint_a2_icon_tile(&mut self, r: Rect, sem_color: u32, icon_y: f64) -> Rect {
        self.paint_a2_icon_tile_at(r.x + dotisle_render::tokens::A2_PAD, icon_y, sem_color)
    }
    /// Icon tile at an explicit x so icon + copy can be centered as one group.
    fn paint_a2_icon_tile_at(&mut self, x: f64, icon_y: f64, sem_color: u32) -> Rect {
        let tk = dotisle_render::tokens::ThemeTokens::DARK;
        let tile = Rect::new(
            x,
            icon_y,
            dotisle_render::tokens::A2_ICON_SIZE,
            dotisle_render::tokens::A2_ICON_SIZE,
        );
        self.fill(tile, dotisle_render::tokens::A2_ICON_RADIUS, tk.sem_icon_bg(sem_color));
        tile
    }
    /// Advance width of one line, without drawing.
    fn copy_width(&mut self, text: &str, size: f64, weight: u16) -> f64 {
        self.text.measure_weighted(text, size as f32, weight)
    }

    fn verification_content(&mut self, a: &crate::capsule_alert::Alert, g: crate::verification_code::Layout) {
        let Some(code) = a.code.as_deref() else { return };
        let tk = dotisle_render::tokens::ThemeTokens::DARK;
        let copied = a.detail == "验证码已写入剪贴板";
        let failed = !copied && a.detail != "点击复制验证码";
        let label = if copied { "已复制" } else if failed { "重试" } else { "复制" };
        let source = if copied {
            "验证码已写入剪贴板"
        } else if failed {
            a.detail.as_str()
        } else if a.title.trim().is_empty() {
            "验证码"
        } else {
            a.title.as_str()
        };
        let source = self.elided_line(source, g.source.w, 12.0, 400);
        let source_w = self.copy_width(&source, 12.0, 400).min(g.source.w);
        let shown = if code.len() == 6 && code.bytes().all(|b| b.is_ascii_digit()) {
            format!("{} {}", &code[..3], &code[3..])
        } else {
            code.to_owned()
        };
        let base_size = 24.0_f32;
        let est_tracking = base_size as f64 * 0.04;
        let char_count = shown.chars().count().saturating_sub(1) as f64;
        let raw_w = self.text.measure_weighted(&shown, base_size, 600) + est_tracking * char_count;
        let scale = (g.digits.w / raw_w.max(1.)).min(1.);
        let size = (base_size as f64 * scale) as f32;
        let digits_w = raw_w.min(g.digits.w);
        // 图标 + 文案作为整体在 [左内边距, 复制按钮) 内容区水平居中，纵向由布局层居中。
        let area_x = g.body.x + 16.;
        let area_right = g.action.x - 12.;
        let copy_w = source_w.max(digits_w);
        let group_w = g.icon.w + 12. + copy_w;
        let icon_x = area_x + ((area_right - area_x - group_w) * 0.5).max(0.);
        let copy_x = icon_x + g.icon.w + 12.;
        let icon = Rect::new(icon_x, g.icon.y, g.icon.w, g.icon.h);
        // §5.1：40×40 r=12 accent 20% 底，无描边无光晕；20px 盾牌对勾 icon。
        self.fill(icon, dotisle_render::tokens::A2_ICON_RADIUS, tk.sem_icon_bg(tk.accent));
        let glyph = Rect::new(icon.x + (icon.w - 20.) / 2., icon.y + (icon.h - 20.) / 2., 20., 20.);
        if let Some(image) = &a.image {
            self.image(image, icon, dotisle_render::tokens::A2_ICON_RADIUS, 1.);
        } else if copied {
            self.icon(Icon::Check, glyph, tk.accent);
        } else {
            self.shield_check_glyph(glyph, tk.accent);
        }
        self.text_line(&source, Rect::new(copy_x, g.source.y, source_w.max(1.), g.source.h), 12.0, 400, 0x99ffffff);
        self.draw_tracked_text(&shown, Rect::new(copy_x, g.digits.y, digits_w.max(1.), g.digits.h), size, 600, tk.text_primary, size as f64 * 0.04);

        // §5.1.4 次按钮 "复制" h=32 r=16 rgba(255,255,255,0.12) 底白字；点击后 1.5s 显示 "已复制" 加对勾
        if copied {
            self.fill(g.action, g.action.h / 2., tk.sem_icon_bg(tk.accent));
        } else {
            self.fill(g.action, g.action.h / 2., 0x1fffffff);
        }
        if g.compact_action {
            let glyph = Rect::new(g.action.x + (g.action.w - 16.) / 2., g.action.y + (g.action.h - 16.) / 2., 16., 16.);
            if copied { self.icon(Icon::Check, glyph, tk.accent); } else { self.copy_glyph(glyph, tk.text_primary); }
        } else if copied {
            self.icon(Icon::Check, Rect::new(g.action.x + 10., g.action.y + 9., 14., 14.), tk.accent);
            self.text_at(label, Rect::new(g.action.x + 24., g.action.y, g.action.w - 30., g.action.h), 13.0, 500, tk.accent, 0.5);
        } else {
            self.text_at(label, g.action, 13.0, 500, tk.text_primary, 0.5);
        }
    }
    fn quota_alert_content(&mut self, title: &str, state: crate::capsule_alert::QuotaAlert, r: Rect) {
        let tk = dotisle_render::tokens::ThemeTokens::DARK;
        let pad = dotisle_render::tokens::A2_PAD;
        let title_x = r.x + dotisle_render::tokens::A2_TITLE_OFFSET_X;
        let title_w = (r.x + r.w - pad - title_x).max(0.);
        let tile = self.paint_a2_icon_tile(r, tk.sem_warning, r.y + pad);
        self.quota_arc(tile.x + 20., tile.y + 20., 8.5, 2.0, Some(65.), tk.sem_warning, 0x30b6c5dc);
        let title = self.elided_line(title, title_w, 15.0, 600);
        // 标题与 46px 图标容器同心中线对齐（原固定 y+24 比图标中心高 6 DIP）。
        let title_y = tile.y + (tile.h - 22.) / 2.;
        self.text_line(&title, Rect::new(title_x, title_y, title_w, 22.), 15.0, 600, tk.text_primary);
        if r.h < 110. || r.w < 260. { return; }
        let items: Vec<(usize, &str, f64)> = ["5 小时剩余", "本周剩余"]
            .into_iter()
            .enumerate()
            .filter_map(|(i, label)| state.remaining[i].map(|v| (i, label, v)))
            .collect();
        if items.is_empty() {
            return;
        }
        let gap = 8.;
        let lane = if items.len() == 1 {
            title_w
        } else {
            (title_w - gap * (items.len() as f64 - 1.)) / items.len() as f64
        };
        let card_y = r.y + r.h - pad - 56.;
        for (pos, (i, label, val)) in items.into_iter().enumerate() {
            let cell = Rect::new(title_x + pos as f64 * (lane + gap), card_y, lane, 56.);
            self.fill(cell, 12., 0x0fffffff);
            let tone = if state.low[i] { tk.sem_warning } else { tk.accent };
            let tx = cell.x + 14.;
            let tw = (cell.w - 28.).max(20.);
            // 12px 标签 + 20px 数值的墨迹重心比行盒高 2 DIP：整体下移 2 DIP，
            // 与右侧 56px 圆环同心，且标签上留白与数值下留白均为 11 DIP。
            self.text_line(label, Rect::new(tx, cell.y + 9., tw, 17.), 12.0, 400, 0x99ffffff);
            let value_text = Self::quota_label(Some(val));
            self.text_line(&value_text, Rect::new(tx, cell.y + 27., tw, 24.), 20.0, 600, tone);
            self.quota_arc(cell.x + cell.w - 24., cell.y + 28., 11., 2.4, Some(val), tone, 0x26ffffff);
        }
    }
    fn capsule_alert_content(&mut self, a: &crate::capsule_alert::Alert, r: Rect) {
        let tk = dotisle_render::tokens::ThemeTokens::DARK;
        let pad = dotisle_render::tokens::A2_PAD;
        let text_x = r.x + dotisle_render::tokens::A2_TITLE_OFFSET_X;
        let right_edge = r.x + r.w - pad;
        let w = (right_edge - text_x).max(0.);

        if let Some(balance) = a.balance {
            let tile = self.paint_a2_icon_tile(r, tk.sem_warning, r.y + pad);
            self.quota_arc(tile.x + 20., tile.y + 20., 8.5, 2.0, Some(65.), tk.sem_warning, 0x30b6c5dc);
            let title = self.elided_line(&a.title, w, 15.0, 600);
            let title_y = tile.y + (tile.h - 22.) / 2.;
            self.text_line(&title, Rect::new(text_x, title_y, w, 22.), 15.0, 600, tk.text_primary);
            if r.h < 108. || r.w < 298. { return; }
            let amount = self.elided_line(&balance.amount_label(), (w - 148.).max(60.), 28.0, 600);
            let ext_y = r.y + r.h - pad - 42.;
            self.text_line(&amount, Rect::new(text_x, ext_y, (w - 148.).max(60.), 36.), 28.0, 600, tk.sem_warning);
            let threshold = if balance.currency == crate::ai_quota::RelayUnit::Points {
                "低于提醒阈值 1 积分".to_owned()
            } else {
                format!("低于提醒阈值 {}{}", balance.currency.symbol(), crate::ai_quota::RELAY_WARNING)
            };
            self.text_at(&threshold, Rect::new(right_edge - 144., ext_y + 14., 144., 20.), 12.0, 400, 0x99ffffff, 1.);
            return;
        }
        if let Some(quota) = a.quota {
            self.quota_alert_content(&a.title, quota, r);
            return;
        }
        use dotisle_render::tokens::cos17;
        let ink = tk.text_primary;
        let wellness = matches!(a.icon.as_str(), "WaterReminder" | "StandReminder");
        let device = matches!(a.icon.as_str(), "Headphones" | "Speaker" | "Mouse" | "Keyboard" | "Gamepad" | "Usb");
        let weather = matches!(a.icon.as_str(), "Rain" | "Snow" | "Sun");
        let icon_size = dotisle_render::tokens::A2_ICON_SIZE;
        let gap = 14.;
        let area_x = r.x + pad;
        let icon_y = r.y + (r.h - icon_size) / 2.;

        // 先把每一行文案与可用宽度定下来（右侧控件先占位），再量宽把图标+文案整体居中。
        struct CopyLine {
            text: String,
            size: f64,
            weight: u16,
            color: u32,
            h: f64,
        }
        let mut lines: Vec<CopyLine> = Vec::new();
        let mut right_bound = right_edge;
        if wellness {
            right_bound = if a.hydration.is_some() {
                crate::capsule_alert::WaterLayout::in_card(r).map_or(right_edge, |g| g.record.x - 12.)
            } else {
                crate::capsule_alert::WellnessLayout::in_card(r).map_or(right_edge, |g| g.dismiss.x - 12.)
            };
            let avail = (right_bound - area_x - icon_size - gap).max(40.);
            let title = self.elided_line(&a.title, avail, 16.0, 600);
            lines.push(CopyLine { text: title, size: 16.0, weight: 600, color: cos17::TEXT_PRIMARY, h: 22. });
            let detail = if let Some(water) = a.hydration {
                format!("今日 {} / {} mL", water.drank_ml, water.goal_ml)
            } else {
                a.detail.to_string()
            };
            lines.push(CopyLine { text: detail, size: 12.5, weight: 400, color: cos17::TEXT_SECONDARY, h: 18. });
        } else if a.detail.is_empty() {
            if device && !a.trailing.is_empty() && !a.low {
                // 右侧 68px 电量药丸先占位，剩余内容区整体居中。
                right_bound = right_edge - 80.;
                let avail = (right_bound - area_x - icon_size - gap).max(40.);
                let (main_name, suffix) = if let Some(s) = a.title.strip_suffix(" 已连接") {
                    (s, "已连接")
                } else if let Some(s) = a.title.strip_suffix(" 已断开") {
                    (s, "已断开")
                } else {
                    (a.title.as_str(), "已连接")
                };
                let shown = self.elided_line(main_name, avail, 16.0, 600);
                lines.push(CopyLine { text: shown, size: 16.0, weight: 600, color: cos17::TEXT_PRIMARY, h: 22. });
                lines.push(CopyLine {
                    text: format!("电量 {} · {}", a.trailing, suffix),
                    size: 12.5,
                    weight: 400,
                    color: cos17::TEXT_TIMESTAMP,
                    h: 18.,
                });
            } else if a.low {
                right_bound = right_edge - 80.;
                let avail = (right_bound - area_x - icon_size - gap).max(40.);
                let title = self.elided_line(&a.title, avail, 16.0, 600);
                lines.push(CopyLine { text: title, size: 16.0, weight: 600, color: cos17::TEXT_PRIMARY, h: 22. });
            } else {
                if !a.trailing.is_empty() {
                    right_bound = right_edge - 68.;
                }
                let avail = (right_bound - area_x - icon_size - gap).max(40.);
                let title = self.elided_line(&a.title, avail, 16.0, 600);
                lines.push(CopyLine { text: title, size: 16.0, weight: 600, color: cos17::TEXT_PRIMARY, h: 22. });
            }
        } else {
            if weather && !a.trailing.is_empty() {
                right_bound = right_edge - 86.;
            }
            let avail = (right_bound - area_x - icon_size - gap).max(40.);
            let title = self.elided_line(&a.title, avail, 15.0, 600);
            lines.push(CopyLine { text: title, size: 15.0, weight: 600, color: cos17::TEXT_PRIMARY, h: 22. });
            for line in a.detail.lines().take(2) {
                let line = self.elided_line(line, avail, 12.5, 400);
                lines.push(CopyLine { text: line, size: 12.5, weight: 400, color: cos17::TEXT_SECONDARY, h: 18. });
            }
        }

        // 图标与文字作为一个整体在内容区水平居中；文字块在卡片垂直方向整块居中。
        let avail_w = (right_bound - area_x - icon_size - gap).max(40.);
        let block_h: f64 = lines.iter().map(|l| l.h).sum();
        let block_w = lines
            .iter()
            .map(|l| self.copy_width(&l.text, l.size, l.weight))
            .fold(0.0_f64, f64::max)
            .min(avail_w);
        let group_w = icon_size + gap + block_w;
        let area_w = (right_bound - area_x).max(1.);
        let icon_x = area_x + ((area_w - group_w) * 0.5).max(0.);
        let copy_x = icon_x + icon_size + gap;
        let top = r.y + ((r.h - block_h) * 0.5).max(0.);

        let glyph = if a.hydration.is_some() {
            let tile = Rect::new(icon_x, icon_y, icon_size, icon_size);
            // 喝水卡片外围带 44px 圆环，内部图标容器采用同心圆微透明底（r=19），防止方角超出圆弧
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                color(tk.sem_icon_bg(tk.sem_water)),
                None,
                &vello::kurbo::Circle::new((tile.x + tile.w / 2., tile.y + tile.h / 2.), 19.0),
            );
            tile
        } else {
            let sem_bg = match a.icon.as_str() {
                "WaterReminder" => tk.sem_water,
                "StandReminder" => 0xffffd600,
                _ if device && a.low => tk.sem_critical,
                _ if device => tk.sem_health,
                _ => tk.accent,
            };
            self.paint_a2_icon_tile_at(icon_x, icon_y, sem_bg)
        };
        let art = Rect::new(glyph.x + 10., glyph.y + 10., 20., 20.);
        if let Some(image) = a.image.clone() {
            self.image(&image, glyph, 10., 1.);
        } else {
            match a.icon.as_str() {
                kind if kind.starts_with("Message:") => {
                    let app = kind.trim_start_matches("Message:");
                    let (label, bg) = match app {
                        "WeChat" => ("微", 0xff07c160),
                        "Feishu" => ("飞", 0xff3370ff),
                        "DingTalk" => ("钉", 0xff007fff),
                        "WXWork" => ("企", 0xff2e7cf6),
                        _ => ("信", 0xff2688ed),
                    };
                    self.fill(glyph, dotisle_render::tokens::A2_ICON_RADIUS, bg);
                    self.text_at(label, Rect::new(glyph.x, glyph.y + 1., glyph.w, glyph.h), 18., 600, ink, 0.5);
                }
                "Sun" => self.icon(Icon::Sun, art, tk.sem_warning),
                "Rain" | "Snow" => {
                    self.fill(Rect::new(art.x, art.y + 5., 20., 8.5), 4., tk.sem_water);
                    self.fill(Rect::new(art.x + 4., art.y, 12., 14.), 6., tk.sem_water);
                }
                "Code" => self.shield_check_glyph(art, tk.accent),
                "WaterReminder" => {
                    let cx = art.x + 10.;
                    let top = art.y + 2.;
                    let mut drop = BezPath::new();
                    drop.move_to((cx, top));
                    drop.curve_to((cx + 3.8, top + 4.5), (cx + 5.6, top + 7.5), (cx + 5.6, top + 10.4));
                    drop.curve_to((cx + 5.6, top + 13.8), (cx + 3.2, top + 16.), (cx, top + 16.));
                    drop.curve_to((cx - 3.2, top + 16.), (cx - 5.6, top + 13.8), (cx - 5.6, top + 10.4));
                    drop.curve_to((cx - 5.6, top + 7.5), (cx - 3.8, top + 4.5), (cx, top));
                    drop.close_path();
                    self.canvas.fill(Fill::NonZero, Affine::IDENTITY, color(tk.sem_water), None, &drop);
                }
                "StandReminder" => {
                    let x = art.x;
                    let y = art.y;
                    let accent = 0xfff6c851;
                    self.fill(Rect::new(x + 8., y + 1., 4., 4.), 2., accent);
                    for (p0, p1) in [
                        ((10., 7.), (10., 13.)),
                        ((10., 7.), (4., 9.5)),
                        ((10., 7.), (16., 9.5)),
                        ((10., 13.), (5.5, 19.)),
                        ((10., 13.), (14.5, 19.)),
                    ] {
                        self.line((x + p0.0, y + p0.1), (x + p1.0, y + p1.1), accent, 1.6);
                    }
                }
                kind => {
                    let tint = if device && a.low {
                        tk.sem_critical
                    } else if device {
                        tk.sem_health
                    } else {
                        ink
                    };
                    self.device_glyph(art, kind, tint);
                }
            }
        }
        if let Some(water) = a.hydration {
            // ColorOS 17 Tier M 喝水提醒：46px 进度环 + 16px 主标题 + 12.5px tabular-nums 今日饮水 + 右侧 #1F6BFF 34px 主药丸
            let cx = glyph.x + glyph.w / 2.;
            let cy = glyph.y + glyph.h / 2.;
            let frac = (water.drank_ml as f64 / water.goal_ml.max(1) as f64).clamp(0., 1.) * 100.;
            self.quota_arc(cx, cy, 21.5, 3.0, Some(frac), cos17::OPPO_BLUE, cos17::PROGRESS_TRACK);
        }

        let mut y = top;
        for line in &lines {
            let line_w = (right_bound - copy_x).max(40.);
            self.text_line(&line.text, Rect::new(copy_x, y, line_w, line.h), line.size, line.weight as i32, line.color);
            y += line.h;
        }

        if wellness {
            if let Some(water) = a.hydration {
                if let Some(record) = crate::capsule_alert::WaterLayout::in_card(r).map(|g| g.record) {
                    self.fill(record, record.h / 2., cos17::OPPO_BLUE);
                    self.text_at(&format!("+{} mL", water.serving_ml), record, 12.5, 600, cos17::TEXT_PRIMARY, 0.5);
                }
            } else if let Some(button) = crate::capsule_alert::WellnessLayout::in_card(r).map(|g| g.dismiss) {
                self.fill(button, button.h / 2., cos17::BTN_NEUTRAL_BG);
                self.text_at("知道了", button, 12.5, 500, cos17::TEXT_PRIMARY, 0.5);
            }
            return;
        }
        if a.detail.is_empty() {
            if device && !a.trailing.is_empty() && !a.low {
                // ColorOS 17 蓝图 6 设备连接与电量卡（404 × 92px）：16px 设备名 + 12.5px tabular-nums 电量与状态 + 右侧 34px 药丸
                let pill = Rect::new(right_edge - 68., r.y + (r.h - 34.) / 2., 68., 34.);
                self.fill(pill, 17., cos17::BTN_NEUTRAL_BG);
                self.text_at(&a.trailing, pill, 13.0, 600, cos17::TEXT_PRIMARY, 0.5);
            } else if a.low {
                let pill = Rect::new(right_edge - 68., r.y + (r.h - 34.) / 2., 68., 34.);
                self.fill(pill, 17., tk.sem_icon_bg(tk.sem_critical));
                self.text_at(&a.trailing, pill, 13.0, 600, tk.sem_critical, 0.5);
            } else if !a.trailing.is_empty() {
                self.text_at(&a.trailing, Rect::new(right_edge - 56., r.y + (r.h - 22.) / 2., 56., 22.), 14.0, 600, cos17::TEXT_PRIMARY, 1.);
            }
        } else {
            if weather && !a.trailing.is_empty() {
                let pill = Rect::new(right_edge - 74., r.y + (r.h - 30.) / 2., 74., 30.);
                self.fill(pill, 15., cos17::BTN_NEUTRAL_BG);
                self.text_at(&a.trailing, pill, 12.0, 500, cos17::TEXT_PRIMARY, 0.5);
            }
            if a.icon.starts_with("Message:") {
                self.fill(Rect::new(right_edge - 8., r.y + r.h / 2. - 4., 8., 8.), 4., 0xCCFFFFFF);
            }
        }
    }
    /// ColorOS 17 Tier M 聊天与系统通知入岛卡（404 × 92px，r = 30px，padding: 14px 18px）：
    /// - 左槽：46×46px 头像/应用图标 (r = 14px；聊天消息右下角可叠 16×16px 小角标)
    /// - 中槽：顶行（左 14.5px/600/#FFF 发送者/标题，右 11.5px/48% 白 时间）+ 正文 13px/72% 白 严格最多 2 行
    /// - 右槽：36×36px 中性磨砂关闭圆钮 rgba(255,255,255,0.16)
    fn notification_content(&mut self, n: &crate::notifications::Notice, r: Rect, _dark: bool) {
        use dotisle_render::tokens::cos17;
        let icon = Rect::new(r.x + 18., r.y + (r.h - 46.) * 0.5, 46., 46.);
        if let Some(kind) = n.app_id.strip_prefix("LyricIsland.Device.") {
            self.fill(icon, 14., cos17::BTN_SUBTLE_BG);
            self.device_glyph(
                Rect::new(icon.x + 10., icon.y + 10., 26., 26.),
                kind,
                cos17::TEXT_PRIMARY,
            );
        } else if let Some(im) = self.notification_icon.clone() {
            self.image(&im, icon, 14., 1.);
        } else {
            self.fill(icon, 14., cos17::BTN_NEUTRAL_BG);
            self.text_at(
                &n.app_name.chars().next().unwrap_or('•').to_string(),
                Rect::new(icon.x, icon.y, 46., 46.),
                20.,
                600,
                cos17::TEXT_PRIMARY,
                0.5,
            );
        }
        if let Some(avatar) = self.notification_avatar.clone() {
            let badge = Rect::new(icon.x + 30., icon.y + 30., 16., 16.);
            self.fill(Rect::new(badge.x - 1., badge.y - 1., 18., 18.), 9., 0xff08080a);
            self.image(&avatar, badge, 8., 1.);
        }

        // 右槽：36×36px 中性磨砂圆钮（距右缘 18px）
        let close_box = Rect::new(r.x + r.w - 18. - 36., r.y + (r.h - 36.) * 0.5, 36., 36.);
        self.fill(close_box, 18., cos17::BTN_NEUTRAL_BG);
        self.icon(
            Icon::Close,
            Rect::new(close_box.x + 11., close_box.y + 11., 14., 14.),
            cos17::TEXT_PRIMARY,
        );

        // 中槽（距左图 13px，距右圆钮 >= 12px 强制隔离）
        let text_x = icon.x + icon.w + 13.;
        let text_w = (close_box.x - 12. - text_x).max(40.);
        let mut lines = if n.body.trim().is_empty() {
            Vec::new()
        } else {
            self.wrap(&n.body, 13.0, text_w)
        };
        let max_lines = 2;
        if lines.len() > max_lines {
            let last = &mut lines[max_lines - 1];
            *last = self.elided_line(&format!("{}…", last.trim_end()), text_w, 13.0, 400);
        }
        let shown_lines = lines.len().min(max_lines);
        // 文案块实际高度：发送者 20 + 间距 2 + 每行正文 18，按真实包围盒垂直居中。
        let text_h = if shown_lines == 0 { 20. } else { 22. + 18. * shown_lines as f64 };
        let top = r.y + ((r.h - text_h) * 0.5).max(12.);
        let sender = if !n.title.trim().is_empty() { n.title.as_str() } else { n.app_name.as_str() };
        let time_w = 34.;
        let sender_w = (text_w - time_w - 8.).max(40.);
        let sender_shown = self.elided_line(sender, sender_w, 14.5, 600);
        self.text_line(&sender_shown, Rect::new(text_x, top, sender_w, 20.), 14.5, 600, cos17::TEXT_PRIMARY);
        // 11.5px 时间与 14.5px 发送者基线对齐（0.34×字号差 ≈ 1 DIP）。
        self.text_at("刚刚", Rect::new(text_x + text_w - time_w, top + 3., time_w, 16.), 11.5, 400, cos17::TEXT_EYEBROW, 1.);
        for (i, line) in lines.iter().take(shown_lines).enumerate() {
            self.text_line(
                line,
                Rect::new(text_x, top + 22. + i as f64 * 18., text_w, 18.),
                13.0,
                400,
                cos17::TEXT_BODY,
            );
        }
    }
    fn wrap(&mut self, text: &str, size: f64, width: f64) -> Vec<String> {
        let mut lines = vec![];
        let mut line = String::new();
        for c in text.chars() {
            let mut next = line.clone();
            next.push(c);
            if !line.is_empty()
                && (c == '\n' || self.text.measure(&next, size as f32, false) > width)
            {
                lines.push(std::mem::take(&mut line));
                if lines.len() == 3 {
                    return lines;
                }
            }
            if c != '\n' {
                line.push(c);
            }
        }
        if !line.is_empty() {
            lines.push(line);
        }
        lines
    }
    pub unsafe fn notification_height(
        &mut self,
        _n: &crate::notifications::Notice,
        _width: f64,
    ) -> Result<f64> {
        // ColorOS 17 Tier M 标准活动/通知卡统一锁定 92 DIP
        Ok(lyric_core::island_layout::CARD_HEIGHT_ACTIVITY)
    }
    fn osd_content(&mut self, n: &crate::notifications::Notice, r: Rect, dark: bool) {
        let greeting = n.app_id == "LyricIsland.Greeting";
        let (icon_w, title_size) = if greeting { (26., 13.0) } else { (30., 12.5) };
        let gap = 8.;
        let area = Rect::new(r.x + 12., r.y, (r.w - 24.).max(1.), r.h);
        // 先按实际字宽排版：图标 + 标题 + 正文 作为一个整体在卡片内水平居中，
        // 不再使用固定 x=46/122 偏移（那会把短文案推得偏左/偏右）。
        let title_max = (area.w - icon_w - gap * 2. - 40.).max(20.);
        let title = self.elided_line(&n.title, title_max, title_size as f32, 600);
        let title_w = self.copy_width(&title, title_size, 600).min(title_max);
        let body_weight = if greeting { 400 } else { 500 };
        let body_avail = (area.w - icon_w - gap * 2. - title_w).max(20.);
        let body = self.elided_line(&n.body, body_avail, 10.5, body_weight);
        let body_w = self.copy_width(&body, 10.5, body_weight).min(body_avail);
        let has_title = title_w > 0.;
        let has_body = body_w > 0.;
        let group_w = icon_w
            + if has_title || has_body { gap } else { 0. }
            + title_w
            + if has_title && has_body { gap } else { 0. }
            + body_w;
        let icon_x = area.x + ((area.w - group_w) * 0.5).max(0.);
        let title_x = icon_x + icon_w + gap;
        let body_x = title_x + title_w + if has_title { gap } else { 0. };
        // 同行标题与正文共用一条基线：小字号下移 0.34×字号差，视觉中线仍在卡片中心。
        let body_dy = 0.34 * (title_size - 10.5);

        if greeting {
            let tones = self
                .m3_cache
                .map(|(_, _, c)| c)
                .unwrap_or_else(|| dotisle_domain::monet::scheme(0x496b55, dark));
            let accent = 0xff000000 | tones.primary;
            let badge = Rect::new(icon_x, r.y + (r.h - 26.) / 2., 26., 26.);
            self.fill(badge, 8., 0x18FFFFFF);
            self.outline(badge, 8., 0x28FFFFFF, 0.7);
            self.icon(
                Icon::Island,
                Rect::new(badge.x + 4., badge.y + 4., 18., 18.),
                accent,
            );
            self.text_line(
                &title,
                Rect::new(title_x, r.y + (r.h - 20.) / 2., title_w.max(1.), 20.),
                13.,
                600,
                0xff000000 | tones.on_surface,
            );
            self.text_line(
                &body,
                Rect::new(body_x, r.y + (r.h - 16.) / 2. + body_dy, body_w.max(1.), 16.),
                10.5,
                400,
                0xff000000 | tones.on_surface_variant,
            );
            return;
        }
        let roles = self
            .dynamic_resolved
            .map(|v| v.roles)
            .unwrap_or_else(|| dotisle_domain::dynamic_color::roles(0x496b55, true, false, false));
        let icon = Rect::new(icon_x, r.y + (r.h - 30.) / 2., 30., 30.);
        self.fill(icon, 10., 0x1cffffff);
        self.outline(icon, 10., 0x26ffffff, 0.7);
        let kind = n.app_id.strip_prefix("LyricIsland.System.").unwrap_or("");
        let on = if kind == "Mic" {
            n.body == "已静音"
        } else {
            n.body == "已开启"
        };
        let tint = 0xff000000
            | if kind == "Mic" && on {
                roles.error
            } else if on {
                roles.primary
            } else {
                roles.on_surface_variant
            };
        self.device_glyph(
            Rect::new(icon.x + 5., icon.y + 5., 20., 20.),
            if kind == "Mic" && on { "MicOff" } else { kind },
            tint,
        );
        self.text_line(
            &title,
            Rect::new(title_x, r.y + (r.h - 18.) / 2., title_w.max(1.), 18.),
            12.5,
            600,
            0xff000000 | roles.on_surface,
        );
        self.text_line(
            &body,
            Rect::new(body_x, r.y + (r.h - 15.) / 2. + body_dy, body_w.max(1.), 15.),
            10.5,
            500,
            tint,
        );
    }
    pub unsafe fn render(&mut self, s: &Scene<'_>, present: bool) -> Result<bool> {
        self.paint_scene(s);
        let presented = self.gpu.draw_frame(&self.canvas, self.dpi as f64 / 96., present).map_err(err)?;
        if presented {
            crate::frame_stat::tick();
        }
        Ok(presented)
    }
    pub fn capture_layout_frame(&mut self, scene: &Scene<'_>) -> Result<Vec<u8>> {
        self.paint_scene(scene);
        let mut scale = scene.layout_scale.min(1.5);
        let mut png = self.gpu.capture_frame(&self.canvas, scale,
            (scene.layout.host.w * scale).ceil() as u32,
            (scene.layout.host.h * scale).ceil() as u32).map_err(err)?;
        if png.len() > 750_000 {
            // Stay within the settings pipe's 1 MiB JSON limit even with noisy artwork.
            scale = scale.min((170_000. / (scene.layout.host.w * scene.layout.host.h)).sqrt());
            png = self.gpu.capture_frame(&self.canvas, scale,
                (scene.layout.host.w * scale).ceil() as u32,
                (scene.layout.host.h * scale).ceil() as u32).map_err(err)?;
        }
        Ok(png)
    }
    pub fn capture_progress_frame(&self, width: u32, bar: dotisle_render::progress::BarStyle,
        thumb: dotisle_render::progress::ThumbStyle, glow: bool, spin: bool, animate: bool,
        ink: u32, rail: u32) -> Result<Vec<u8>> {
        let mut canvas = VScene::new();
        let track = Rect::new(8., 0., f64::from(width)-16., 28.);
        let look = dotisle_render::progress::Look { fg: 0xff000000 | ink, track: 0xff000000 | rail, dot: 0x8a000000 | ink };
        // A representative playing frame. The settings page does not poll the GPU to animate it.
        paint_playback_progress(&mut canvas, track, 0.38, 0., 14., if animate {1.} else {0.},
            if spin && animate {0.28} else {0.}, look, bar, thumb, glow, false, false, false);
        self.gpu.capture_frame(&canvas, 1.5, (f64::from(width)*1.5).ceil() as u32, 42).map_err(err)
    }
    fn island_shadow(&mut self, shape: Rect, radius: f64, a1_shell: bool, weight: f64, ink: Color) {
        if a1_shell {
            self.canvas.draw_blurred_rounded_rect(Affine::translate((0., 14.)), vr(shape),
                color(((0x76 as f64 * weight).round() as u32) << 24), radius, 12.);
        }
        self.canvas.draw_blurred_rounded_rect(Affine::translate((0., 3.5)), vr(shape),
            ink, radius, 13. / 3.);
    }

    fn paint_scene(&mut self, s: &Scene<'_>) {
        // Recomputed below only when this frame paints an overflowing capsule
        // lyric; the owner polls it to keep the marquee's frame clock running.
        self.lyric_marquee = false;
        if s.hidden_edge && !s.morph.active {
            self.canvas = VScene::new();
            let c = s.layout.capsule;
            let width = 56.0_f64.min(c.w.max(1.));
            let bar = Rect::new(c.x + (c.w - width) / 2., c.y, width, 5.);
            let color = 0xd8000000 | (s.tool_theme.fill & 0x00ff_ffff);
            dotisle_render::draw::fill_rounded(&mut self.canvas, vr(bar), 2.5, color);
            return;
        }
        self.text.set_family(s.font_family);
        self.prepare_dynamic(s);
        let (mut themed, compact) = cover_scenes(s, Some(self.paint_palette));
        if s.expanded_cover_background {
            if let Some(resolved) = self.dynamic_resolved {
                if s.material != Material::LightField {
                    themed.text_color = 0xff000000 | resolved.roles.on_surface;
                }
            }
        }
        let s = &themed;
        if s.cover_age_ms >= 280. && self.cover_changed.elapsed() >= Duration::from_millis(280) {
            self.previous_cover = None;
        }
        self.canvas = VScene::new();
        let is_popup = s.notification.is_some() || s.osd.is_some() || s.alert.is_some();
        let morph_live = s.morph.active && !is_popup;
        let (base, base_radius) = if morph_live {
            (s.morph.rect, s.morph.radius)
        } else {
            s.layout
                .morph_shape_with_radii(s.frame.card_reveal, s.capsule_radius, s.radius)
        };
        let p = if morph_live {
            s.morph.card_mix.clamp(0., 1.)
        } else {
            s.frame.card_reveal
        };
        let (card_softness, compact_softness) = if morph_live {
            (
                if s.morph.card_mix > 0.02 { s.morph.softness } else { 0. },
                s.morph.softness,
            )
        } else {
            crate::motion::content_softness(
                p,
                s.animate && !s.drag_active && s.notification.is_none() && s.osd.is_none() && s.alert.is_none(),
            )
        };
        let (shape, radius) = if s.alert.is_some(){
            (s.alert_rect,s.alert_radius)
        }else if s.notification.is_some() {
            (s.notification_rect, s.notification_radius)
        } else if s.osd.is_some() {
            (s.osd_rect, s.osd_radius)
        } else {
            (base, base_radius)
        };
        // Defense in depth: every radius still has to end up on the GPU. If a
        // caller hands the painter a zero/NaN radius (legacy stored value, a
        // hand-built Scene, an interrupted morph origin), fall back to the
        // shell's own half height instead of painting a square. The hidden
        // edge strip returned earlier with its intended 2.5 DIP radius.
        let radius = paint_safe_radius(radius, shape);
        let popup_mix = if s.alert.is_some() { s.alert_mix } else { s.notification_mix };
        let (base_weight, popup_weight) = popup_content_weights(popup_mix);
        let music_alpha = if s.transient_only {
            0.
        } else if s.alert.is_some() || s.notification.is_some() {
            base_weight
        } else if s.osd.is_some() {
            1. - s.osd_mix
        } else {
            1.
        };
        let transient_alpha = if s.transient_only {
            if s.alert.is_some(){s.alert_mix}else if s.notification.is_some() {
                s.notification_mix
            } else if s.osd.is_some() {
                s.osd_mix
            } else {
                1.
            }
        } else {
            1.
        };
        let curve = (p > 0. && s.alert.is_none() && s.notification.is_none() && s.osd.is_none())
            .then(|| expanded_card_path(shape, radius, p));
        self.clip(s.layout.host, 0., s.opacity * transient_alpha as f32);
        self.clip(s.layout.host, 0., s.background_opacity);
        let is_taskbar_widget = s.layout.is_taskbar() && p < 0.01 && !is_popup;
        let shadow_mul = if is_taskbar_widget {
            0.
        } else if s.layout.is_taskbar() {
            (p * 1.4).clamp(0., 1.)
        } else if morph_live {
            s.morph.shadow_mul
        } else {
            1.
        };
        let base_shadow_a = if morph_live {
            0x38
        } else if s.mini && p < 0.01 {
            0x0a
        } else {
            0x38
        };
        let shadow = color(((base_shadow_a as f64 * shadow_mul).round() as u32) << 24);
        let mut surface = Self::music_surface_spec(s);
        if is_popup {
            // 弹窗与系统提示/提醒采用独立设置材质（默认亚克力）
            surface.material = s.popup_material;
            surface.compact = s.popup_material;
        }
        // A2 material seam: independent popups use the dedicated Acrylic shell.
        // LightField keeps its original popup shading, and high-contrast mode
        // keeps the platform fallback rather than forcing the optical shell.
        let use_a2_popup_shell = popup_shell_route(PopupRoute::Island, surface, is_popup);
        let compact_material = if s.mini { s.mini_capsule } else { s.classic_capsule };
        let a1_shell_active = a1_shell_route(
            is_popup, is_taskbar_widget, s.dynamic_high_contrast, p, compact_material, s.material,
        );
        let state_accent = if a1_shell_active {
            self.a1_state_accent(s)
        } else {
            0xfff2a85c
        };
        if shadow_mul > 0.01 && !use_a2_popup_shell {
            self.island_shadow(shape, radius, a1_shell_active, shadow_mul, shadow);
        }
        let allow_glow = if morph_live {
            s.morph.strip_mix < 0.45 && s.morph.mini_mix < 0.45
        } else {
            !s.mini
        };
        if allow_glow && !is_taskbar_widget && !is_popup {
            let accent = self.m3(s).primary;
            crate::island_glow::paint(&mut self.canvas, vr(shape), radius, accent, s.glow);
        }
        let saved_palette = self.paint_palette;
        if s.panel.is_some() || is_popup {
            surface.cover_overlay = false;
            surface.card_opacity = 0.;
            surface.cover_background = true;
            if let Some(r) = self.dynamic_resolved {
                self.paint_palette.background = r.roles.surface_container;
            }
        }
        if s.alert.is_some() {
            surface.mini = false;
        }
        let shell_ctx = LightFieldCtx {
            time_ms: s.time_ms,
            reveal: s.frame.card_reveal,
            cursor_pos: s.cursor_pos.filter(|_| !s.animate || s.panel.is_some() || s.track_age_ms >= RIPPLE_MS),
            oled_rim: s.expressive_dark,
            white_safe: !s.expressive_dark,
        };
        if is_taskbar_widget {
            self.taskbar_widget_surface(shape, radius, s);
        } else if use_a2_popup_shell {
            crate::popup_acrylic::paint_shell(&mut self.canvas, shape, radius);
        } else if a1_shell_active {
            if surface.cover_overlay && self.cover.is_some() && surface.card_opacity > 0.5 && s.panel.is_none() {
                self.material_surface_impl(shape, radius, surface, curve.as_ref(), shell_ctx);
            } else {
                self.a1_shell(shape, radius, curve.as_ref(), 1., state_accent, shell_ctx);
            }
        } else if morph_live && s.morph.strip_mix > 0.002 {
            // 灵动岛与蓝条之间的液态材质交叉融合：避免出现硬切闪烁，同时按当前 mini_mix 匹配外壳材质
            let island_alpha = (1. - s.morph.strip_mix).clamp(0., 1.) as f32;
            if island_alpha > 0.004 {
                let mut island_surface = surface;
                let is_mini_shell = s.morph.mini_mix > 0.5;
                island_surface.mini = is_mini_shell;
                island_surface.compact = if is_mini_shell {
                    s.mini_capsule
                } else {
                    s.classic_capsule
                };
                self.clip(shape, radius, island_alpha);
                self.material_surface_impl(
                    shape,
                    radius,
                    island_surface,
                    curve.as_ref(),
                    shell_ctx,
                );
                self.canvas.pop_layer();
            }
            let strip_alpha = s.morph.strip_mix.clamp(0., 1.) as f32;
            if strip_alpha > 0.004 {
                self.clip(shape, radius, strip_alpha);
                let bar_color = 0xd8000000 | (s.tool_theme.fill & 0x00ff_ffff);
                dotisle_render::draw::fill_rounded(&mut self.canvas, vr(shape), radius, bar_color);
                if s.morph.strip_mix < 0.96 {
                    dotisle_render::draw::outline_rounded(
                        &mut self.canvas,
                        vr(shape),
                        radius,
                        0x38ffffff,
                        0.75,
                    );
                }
                self.canvas.pop_layer();
            }
        } else if morph_live && s.morph.mini_mix > 0.002 && s.morph.mini_mix < 0.998 {
            // 经典灵动岛与 Mini 岛之间的外壳材质平滑交叉融合，避免透明度和材质突变
            let classic_alpha = (1. - s.morph.mini_mix).clamp(0., 1.) as f32;
            let mini_alpha = s.morph.mini_mix.clamp(0., 1.) as f32;
            if classic_alpha > 0.004 {
                let mut classic_surface = surface;
                classic_surface.mini = false;
                classic_surface.compact = s.classic_capsule;
                self.clip(shape, radius, classic_alpha);
                self.material_surface_impl(
                    shape,
                    radius,
                    classic_surface,
                    curve.as_ref(),
                    shell_ctx,
                );
                self.canvas.pop_layer();
            }
            if mini_alpha > 0.004 {
                let mut mini_surface = surface;
                mini_surface.mini = true;
                mini_surface.compact = s.mini_capsule;
                self.clip(shape, radius, mini_alpha);
                self.material_surface_impl(
                    shape,
                    radius,
                    mini_surface,
                    curve.as_ref(),
                    shell_ctx,
                );
                self.canvas.pop_layer();
            }
        } else {
            self.material_surface_impl(
                shape,
                radius,
                surface,
                curve.as_ref(),
                shell_ctx,
            );
        }
        let satellite_palette = self.paint_palette;
        self.paint_palette = saved_palette;
        self.canvas.pop_layer();
        let (expanded_weight, compact_weight) = if morph_live {
            (s.morph.card_alpha as f64, 1.)
        } else {
            crate::motion::transition_content_weights(s.frame)
        };
        let expanded_alpha = expanded_weight * music_alpha;
        if expanded_alpha > 0.001 {
            let part = self.collect(|a| {
                let w = s.layout.card.w;
                if s.drag_active {
                    let mut neighbor = *s;
                    neighbor.panel = s.drag_panel;
                    let layer = a.collect(|a| a.expanded_view(&neighbor));
                    a.canvas.append(
                        &layer,
                        Some(Affine::translate((
                            s.swipe_offset - s.swipe_offset.signum() * w,
                            0.,
                        ))),
                    );
                }
                let layer = a.collect(|a| a.expanded_view(s));
                a.canvas.append(
                    &layer,
                    Some(Affine::translate((
                        (if s.switch_outgoing { 0. } else { s.switch_offset }) + s.swipe_offset,
                        0.,
                    ))),
                );
            });
            let switch = if s.switching && s.switch_outgoing {
                (s.switch_offset.abs() / s.layout.card.w).clamp(0., 1.)
            } else {
                0.
            };
            let settle = switch.max(if s.panel.is_none() { 1. - s.preset_enter } else { 0. });
            let scale = (base.w / s.layout.card.w).min(base.h / s.layout.card.h) * (1. - 0.02 * settle);
            let tx = base.x + (base.w - s.layout.card.w * scale) / 2.;
            let ty = base.y + (base.h - s.layout.card.h * scale) / 2.;
            if let Some(path) = &curve {
                self.canvas.push_layer(Mix::Normal, expanded_alpha as f32, Affine::IDENTITY, path);
            } else {
                self.clip(shape, radius, expanded_alpha as f32);
            }
            if card_softness > 0. {
                self.canvas.push_gaussian_layer(
                    Affine::IDENTITY,
                    &vr(shape).inflate(5., 5.),
                    card_softness,
                );
            }
            self.canvas.append(
                &part,
                Some(Affine::translate((tx, ty)) * Affine::scale(scale)),
            );
            if card_softness > 0. {
                self.canvas.pop_layer();
            }
            self.canvas.pop_layer();
        }
        let alpha = if morph_live {
            music_alpha
        } else {
            compact_weight * music_alpha
        };
        if alpha > 0.001 {
            if morph_live {
                // 双轨交叉淡化：经典胶囊与 Mini 胶囊在各自的稳定排版框内渲染，
                // 再由实时形变轮廓居中裁剪并辅以微柔焦，文字绝不被挤扁或跳行。
                let paint_track = |this: &mut Self, mut track_scene: Scene<'_>, is_mini: bool, track_alpha: f32| {
                    if track_alpha <= 0.004 {
                        return;
                    }
                    track_scene.mini = is_mini;
                    let target_w = s.layout.capsule.w.max(shape.w);
                    let target_h = crate::compact::collapsed_height(is_mini);
                    let ref_box = Rect::new(
                        shape.x + (shape.w - target_w) / 2.,
                        shape.y + (shape.h - target_h) / 2.,
                        target_w,
                        target_h,
                    );
                    track_scene.layout.capsule = ref_box;
                    track_scene.capsule_radius = target_h / 2.;
                    let part = this.collect(|a| a.compact_view(&track_scene));
                    this.clip(shape, radius, track_alpha);
                    if compact_softness > 0. {
                        this.canvas.push_gaussian_layer(
                            Affine::IDENTITY,
                            &vr(shape).inflate(5., 5.),
                            compact_softness,
                        );
                    }
                    this.canvas.append(&part, None);
                    if compact_softness > 0. {
                        this.canvas.pop_layer();
                    }
                    this.canvas.pop_layer();
                };
                paint_track(self, compact, false, (alpha as f32) * s.morph.classic_alpha);
                paint_track(self, compact, true, (alpha as f32) * s.morph.mini_alpha);
            } else {
                let part = self.collect(|a| {
                    let w = s.layout.capsule.w;
                    if s.drag_active {
                        let mut neighbor = compact;
                        neighbor.panel = s.drag_panel;
                        let layer = a.collect(|a| a.compact_view(&neighbor));
                        a.canvas.append(
                            &layer,
                            Some(Affine::translate((
                                s.swipe_offset - s.swipe_offset.signum() * w,
                                0.,
                            ))),
                        );
                    }
                    if s.switching && s.switch_outgoing {
                        let mut old = compact;
                        old.panel = s.previous_panel;
                        let layer = a.collect(|a| a.compact_view(&old));
                        a.canvas.append(
                            &layer,
                            Some(Affine::translate((
                                s.switch_offset - s.switch_direction * w + s.swipe_offset,
                                0.,
                            ))),
                        );
                    }
                    let layer = a.collect(|a| a.compact_view(&compact));
                    a.canvas.append(
                        &layer,
                        Some(Affine::translate((s.switch_offset + s.swipe_offset, 0.))),
                    );
                });
                if let Some(path) = &curve {
                    self.canvas.push_layer(Mix::Normal, alpha as f32, Affine::IDENTITY, path);
                } else {
                    self.clip(shape, radius, alpha as f32);
                }
                if compact_softness > 0. {
                    self.canvas.push_gaussian_layer(
                        Affine::IDENTITY,
                        &vr(shape).inflate(5., 5.),
                        compact_softness,
                    );
                }
                self.canvas.append(
                    &part,
                    Some(Affine::translate((
                        base.x - s.layout.capsule.x,
                        base.y - s.layout.capsule.y,
                    ))),
                );
                if compact_softness > 0. {
                    self.canvas.pop_layer();
                }
                self.canvas.pop_layer();
            }
        }
        let sat_vis = if morph_live {
            ((1. - s.morph.strip_mix) * (1. - s.morph.mini_mix) * (1. - s.morph.card_mix))
                .clamp(0., 1.) as f32
        } else if s.mini {
            0.
        } else {
            1.
        };
        if sat_vis > 0.01 && s.component_count > 1 && s.notification.is_none() && s.osd.is_none() && s.alert.is_none() {
            self.clip(s.layout.host, 0., s.background_opacity * sat_vis);
            self.paint_palette = satellite_palette;
            self.satellite(s, surface, a1_shell_active, state_accent, shadow, shadow_mul);
            self.paint_palette = saved_palette;
            self.canvas.pop_layer();
        }
        let popup_weight = if s.transient_only { 1. } else { popup_weight };
        // QA probe boundary: only popup copy below, never the island base text
        // that happens to sit under the same host.
        self.clear_text_probe();
        if let Some(n) = s.notification.filter(|_| popup_weight > 0.001) {
            // Leave decorations and body inside the rounded shell as it expands.
            let target_width = crate::banner::NOTICE_WIDTH.min(s.layout.host.w - 48.);
            let width_room = ((shape.w - target_width * 0.90) / (target_width * 0.10)).clamp(0., 1.);
            let room = (((shape.h - 48.) / 16.).clamp(0., 1.) * width_room) as f32;
            self.clip(shape, radius, popup_weight * room);
            self.notification_content(n, shape, s.expressive_dark);
            self.canvas.pop_layer();
        }
        if let Some(a) = s.alert.filter(|_| popup_weight > 0.001) {
            if a.code.is_some(){
                self.clip(shape,radius,crate::verification_code::content_alpha(shape.h, f64::from(popup_weight)));
                self.verification_content(a,crate::verification_code::layout(shape,s.layout.host.w));
            }else{
                self.clip(shape,radius,popup_weight);
                self.capsule_alert_content(a,shape);
            }
            self.canvas.pop_layer();
        }
        if let Some(n) = s.osd {
            self.clip(
                shape,
                radius,
                if s.transient_only {
                    1.
                } else {
                    s.osd_mix as f32
                },
            );
            self.osd_content(n, shape, s.expressive_dark);
            self.canvas.pop_layer();
        }
        self.canvas.pop_layer();
        // ColorOS 17 原地液体拖拽：窗口矩形与原点完全不动，只把整块画面按弹性位移
        // 与各向异性缩放包一层仿射；命中测试仍沿用原布局矩形。位移按 host 实际
        // 透明边距（横向 ~146 / 下方 112 DIP）与缩放增量反算上限，避免裁切。
        let c = s.layout.card;
        let margin_x = ((s.layout.host.w - c.w) * 0.5).max(0.);
        let margin_y = (s.layout.host.h - (c.y + c.h)).max(0.);
        let max_lag_x = (margin_x - c.w * (s.drag_scale_x - 1.).abs() * 0.5).max(0.);
        let max_lag_y = (margin_y - c.h * (s.drag_scale_y - 1.).abs() * 0.5).max(0.);
        let lag_x = if max_lag_x < 2. { 0. } else { s.drag_render_x.clamp(-max_lag_x, max_lag_x) };
        let lag_y = if max_lag_y < 2. { 0. } else { s.drag_render_y.clamp(-max_lag_y, max_lag_y) };
        if s.drag_scale_x != 1.0 || s.drag_scale_y != 1.0 || lag_x != 0. || lag_y != 0. {
            let cx = c.x + c.w * 0.5;
            let cy = c.y + c.h * 0.5;
            let old = std::mem::take(&mut self.canvas);
            let mut outer = VScene::new();
            outer.append(
                &old,
                Some(
                    Affine::translate((lag_x, lag_y))
                        * Affine::translate((cx, cy))
                        * Affine::scale_non_uniform(s.drag_scale_x, s.drag_scale_y)
                        * Affine::translate((-cx, -cy)),
                ),
            );
            self.canvas = outer;
        }
        self.lyric_halo.end_frame();
    }
    pub unsafe fn render_bottom_osd(
        &mut self,
        n: &crate::notifications::Notice,
        opacity: f64,
        offset: f64,
        surface: crate::surface::Surface,
        present: bool,
    ) -> Result<()> {
        self.canvas = VScene::new();
        self.clear_text_probe();
        let r = Rect::new(16., 12. + offset, 240., 44.);
        self.clip(Rect::new(0., 0., 272., 80.), 0., opacity as f32);
        if popup_shell_route(PopupRoute::BottomOsd, surface, true) {
            crate::popup_acrylic::paint_shell(&mut self.canvas, r, 22.);
        } else {
            self.material_surface(r, 22., surface);
        }
        self.osd_content(n, r, true);
        self.canvas.pop_layer();
        let result = self
            .gpu
            .draw(&self.canvas, self.dpi as f64 / 96., present)
            .map_err(err);

        result
    }
    /// 任务栏模式下独立的屏幕正上方弹窗渲染入口（共用 PopupMaterial 与居中排版）
    pub unsafe fn render_top_popup(
        &mut self,
        notice: Option<&crate::notifications::Notice>,
        alert: Option<&crate::capsule_alert::Alert>,
        osd: Option<&crate::notifications::Notice>,
        rect: Rect,
        radius: f64,
        opacity: f64,
        surface: crate::surface::Surface,
        present: bool,
    ) -> Result<()> {
        self.canvas = VScene::new();
        self.clear_text_probe();
        // Host bounds are derived from the real card plus shadow/entry padding;
        // clipping against the renderer surface (not a fixed 488 x 146 canvas)
        // keeps tall hydration/quota cards and their shadow intact.
        let scale = (self.dpi as f64 / 96.).max(0.01);
        let host = Rect::new(0., 0., self.width as f64 / scale, self.height as f64 / scale);
        self.clip(host, 0., opacity as f32);
        let content = notice.is_some() || alert.is_some() || osd.is_some();
        let use_a2_popup_shell = popup_shell_route(PopupRoute::TopPopup, surface, content);
        if use_a2_popup_shell {
            crate::popup_acrylic::paint_shell(&mut self.canvas, rect, radius);
        } else {
            self.canvas.draw_blurred_rounded_rect(
                Affine::translate((0., 5.)),
                vr(rect),
                color(0x38000000),
                radius,
                22. / 3.,
            );
            self.material_surface(rect, radius, surface);
        }
        if let Some(n) = notice {
            self.clip(rect, radius, 1.);
            self.notification_content(n, rect, true);
            self.canvas.pop_layer();
        } else if let Some(a) = alert {
            self.clip(rect, radius, 1.);
            if a.code.is_some() {
                self.verification_content(a, crate::verification_code::in_card(rect));
            } else {
                self.capsule_alert_content(a, rect);
            }
            self.canvas.pop_layer();
        } else if let Some(n) = osd {
            self.clip(rect, radius, 1.);
            self.osd_content(n, rect, true);
            self.canvas.pop_layer();
        }
        self.canvas.pop_layer();
        self.gpu
            .draw(&self.canvas, self.dpi as f64 / 96., present)
            .map_err(err)
    }
    pub fn resize(&mut self, width: u32, height: u32, dpi: f32) {
        self.gpu.resize(width, height);
        self.width = width;
        self.height = height;
        self.dpi = dpi;
    }
    pub fn wait_idle(&self) {
        self.gpu.wait_idle();
    }
    pub fn colors_moving(&self, now: f64) -> bool {
        self.color_motion.moving(now)
    }
    pub unsafe fn snapshot(
        &self,
        path: &Path,
    ) -> std::result::Result<(), Box<dyn std::error::Error>> {
        self.gpu.snapshot(path)
    }
    /// The takeover window cannot rebuild Material roles, so the app hands it the window-sized
    /// material plus the roles, geometry and font that painted the island card.
    pub unsafe fn capture_update_appearance(
        &mut self,
        s: &Scene<'_>,
        directory: &Path,
        window: (i32, i32, i32, i32),
        job: &str,
    ) -> std::result::Result<(), Box<dyn std::error::Error>> {
        self.text.set_family(s.font_family);
        self.prepare_dynamic(s);
        self.canvas = VScene::new();
        let saved_palette = self.paint_palette;
        self.canvas.draw_blurred_rounded_rect(
            Affine::translate((0., 5.)),
            vr(s.layout.card),
            color(0x38000000),
            s.radius,
            22. / 3.,
        );
        let mut surface = Self::surface_spec(s);
        let immersion = lyric_core::music_layout::immersion_amount(
            s.music_layout,
            s.music_mix,
            s.custom_geometry.is_some(),
        );
        if s.panel.is_none()
            && s.notification.is_none()
            && s.osd.is_none() && s.alert.is_none()
            && immersion > 0.
            && !s.dynamic_high_contrast
        {
            surface.material = Material::SmokedCrystal;
            surface.cover_background = s.expanded_cover_background;
            surface.cover_overlay = s.cover_overlay;
            surface.card_frost = surface.card_frost + (64. - surface.card_frost) * immersion;
            surface.card_opacity = surface.card_opacity + (62. - surface.card_opacity) * immersion;
        }
        surface.cover_overlay = false;
        surface.card_opacity = 0.;
        surface.cover_background = true;
        if let Some(r) = self.dynamic_resolved {
            self.paint_palette.background = r.roles.surface_container;
        }
        self.material_surface(s.layout.card, s.radius, surface);
        self.paint_palette = saved_palette;
        self.gpu.draw(&self.canvas, self.dpi as f64 / 96., false)?;
        std::fs::create_dir_all(directory)?;
        self.gpu.snapshot(&directory.join("background.png"))?;
        let c = self.m3(s);
        let hex = |value: u32| format!("#{:06x}", value & 0xffffff);
        let exported = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_millis() as u64;
        let appearance = serde_json::json!({"version":1,"jobId":job,"exportedAtMs":exported,
            "scale":self.dpi as f64/96.,"window":{"x":window.0,"y":window.1,"width":window.2,"height":window.3},
            "card":{"x":s.layout.card.x,"y":s.layout.card.y,"width":s.layout.card.w,"height":s.layout.card.h},
            "radius":s.radius,"fontFamily":s.font_family,"animate":true,"timeMs":0.,
            "roles":{"primary":hex(c.primary),"onPrimary":hex(c.on_primary),"onSurface":hex(c.on_surface),"onSurfaceVariant":hex(c.on_surface_variant),"outline":hex(c.outline)}});
        std::fs::write(
            directory.join("appearance.json"),
            serde_json::to_vec_pretty(&appearance)?,
        )?;
        Ok(())
    }
    pub unsafe fn verify_font(&mut self) -> Result<serde_json::Value> {
        let samples = [
            "晚风轻轻，音乐刚好 DotIsle 0123456789 译",
            "景色は移ろい瞬く間に変わる",
            "ひらがな カタカナ 日本語 한국어",
        ];
        Ok(
            serde_json::json!({"renderer":"Vello + Parley","family":"Noto Sans SC","lineSpacing":self.body_line_spacing,"baseline":self.body_baseline,"samples":samples.map(|s|serde_json::json!({"text":s,"width":self.text.measure(s,16.,false)}))}),
        )
    }
    pub unsafe fn icon_bounds(&self) -> Result<serde_json::Value> {
        Ok(serde_json::json!({"renderer":"Vello paths","transportSize":24,"secondarySize":16}))
    }
}
fn time(s: f64) -> String {
    let s = s.max(0.) as u64;
    format!("{:02}:{:02}", s / 60, s % 60)
}
const RIPPLE_MS: f64 = 820.;
const RIPPLE_DELAY_MS: f64 = 135.;
fn cover_wave(width: f64, height: f64, cover: Rect, age: f64) -> Option<((f64, f64), f64, f64)> {
    let phase = age / (RIPPLE_MS - RIPPLE_DELAY_MS);
    if !(0.0..1.0).contains(&phase) { return None; }
    let (cx, cy, start) = if cover.w > 0. && cover.h > 0. {
        (cover.x + cover.w * 0.5, cover.y + cover.h * 0.5, cover.w.min(cover.h) * 0.5)
    } else {
        (width * 0.5, height * 0.5, 12.)
    };
    let reach = cx.max(width - cx).hypot(cy.max(height - cy));
    let radius = start + (reach - start) * phase * (1.4 - 0.4 * phase);
    let opacity = (phase / 0.09).min(1.) * (1. - phase * phase);
    Some(((cx, cy), radius, opacity))
}

#[derive(Clone, Copy)]
struct LightFieldCtx {
    time_ms: f64,
    reveal: f64,
    cursor_pos: Option<(f64, f64)>,
    oled_rim: bool,
    white_safe: bool,
}
impl Default for LightFieldCtx {
    fn default() -> Self {
        Self {
            time_ms: 0.,
            reveal: 1.,
            cursor_pos: None,
            oled_rim: true,
            white_safe: false,
        }
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Material {
    /// 玄墨水晶：5.5.5 的深色烟熏水晶外观，新默认材质。
    SmokedCrystal,
    /// 耀光玻璃：5.5.2 恢复的垂直纵深冰雾玻璃外观。
    LightField,
    /// 亚克力：5.5.2 恢复的天光散射 + 氛围辉光外观（独立键，避免与旧 Acrylic 混淆）。
    AcrylicClassic,
}
impl Material {
    /// Both capsule modes open the same card and use the same material preference.
    pub fn expanded(settings: &serde_json::Value, _mini: bool) -> Self {
        Self::from_setting(settings["IslandMaterial"].as_str().unwrap_or("SmokedCrystal"))
    }
    /// Accepts the three persisted keys plus the retired identifiers:
    /// `Acrylic` was the 5.5.5 default and still means the smoked crystal look;
    /// `Glass` is the first-generation name for LightField; every LiquidGlass
    /// alias maps to the restored classic acrylic, never to a Liquid Glass
    /// renderer. Empty and unknown values fall back to the new default.
    pub fn from_setting(value: &str) -> Self {
        let canonical = value
            .trim()
            .to_ascii_lowercase()
            .replace(['_', ' ', '-'], "");
        match canonical.as_str() {
            "lightfield" | "glass" => Self::LightField,
            "acrylicclassic" | "liquidglass" => Self::AcrylicClassic,
            _ => Self::SmokedCrystal,
        }
    }
}
#[derive(Clone, PartialEq)]
pub struct MaterialTheme {
    pub roles: Option<dotisle_domain::dynamic_color::Roles>,
    pub material: Material,
    pub cover_background: bool,
    pub palette: crate::cover_color::CoverPalette,
    pub cover: Option<ImageData>,
    /// Actual Windows high-contrast setting at the time this hint/popup theme
    /// was handed to a host. Hosts copy it into their Surface so the island,
    /// bottom OSD and top popup entry points cannot disagree.
    pub high_contrast: bool,
}
impl MaterialTheme {
    pub fn new(material: Material, cover_background: bool) -> Self {
        Self {
            roles: None,
            material,
            cover_background,
            palette: Default::default(),
            cover: None,
            high_contrast: false,
        }
    }
}
#[derive(Clone, Copy)]
pub struct Scene<'a> {
    pub agent: &'a crate::agent_island::View,
    pub background_opacity: f32,
    pub alert:Option<&'a crate::capsule_alert::Alert>,
    pub alert_rect:Rect,pub alert_radius:f64,pub alert_mix:f64,
    pub glow: crate::island_glow::Frame,
    pub transient_only: bool,
    pub custom_geometry: Option<lyric_core::music_layout::MusicGeometry>,
    pub play_shape: f64,
    pub capsule_radius: f64,
    pub update_phase: &'a str,
    pub feedback: [f32; 64],
    pub dynamic_source: &'a str,
    pub dynamic_system_seed: Option<u32>,
    pub dynamic_custom_seed: u32,
    pub dynamic_high_contrast: bool,
    pub font_family: &'a str,
    pub timer_mono: bool,
    pub hidden_edge: bool,
    pub morph: crate::morph_transition::MorphPresentation,
    pub expressive_dark: bool,
    pub mini: bool,
    pub mini_light_field: bool,
    pub classic_capsule: Material,
    pub mini_capsule: Material,
    pub mini_ink: u32,
    pub mini_outline: u32,
    /// Hides the expanded card's 译 button in painting and in hit testing together.
    pub translation_button: bool,
    pub translation_enabled: bool,
    pub translation_tooltip: bool,
    pub volume_level: Option<u8>,
    pub volume_muted: bool,
    pub audio_device: Option<&'a str>,
    pub music_source: &'a str,
    pub music_console_lyrics: bool,
    /// True only when the playing track comes from a verified player whose badge is real.
    pub source_badge: bool,
    /// 当前占用播放器的应用图标；有值时右上角角标直接显示它。
    pub music_source_icon: Option<&'a ImageData>,
    pub tool_theme: crate::theme_accent::Accent,
    pub drag_panel: Option<&'a crate::activities::Panel>,
    pub drag_active: bool,
    /// ColorOS 17 拖拽拉伸缩放（默认 1.0；按中心仿射包一层 canvas）。
    pub drag_scale_x: f64,
    pub drag_scale_y: f64,
    /// 拖拽视觉拖尾（DIP）。窗口本身严格跟手，此偏移只进入画面仿射并在
    /// `paint_scene` 内按 24px host 边距二次钳制。
    pub drag_render_x: f64,
    pub drag_render_y: f64,
    pub switch_outgoing: bool,
    pub switch_direction: f64,
    pub panel: Option<&'a crate::activities::Panel>,
    pub previous_panel: Option<&'a crate::activities::Panel>,
    pub resident: &'a crate::resident::View,
    pub component_count: usize,
    pub auxiliary_update_progress: f64,
    pub auxiliary_update_completed: bool,
    pub auxiliary_kind: u8,
    pub auxiliary_timer: Option<(f64, f64)>,
    pub auxiliary_running: bool,
    pub auxiliary_elapsed: f64,
    pub switching: bool,
    pub switch_offset: f64,
    pub preset_enter: f64,
    pub swipe_offset: f64,
    pub todo_scroll: f64,
    pub todo_work: &'a crate::island_work::TodoSurfaceState,
    pub todos: &'a [crate::todos::Todo],
    pub music_queue: &'a crate::island_work::MusicQueue,
    pub music_queue_open: bool,
    pub material: Material,
    pub popup_material: Material,
    pub lyric_cover_color: bool,
    pub cover_background: bool,
    pub expanded_cover_background: bool,
    pub cover_overlay: bool,
    pub demo: bool,
    pub animate: bool,
    pub acrylic_card_frost: f64,
    pub acrylic_card_opacity: f64,
    pub acrylic_capsule_frost: f64,
    pub acrylic_capsule_opacity: f64,
    pub notification: Option<&'a crate::notifications::Notice>,
    pub notification_rect: Rect,
    pub notification_radius: f64,
    pub notification_mix: f64,
    pub osd: Option<&'a crate::notifications::Notice>,
    pub osd_rect: Rect,
    pub osd_radius: f64,
    pub osd_mix: f64,
    pub layout: Layout,
    pub frame: Frame,
    pub radius: f64,
    pub resizing: bool,
    pub time_ms: f64,
    pub previous_context: &'a str,
    pub next_context: &'a str,
    pub controls_opacity: f64,
    pub lyric: &'a str,
    pub previous_lyric: &'a str,
    pub compact_secondary: &'a str,
    pub compact_translation: crate::lyric_presentation::TranslationFrame<'a>,
    pub card_translation: crate::lyric_presentation::TranslationFrame<'a>,
    pub has_lyric: bool,
    pub lyric_age_ms: f64,
    pub secondary: &'a str,
    pub title: &'a str,
    pub artist: &'a str,
    pub playing: bool,
    pub highlight: f64,
    /// The player reports a live timeline but cannot be seeked; the card offers an enable flow.
    pub seek_offer: bool,
    /// The offer is expanded into a clear restart/cancel decision.
    pub seek_confirm: bool,
    pub progress: f64,
    pub elapsed: f64,
    pub duration: f64,
    pub font_size: f64,
    pub music_layout: crate::layout::MusicLayout,
    pub music_mix: f64,
    pub text_color: u32,
    pub component_color: u32,
    pub progress_color: u32,
    /// Seekable playback bars share these with the control centre; passive bars ignore them.
    pub progress_bar: dotisle_render::progress::BarStyle,
    pub progress_thumb: dotisle_render::progress::ThumbStyle,
    pub progress_thumb_spin: bool,
    pub progress_glow: bool,
    pub lyric_glow: bool,
    pub transport_theme: dotisle_render::transport::TransportTheme,
    pub hover: i32,
    pub pressed: i32,
    pub opacity: f32,
    pub transparent: bool,
    pub floating: bool,
    pub a1_music: bool,
    pub practice_move: bool,
    pub favorite_enabled: bool,
    pub has_track: bool,
    pub layout_scale: f64,
    pub activity_scales: [f64; 3],
    pub activity_opacity: f64,
    pub cover_opacity: f64,
    pub cover_age_ms: f64,
    pub track_age_ms: f64,
    pub outgoing_opacity: f64,
    pub outgoing_y: f64,
    pub taskbar_transparent: bool,
    pub taskbar_light: bool,
    pub taskbar_hovered: bool,
    /// 当前窗口内逻辑指针坐标，用于 ColorOS 17 Z2 随指弥散光与 Z6 近场 1px 光学边。
    pub cursor_pos: Option<(f64, f64)>,
}

/// Lyric highlighting follows its own preference, independently of surface tint.
pub(crate) fn cover_scenes<'a>(
    s: &Scene<'a>,
    palette: Option<crate::cover_color::CoverPalette>,
) -> (Scene<'a>, Scene<'a>) {
    let mut expanded = *s;
    let mut compact = *s;
    // The lyric effect belongs only to the expanded music card.
    compact.lyric_glow = false;
    if let Some(palette) = palette {
        let accent = 0xff000000 | palette.accent;
        // 尊重用户在设置中的动态色彩开关，曜光玻璃通过表面基底保持纯净，同时允许专辑色点缀控件强调与歌词高亮
        if s.expanded_cover_background {
            expanded.component_color = accent;
        }
        if s.cover_background {
            compact.component_color = accent;
        }
        if s.lyric_cover_color {
            expanded.progress_color = accent;
            compact.progress_color = accent;
        }
    }
    (expanded, compact)
}

include!("expressive.rs");

include!("a1_panels.rs");

include!("dynamic_painter.rs");

fn playback_look(component: u32) -> dotisle_render::progress::Look {
    let brightness = (0.2126 * ((component >> 16) & 255) as f64
        + 0.7152 * ((component >> 8) & 255) as f64
        + 0.0722 * (component & 255) as f64) / 255.;
    let lift = (0.58 - brightness).max(0.) / (1. - brightness).max(0.01);
    let accent = mix_rgb(component, 0xffffff, lift);
    dotisle_render::progress::Look {
        fg: 0xff000000 | accent,
        track: 0x29000000 | mix_rgb(accent, 0xffffff, 0.40),
        dot: 0xb8000000 | accent,
    }
}

fn paint_cover_bloom(canvas: &mut VScene, cover: Rect, age_ms: f64, opacity: f64) {
    if !(0.0..820.).contains(&age_ms) || age_ms == 0. || opacity <= 0. {
        return;
    }
    let attack = (age_ms / 125.).min(1.);
    let decay = ((age_ms - 125.) / 695.).max(0.);
    let smooth = |value: f64| value * value * (3. - 2. * value);
    let intensity = opacity * smooth(attack) * (1. - smooth(decay));
    let drift = 1. - (1. - decay).powi(2);
    let center = (cover.x + cover.w * 0.5 + 87. * drift, cover.y + cover.h * 0.5 + 48. * drift);
    let radius = 38. + 55. * attack + 41. * drift;
    let white = |amount: f64| color((((amount * intensity * 255.).round() as u32) << 24) | 0xffffff);
    let bloom = Gradient::new_radial(center, radius as f32).with_stops([
        (0.0, white(0.47)), (0.35, white(0.31)), (0.70, white(0.09)), (1., white(0.))
    ]);
    canvas.fill(Fill::NonZero, Affine::IDENTITY, &bloom, None, &Circle::new(center, radius));
}

fn paint_playback_progress(canvas: &mut VScene, track: Rect, fraction: f64, phase: f64, thumb_size: f64,
    wave: f64, spin: f64, look: dotisle_render::progress::Look, bar: dotisle_render::progress::BarStyle,
    thumb: dotisle_render::progress::ThumbStyle, glow: bool, light_field: bool, progress_active: bool, scrub_pressed: bool) {
    let accent = look.fg & 0xffffff;
    let fraction = fraction.clamp(0., 1.);
    let played = track.w * fraction;
    let use_comet = light_field
        && bar == dotisle_render::progress::BarStyle::Normal
        && thumb == dotisle_render::progress::ThumbStyle::None;
    if use_comet {
        let ky = track.y + track.h * 0.5;
        let kx = track.x + played;
        let highlight = mix_rgb(accent, 0xffffff, 0.42);

        let rail_h = if bar == dotisle_render::progress::BarStyle::Thin { 2. } else { 4.8 };
        let rail_rect = RoundedRect::from_rect(
            vr(Rect::new(track.x, ky - rail_h * 0.5, track.w, rail_h)),
            rail_h * 0.5,
        );
        canvas.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            color(if progress_active { 0x36000000 | (look.track & 0xffffff) } else { look.track }),
            None,
            &rail_rect,
        );

        if played > 0.8 {
            let breathe = 0.90 + (0.10 + 0.05 * (phase * 4.3982).sin()) * wave.clamp(0., 1.);
            let pulse = if scrub_pressed { 1.35 } else if progress_active { 1.18 } else { 1.0 };
            let g = breathe * pulse;

            let bar_h = rail_h + if progress_active || scrub_pressed { 0.8 } else { 0.2 };
            let bar_rect = RoundedRect::from_rect(
                vr(Rect::new(track.x, ky - bar_h * 0.5, played, bar_h)),
                bar_h * 0.5,
            );
            let bar_grad = Gradient::new_linear((track.x, ky), (kx, ky)).with_stops([
                (0.00, color(0xc0000000 | accent)),
                (0.70, color(look.fg)),
                (1.00, color(0xff000000 | highlight)),
            ]);
            canvas.fill(Fill::NonZero, Affine::IDENTITY, &bar_grad, None, &bar_rect);

            if glow && played > 2.0 {
                let mist_rx = (40. * g).min(played * 0.60 + 3.);
                let mist_cx = kx - mist_rx * 0.62;
                let mist_ry = (14.0 * g).min(mist_rx * 0.55);
                let mist_xf = Affine::translate((mist_cx, ky))
                    * Affine::scale_non_uniform(1.0, mist_ry / mist_rx);
                let mist_a = ((0.46 * g).clamp(0., 0.55) * 255.).round() as u32;
                let mist_mid = ((0.19 * g).clamp(0., 0.28) * 255.).round() as u32;
                let mist_grad = Gradient::new_radial((0., 0.), mist_rx as f32).with_stops([
                    (0.00, color((mist_a << 24) | accent)),
                    (0.45, color((mist_mid << 24) | accent)),
                    (0.78, color(((mist_mid / 5) << 24) | accent)),
                    (1.00, color(accent)),
                ]);
                canvas.fill(Fill::NonZero, mist_xf, &mist_grad, None, &Circle::new((0., 0.), mist_rx));

                let core_rx = 0.52 * mist_rx;
                let core_ry = 0.55 * mist_ry;
                let core_xf = Affine::translate((kx - core_rx * 0.68, ky))
                    * Affine::scale_non_uniform(1.0, core_ry / core_rx);
                let core_grad = Gradient::new_radial((0., 0.), core_rx as f32).with_stops([
                    (0.00, color(0xeb000000 | highlight)),
                    (0.55, color(0x7a000000 | accent)),
                    (1.00, color(accent)),
                ]);
                canvas.fill(Fill::NonZero, core_xf, &core_grad, None, &Circle::new((0., 0.), core_rx));
            }
        }
        return;
    }
    if glow && played > 0.5 {
        let y = track.y + (track.h - 5.6) / 2.;
        canvas.draw_blurred_rounded_rect(Affine::IDENTITY, vr(Rect::new(track.x, y, played, 5.6)),
            color(0x52000000 | accent), 2.8, 5.);
    }
    dotisle_render::progress::draw(canvas, vr(track), fraction, phase, 0.7, thumb_size, wave, spin, look, bar, thumb);
    if light_field && (progress_active || scrub_pressed) {
        let ky = track.y + track.h / 2.;
        let kx = track.x + played;
        let hr = if scrub_pressed { 12. } else { 9. };
        let halo = Gradient::new_radial((kx, ky), hr as f32).with_stops([
            (0.0, color(0x46000000 | accent)),
            (0.6, color(0x18000000 | accent)),
            (1.0, color(accent)),
        ]);
        canvas.fill(Fill::NonZero, Affine::IDENTITY, &halo, None, &Circle::new((kx, ky), hr));
    }
}

// Start with the circular quarter-arc's two cubic halves and ease into the G2
// contour. Matching endpoints/tangents keeps the opening morph interruption-free.
fn expanded_card_path(r: Rect, radius: f64, reveal: f64) -> BezPath {
    let t = reveal.clamp(0., 1.);
    let t = t*t*(3.-2.*t);
    let lerp = |a: f64, b: f64| a+(b-a)*t;
    let k = 4./3. * (std::f64::consts::PI / 16.).tan();
    let diagonal = std::f64::consts::FRAC_1_SQRT_2;
    let mid = lerp(1.-diagonal, 0.20);
    let outer = lerp(1.-k, 0.62);
    let inner_x = lerp(1.-diagonal+k*diagonal, 0.40);
    let inner_y = lerp(1.-diagonal-k*diagonal, 0.);
    let a = (radius * lerp(1., 1.22)).max(0.).min(r.w/2.).min(r.h/2.);
    let right = r.x+r.w;
    let bottom = r.y+r.h;
    let corner = |p: &mut BezPath, cx, cy, xx: f64, xy: f64, yx: f64, yy: f64| {
        let point = |x, y| (cx+(xx*x+yx*y)*a, cy+(xy*x+yy*y)*a);
        p.curve_to(point(outer,0.), point(inner_x,inner_y), point(mid,mid));
        p.curve_to(point(inner_y,inner_x), point(0.,outer), point(0.,1.));
    };
    let mut path = BezPath::new();
    path.move_to((right-a,r.y));
    corner(&mut path,right,r.y,-1.,0.,0.,1.);
    path.line_to((right,bottom-a));
    corner(&mut path,right,bottom,0.,-1.,-1.,0.);
    path.line_to((r.x+a,bottom));
    corner(&mut path,r.x,bottom,1.,0.,0.,-1.);
    path.line_to((r.x,r.y+a));
    corner(&mut path,r.x,r.y,0.,1.,1.,0.);
    path.close_path();
    path
}

#[inline]
fn active_cover_frost(amount: f64, card_frost: f64, capsule_frost: f64) -> f64 {
    (if amount >= 0.5 { card_frost } else { capsule_frost }).clamp(0., 100.)
}

#[inline]
fn acrylic_cover_sigma(target_frost: f64, max_side: u32) -> f32 {
    if target_frost < 0.5 {
        0.0
    } else {
        (14.0 * (target_frost as f32 / 100.0).powf(1.55) * (max_side.max(1) as f32 / 192.0)).max(0.35)
    }
}

/// ColorOS 17 深色烟熏水晶光学公式：`saturate(2.35) * brightness(0.58)`。
#[inline]
fn tone_acrylic_cover_channel(lum: f32, v: f32) -> u8 {
    let sat = lum + (v - lum) * dotisle_render::tokens::cos17::BACKDROP_SATURATE;
    let tone = (sat * dotisle_render::tokens::cos17::BACKDROP_BRIGHTNESS).clamp(0., 1.);
    (tone * 255.).round() as u8
}

/// 清洗音频设备名称：去除括号里的驱动后缀（如 `扬声器 (Realtek(R) Audio)` -> `扬声器`）。
fn clean_audio_device_name(raw: &str) -> &str {
    let trimmed = raw.trim();
    if let Some(idx) = trimmed.find(['(', '（']) {
        let prefix = trimmed[..idx].trim();
        if !prefix.is_empty() {
            return prefix;
        }
    }
    trimmed
}

/// 返回 A2 弹窗统一标准左侧 `40×40 DIP` 图标容器矩形（§5.1 三线对齐：x+16）。
#[inline]
fn hydration_icon_tile(r: Rect) -> Rect {
    Rect::new(
        r.x + dotisle_render::tokens::A2_PAD,
        r.y + (r.h - dotisle_render::tokens::A2_ICON_SIZE) / 2.,
        dotisle_render::tokens::A2_ICON_SIZE,
        dotisle_render::tokens::A2_ICON_SIZE,
    )
}

/// 返回 A2 弹窗标题与内容统一左起线（§5.1 三线对齐：x+68）。
#[inline]
fn hydration_text_x(r: Rect) -> f64 {
    r.x + dotisle_render::tokens::A2_TITLE_OFFSET_X
}

#[cfg(test)]
mod acrylic_cover_tests {
    use super::*;

    #[test]
    fn playback_tints_the_rail_and_thumb_and_lifts_dark_accents() {
        let warm = playback_look(0xfff9b5a2);
        let cool = playback_look(0xffa9e6cd);
        assert_eq!(warm.fg, 0xfff9b5a2);
        assert_ne!(warm.track, cool.track);
        assert_ne!(warm.dot, cool.dot);
        assert_eq!(warm.dot & 0xffffff, warm.fg & 0xffffff);
        assert_eq!(playback_look(0xffffffff).fg, 0xffffffff);
        assert!(playback_look(0xff000000).fg & 0xff >= 140);
    }

    #[test]
    fn cover_wave_expands_from_the_custom_cover_and_fades() {
        let wave = |age| cover_wave(404., 168., Rect::new(200., 16., 50., 50.), age);
        assert!(wave(-1.).is_none());
        let mut previous = 0.;
        for age in [0., 80., 240., 420., 680.] {
            let (center, radius, _) = wave(age).unwrap();
            assert_eq!(center, (225., 41.));
            assert!(radius > previous);
            previous = radius;
        }
        assert!(previous > 250.);
        assert!(wave(680.).unwrap().2 < 0.02);
        assert!(wave(685.).is_none());
    }

    #[test]
    fn acrylic_cover_frost_is_zero_at_zero_and_independent_of_source_resolution() {
        assert_eq!(acrylic_cover_sigma(0., 64), 0.0);
        assert_eq!(acrylic_cover_sigma(0.4, 512), 0.0);
        let s64 = acrylic_cover_sigma(40., 64) / 64.0;
        let s128 = acrylic_cover_sigma(40., 128) / 128.0;
        let s192 = acrylic_cover_sigma(40., 192) / 192.0;
        assert!((s64 - s128).abs() < 1e-4 && (s128 - s192).abs() < 1e-4);
        assert!(acrylic_cover_sigma(80., 192) > acrylic_cover_sigma(40., 192));
        assert!(acrylic_cover_sigma(40., 192) > acrylic_cover_sigma(10., 192));
    }

    #[test]
    fn acrylic_cover_uses_capsule_frost_when_collapsed_and_card_frost_when_expanded() {
        assert_eq!(active_cover_frost(0.0, 95.0, 25.0), 25.0);
        assert_eq!(active_cover_frost(0.49, 95.0, 25.0), 25.0);
        assert_eq!(active_cover_frost(0.50, 95.0, 25.0), 95.0);
        assert_eq!(active_cover_frost(1.0, 95.0, 25.0), 95.0);
        assert_eq!(active_cover_frost(1.0, 140.0, -5.0), 100.0);
        assert_eq!(active_cover_frost(0.0, 95.0, -5.0), 0.0);
    }

    #[test]
    fn acrylic_cover_tone_preserves_midtones_and_caps_pure_white_for_contrast() {
        let mid = tone_acrylic_cover_channel(0.5, 0.5);
        let white = tone_acrylic_cover_channel(1.0, 1.0);
        // ColorOS 17 烟熏水晶公式：saturate(2.35) * brightness(0.58)
        // 0.5 * 0.58 * 255 = 74；1.0 * 0.58 * 255 = 148（确保白底压暗至高对比范围）
        assert!((70..=78).contains(&mid), "midtone unexpectedly crushed/blown: {mid}");
        assert!(white <= 155, "pure white exceeds smoked crystal contrast cap: {white}");
        assert!(white > mid);
        // 饱和度拉升验证：彩度高于亮度时通道保持鲜活染色透光
        let vivid = tone_acrylic_cover_channel(0.35, 0.85);
        assert!(vivid > white - 20, "saturated channel should stay vivid: {vivid}");
    }
}

#[cfg(test)]
mod a2_popup_material_tests {
    use super::*;
    use crate::surface::Surface;

    #[test]
    fn notification_handoff_keeps_outgoing_and_incoming_text_apart() {
        assert_eq!(popup_content_weights(0.), (1., 0.));
        assert_eq!(popup_content_weights(1.), (0., 1.));
        for step in 0..=100 {
            let (base, popup) = popup_content_weights(f64::from(step) / 100.);
            assert!(base == 0. || popup == 0.);
        }
    }

    #[test]
    fn a1_shell_route_is_smoked_crystal_only_and_excludes_taskbar_and_popups() {
        let a = Material::AcrylicClassic;
        let s = Material::SmokedCrystal;
        let l = Material::LightField;
        assert!(!a1_shell_route(false, true, false, 0., s, s));
        assert!(a1_shell_route(false, false, false, 0., s, a));
        assert!(a1_shell_route(false, false, false, 1., l, s));
        assert!(!a1_shell_route(false, false, false, 0., a, s));
        assert!(!a1_shell_route(false, false, false, 1., s, l));
        assert!(a1_shell_route(false, false, false, 0., s, a));
        assert!(!a1_shell_route(false, false, false, 1., a, a));
        assert!(!a1_shell_route(false, false, true, 1., s, s));
        assert!(!a1_shell_route(true, false, false, 1., s, s));
    }

    #[test]
    fn from_setting_accepts_the_three_material_keys_and_migrates_retired_names() {
        assert_eq!(Material::from_setting("SmokedCrystal"), Material::SmokedCrystal);
        assert_eq!(Material::from_setting("LightField"), Material::LightField);
        assert_eq!(Material::from_setting("AcrylicClassic"), Material::AcrylicClassic);
        // 5.5.5 的旧 Acrylic 值 = 当前烟熏水晶外观，升级后必须保持原样。
        assert_eq!(Material::from_setting("Acrylic"), Material::SmokedCrystal);
        assert_eq!(Material::from_setting("Glass"), Material::LightField);
        assert_eq!(Material::from_setting("LiquidGlass"), Material::AcrylicClassic);
        assert_eq!(Material::from_setting("liquid_glass"), Material::AcrylicClassic);
        assert_eq!(Material::from_setting(""), Material::SmokedCrystal);
        assert_eq!(Material::from_setting("unknown"), Material::SmokedCrystal);
    }

    #[test]
    fn pure_material_selections_stay_on_their_own_shell_pipeline_through_morph() {
        // The blended weight only decides between the two base pipelines; a single
        // material choice must never flip to the other one mid-transition.
        for reveal in [0., 0.25, 0.5, 0.75, 1.] {
            let smoked = Surface { material: Material::SmokedCrystal, compact: Material::SmokedCrystal, reveal, ..Surface::expanded(Material::SmokedCrystal, true) };
            let acrylic = Surface { material: Material::AcrylicClassic, compact: Material::AcrylicClassic, reveal, ..Surface::expanded(Material::AcrylicClassic, true) };
            let glass = Surface { material: Material::LightField, compact: Material::LightField, reveal, ..Surface::expanded(Material::LightField, true) };
            assert!(surface_uses_smoked_crystal(&smoked), "smoked flipped at reveal {reveal}");
            assert!(!surface_uses_smoked_crystal(&acrylic), "acrylic flipped at reveal {reveal}");
            assert!(!surface_uses_smoked_crystal(&glass), "glass flipped at reveal {reveal}");
        }
    }

    #[test]
    fn every_popup_route_uses_the_surface_high_contrast_state() {
        for route in [PopupRoute::Island, PopupRoute::BottomOsd, PopupRoute::TopPopup] {
            for material in [Material::SmokedCrystal, Material::LightField, Material::AcrylicClassic] {
                let normal = Surface::expanded(material, false);
                let accessible = normal.with_high_contrast(true);
                let expected = material == Material::SmokedCrystal;
                assert_eq!(
                    popup_shell_route(route, normal, true),
                    expected,
                    "{route:?} normal {material:?}"
                );
                assert!(
                    !popup_shell_route(route, accessible, true),
                    "{route:?} must keep the accessibility fallback in high contrast ({material:?})"
                );
            }
            let empty = Surface::expanded(Material::SmokedCrystal, false);
            if matches!(route, PopupRoute::Island | PopupRoute::TopPopup) {
                assert!(!popup_shell_route(route, empty, false), "{route:?} without content");
            } else {
                // The bottom OSD entry point always paints a hint when invoked.
                assert!(popup_shell_route(route, empty, false));
            }
        }
    }
}

#[cfg(test)]
mod review_fix_tests {
    use super::*;

    #[test]
    fn paint_safe_radius_never_paints_a_square_shell() {
        let pill = Rect::new(0., 0., 300., 40.);
        assert_eq!(paint_safe_radius(0., pill), 20.);
        assert_eq!(paint_safe_radius(-1., pill), 20.);
        assert_eq!(paint_safe_radius(f64::NAN, pill), 20.);
        assert_eq!(paint_safe_radius(0.49, pill), 20.);
        // Real radii pass through untouched; a degenerate shape has no arc.
        assert_eq!(paint_safe_radius(8., pill), 8.);
        assert_eq!(paint_safe_radius(24., Rect::new(0., 0., 404., 168.)), 24.);
        assert_eq!(paint_safe_radius(0., Rect::new(0., 0., 0., 0.)), 0.);
    }

    #[test]
    fn hydration_tile_and_text_origin_use_unified_a2_alignment() {
        let card = Rect::new(24., 18., 404., 92.);
        let tile = hydration_icon_tile(card);
        assert_eq!((tile.x, tile.y, tile.w, tile.h), (42., 41., 46., 46.));
        assert_eq!(hydration_text_x(card), tile.x + tile.w + 14.);
    }

    #[test]
    fn hydration_shared_water_layout_stays_intact() {
        let layout = crate::capsule_alert::WaterLayout::in_card(Rect::new(0., 0., 404., 92.))
            .expect("404x92 hydration card must produce WaterLayout");
        assert_eq!((layout.later.w, layout.later.h), (0., 0.));
        assert_eq!((layout.record.x, layout.record.y, layout.record.w, layout.record.h), (298., 29., 88., 34.));
    }

    #[test]
    fn taskbar_widget_buttons_keep_three_non_overlapping_hit_targets() {
        let btns = crate::layout::taskbar_widget_buttons(Rect::new(40., 289., 340., 38.));
        assert_eq!(btns.len(), 3);
        assert_eq!([btns[0].0, btns[1].0, btns[2].0], [3, 4, 5]);
        for i in 0..btns.len() {
            let r = btns[i].1;
            assert!(r.w > 0. && r.h > 0., "button {} empty rect", btns[i].0);
            if i + 1 < btns.len() {
                assert!(r.x + r.w <= btns[i + 1].1.x, "buttons {} and {} overlap", btns[i].0, btns[i + 1].0);
            }
        }
    }

    #[test]
    fn audio_device_name_strips_driver_parentheses() {
        assert_eq!(clean_audio_device_name("扬声器 (Realtek(R) Audio)"), "扬声器");
        assert_eq!(clean_audio_device_name("耳机（Bluetooth Hands-Free）"), "耳机");
        assert_eq!(clean_audio_device_name("AirPods Pro"), "AirPods Pro");
        assert_eq!(clean_audio_device_name("(Realtek)"), "(Realtek)");
    }

    #[test]
    fn a1_obsidian_music_covers_all_three_primary_layouts() {
        assert_eq!(lyric_core::island_layout::HARDWARE_TOP_INSET, 3.);
        assert_eq!(crate::config::defaults()["TopFraction"], 0.015);
    }
}

#[cfg(test)]
mod lyric_marquee_tests {
    use super::*;

    const OVERFLOW: f64 = 120.;

    fn offset_at(elapsed_ms: f64) -> f64 {
        Renderer::lyric_marquee_offset(OVERFLOW, elapsed_ms)
    }

    #[test]
    fn short_lines_never_move() {
        for elapsed in [0., 240., 1200., 5000., 123_456.] {
            assert_eq!(Renderer::lyric_marquee_offset(0., elapsed), 0.);
            assert_eq!(Renderer::lyric_marquee_offset(-4., elapsed), 0.);
            assert_eq!(Renderer::lyric_marquee_offset(f64::NAN, elapsed), 0.);
        }
    }

    #[test]
    fn first_dwell_holds_the_origin_for_1_2_seconds() {
        for elapsed in [0., 120., 600., 1199., 1200.] {
            assert_eq!(offset_at(elapsed), 0., "elapsed={elapsed}");
        }
    }

    #[test]
    fn scrolling_is_linear_at_the_configured_speed() {
        let speed = Renderer::LYRIC_MARQUEE_SPEED_DIP_S;
        assert!(
            (36. ..=48.).contains(&speed),
            "marquee speed {speed} DIP/s is outside the readable range"
        );
        let early = offset_at(1200. + 500.);
        let later = offset_at(1200. + 1000.);
        assert!((early - 21.).abs() < 1e-9, "early={early}");
        assert!(
            ((later - early) - speed * 0.5).abs() < 1e-9,
            "the middle of the scroll must be at constant speed"
        );
    }

    #[test]
    fn end_dwell_shows_the_last_glyph_for_1_2_seconds() {
        let travel_ms = OVERFLOW / Renderer::LYRIC_MARQUEE_SPEED_DIP_S * 1000.;
        let scroll_end = 1200. + travel_ms;
        let cycle = scroll_end + 1200.;
        for elapsed in [scroll_end + 1., scroll_end + 600., cycle - 1.] {
            assert!(
                (offset_at(elapsed) - OVERFLOW).abs() < 1e-9,
                "elapsed={elapsed} offset={}",
                offset_at(elapsed)
            );
        }
    }

    #[test]
    fn cycle_restarts_at_the_origin_after_the_end_dwell() {
        let travel_ms = OVERFLOW / Renderer::LYRIC_MARQUEE_SPEED_DIP_S * 1000.;
        let cycle = 2400. + travel_ms;
        assert!((offset_at(cycle - 0.001) - OVERFLOW).abs() < 1e-6);
        // Instant return, no reverse sweep: the next cycle starts at the origin
        // and holds there for its own start dwell.
        assert_eq!(offset_at(cycle), 0.);
        assert_eq!(offset_at(cycle + 1199.), 0.);
        assert!((offset_at(cycle + 2200.) - 42.).abs() < 1e-9);
    }

    #[test]
    fn offset_stays_inside_the_overflow_for_a_full_minute() {
        let mut elapsed = 0.;
        while elapsed <= 60_000. {
            let offset = offset_at(elapsed);
            assert!(
                offset >= 0. && offset <= OVERFLOW + 1e-9,
                "elapsed={elapsed} offset={offset}"
            );
            elapsed += 10.;
        }
    }
}
