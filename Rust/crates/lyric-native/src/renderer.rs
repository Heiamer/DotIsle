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
        && if reveal < 0.001 { compact == Material::Acrylic } else { expanded == Material::Acrylic }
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
pub struct Renderer {
    transport_ink: Option<(u32, Vec<u32>, u32)>,
    window: HWND,
    gpu: crate::vello_surface::Surface,
    canvas: VScene,
    text: Text,
    lyric_halo: LyricHalo,
    blurred_cover: Option<(u32, ImageData)>,
    cover: Option<ImageData>,
    previous_cover: Option<ImageData>,
    notification_icon: Option<ImageData>,
    device_images: HashMap<String, ImageData>,
    cover_palette: crate::cover_color::CoverPalette,
    paint_palette: crate::cover_color::CoverPalette,
    cover_seed: Option<u32>,
    dynamic_resolved: Option<dotisle_domain::dynamic_color::Resolved>,
    color_motion: dotisle_domain::dynamic_color::RoleMotion,
    m3_cache: Option<(u32, bool, dotisle_domain::monet::Scheme)>,
    cover_changed: Instant,
    flip_from: f64,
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
            lyric_halo: LyricHalo::default(),
            color_motion: Default::default(),
            m3_cache: None,
            blurred_cover: None,
            cover: None,
            previous_cover: None,
            notification_icon: None,
            device_images: HashMap::new(),
            cover_palette: Default::default(),
            paint_palette: Default::default(),
            cover_seed: None,
            dynamic_resolved: None,
            cover_changed: Instant::now() - Duration::from_secs(1),
            flip_from: 0.,
            body_line_spacing: 1.448,
            body_baseline: 1.16,
            width,
            height,
            dpi,
        })
    }
    fn fill(&mut self, r: Rect, radius: f64, c: u32) {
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
        self.clip(r, radius, opacity);
        dotisle_render::draw::image(&mut self.canvas, image, vr(r), radius);
        self.canvas.pop_layer();
    }
    fn icon(&mut self, kind: Icon, r: Rect, c: u32) {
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
        if phase >= 0.5 || self.previous_cover.is_none() {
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
        Self::decode(bytes, 128)
    }
    pub unsafe fn set_notification_icon(
        &mut self,
        bytes: Option<&[u8]>,
    ) -> std::result::Result<(), Box<dyn std::error::Error>> {
        self.notification_icon = bytes.map(Self::decode_notification_icon).transpose()?;
        Ok(())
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
    fn flipping_cover(&mut self, r: Rect, s: &Scene<'_>) {
        let radius = crate::layout::cover_corner_radius(s.radius, r.w, r.h);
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
            surface.material = Material::Acrylic;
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
    fn material_surface_impl(&mut self, r: Rect, radius: f64, s: crate::surface::Surface, curve: Option<&BezPath>, ctx: LightFieldCtx) {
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
            if matches!(s.material, Material::Acrylic) || matches!(s.compact, Material::Acrylic) {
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
                // 按封面叠层强度比例缩放的柔和可读性护罩，避免低叠层压黑或完全遮盖封面细节；液态玻璃大幅减弱暗灰护罩保持通透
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
        // 曜光玻璃与亚克力统一享切歌「曜光环」扩散波纹 + 展开呼吸光效
        let morph_env = if ctx.reveal > 0.02 && ctx.reveal < 0.98 {
            (std::f64::consts::PI * ctx.reveal).sin().powf(0.85)
        } else {
            0.
        };
        let switch_t = if ctx.animate && ctx.cover_age_ms >= 0. && ctx.cover_age_ms < 780. {
            (ctx.cover_age_ms / 780.).clamp(0., 1.)
        } else {
            1.
        };
        let switch_env = if switch_t < 1. {
            (std::f64::consts::PI * switch_t).sin().powf(0.80)
        } else {
            0.
        };
        let pulse = morph_env.max(switch_env);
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
            .max(if matches!(s.material, Material::Acrylic) { 0.80 } else { 0. });
        if ripple_eff > 0.001 {
            let ripple_tint = if p.light_field > 0.5 {
                mix_rgb(0xCFEFFF, self.paint_palette.accent, 0.70 * color_mix)
            } else {
                mix_rgb(0xFFFFFF, self.paint_palette.accent, 0.50)
            };
            // 2. 切歌/封面切换「曜光环 (Ring Ripple)」：向全卡柔光扩散波纹
            if switch_t < 1. && r.h > 64. {
                let eased = 1. - (1. - switch_t).powi(3);
                let origin = (r.x + (r.w * 0.20).min(78.), r.y + (r.h * 0.34).min(74.));
                let ring_r = 34. + eased * (r.w * 0.66).max(160.);
                let ring = Circle::new(origin, ring_r);
                for (w_px, alpha, rgb) in [
                    (22.0, 0.055, ripple_tint),
                    (11.0, 0.11, ripple_tint),
                    (4.0, 0.18, 0xFFFFFF),
                    (1.3, 0.36, 0xFFFFFF),
                ] {
                    self.canvas.stroke(
                        &Stroke::new(w_px),
                        Affine::IDENTITY,
                        argb(alpha * switch_env * ripple_eff, rgb),
                        None,
                        &ring,
                    );
                }
            } else if morph_env > 0.02 {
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
        let edge = Rect::new(r.x + 0.5, r.y + 0.5, r.w - 1., r.h - 1.);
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

    fn music_lyric(&mut self, text: &str, r: Rect, size: f64, align: f64, ink: u32, s: &Scene<'_>) {
        if text.trim().is_empty() || r.w <= 0. || r.h <= 0. {
            return;
        }
        let obsidian = Self::obsidian_music(s);
        let weight = if obsidian || size >= 19. { 600 } else { 500 };
        let is_lf = matches!(s.material, Material::LightField);
        let raw_w = self.text.measure_weighted(text, size as f32, weight);
        // 超长句先尝试温和缩字以尽量完整显示整行，不靠盲目来回滚动裁掉开头或结尾。
        let fit_size = if raw_w > r.w {
            (size * (r.w / raw_w).clamp(0.84, 1.0)).max(12.0)
        } else {
            size
        };
        let full_w = self.text.measure_weighted(text, fit_size as f32, weight);
        let hl = s.highlight.clamp(0., 1.);
        let scrolling = obsidian && full_w > r.w && hl > 0.02 && s.playing;
        let display = if !scrolling && full_w > r.w {
            std::borrow::Cow::Owned(self.elided_line(text, r.w, fit_size as f32, weight))
        } else {
            std::borrow::Cow::Borrowed(text)
        };
        let draw_w = if scrolling {
            full_w
        } else {
            self.text
                .measure_weighted(display.as_ref(), fit_size as f32, weight)
                .min(r.w)
        };
        let scroll = if scrolling {
            let overflow = (full_w - r.w).max(0.);
            let progress = ((hl - 0.22) / 0.62).clamp(0., 1.);
            overflow * progress
        } else {
            0.
        };
        let x = if scrolling {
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
        let y = r.y + 4. * (1. - phase);
        let glyph_box = vr(Rect::new(x, y, if scrolling { full_w + 8. } else { draw_w + 2. }, r.h));

        let prog_rgb = s.progress_color & 0xffffff;
        let lit_color = if obsidian {
            if prog_rgb != 0xffffff && prog_rgb != 0xddf6ff {
                0xff000000 | crate::cover_color::mix(prog_rgb, 0xFFE0A8, 0.45)
            } else {
                dotisle_render::tokens::ThemeTokens::DARK.sem_music
            }
        } else {
            s.progress_color
        };
        // 即使关闭涂色或起唱前（highlight <= 0.005），正在唱的主句仍带有温和可辨的高亮色调，与上下句灰调拉开差距。
        let active_tint = 0xff000000 | crate::cover_color::mix(ink & 0xffffff, lit_color & 0xffffff, 0.42);
        if s.lyric_glow && !obsidian && s.has_track && draw_w > 0. && phase > 0.001 {
            self.lyric_halo.draw(
                &mut self.canvas,
                &mut self.text,
                display.as_ref(),
                glyph_box,
                fit_size as f32,
                weight,
                phase as f32,
            );
        }
        if !s.has_track || hl <= 0.005 {
            let steady_color = if s.has_track {
                active_tint
            } else {
                0xA6000000 | (ink & 0xffffff)
            };
            self.clip(Rect::new(r.x, r.y, r.w, r.h + 5.), 0., phase as f32);
            self.text.line_fixed(
                &mut self.canvas,
                display.as_ref(),
                glyph_box,
                fit_size as f32,
                steady_color,
                weight,
                0.,
            );
            self.canvas.pop_layer();
            return;
        }

        let boundary = x + draw_w * hl;
        let unplayed_ink = if obsidian {
            0xC0000000 | (ink & 0xffffff)
        } else if is_lf {
            0x9E000000 | (ink & 0xffffff)
        } else {
            0xB2000000 | (ink & 0xffffff)
        };
        if is_lf && s.has_track && hl > 0.01 && hl < 0.99 && draw_w > 4. {
            let cy = y + r.h * 0.52;
            let glow_rgb = s.progress_color & 0xffffff;
            let tint = crate::cover_color::mix(
                0xC8EEFF,
                glow_rgb,
                if glow_rgb != 0xFFFFFF && glow_rgb != 0xDDF6FF { 0.72 } else { 0. },
            );
            let glow = Gradient::new_radial((boundary, cy), 14.0).with_stops([
                (0.0, color(0x34FFFFFF)),
                (0.55, color(0x18000000 | tint)),
                (1.0, color(0x00000000 | tint)),
            ]);
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &glow,
                None,
                &Circle::new((boundary, cy), 14.0),
            );
        }
        let split_x = boundary.clamp(r.x, r.x + r.w);
        for (clip, c) in [
            (
                Rect::new(r.x, r.y, (split_x - r.x).max(0.), r.h + 5.),
                lit_color,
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
                    fit_size as f32,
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
        let a1 = s.classic_capsule == Material::Acrylic && !s.dynamic_high_contrast;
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
        // A1 compact keeps a single readable row; the legacy material still uses
        // its independent translation second line when one is available.
        let double = !a1 && !s.compact_secondary.is_empty();
        let (h, line, second) = self.compact_metrics(s.font_size, double, s.layout_scale);
        let y = c.y + (c.h - h) / 2.;
        let right_reserve = if a1 { 42. } else { 70. };
        let left = if a1 { 48. } else { 40. };
        let viewport = Rect::new(c.x + left, y, (c.w - left - right_reserve).max(20.), line);
        let raw_phase = if s.animate {
            (s.lyric_age_ms / 240.).clamp(0., 1.)
        } else {
            1.
        };
        let phase = 1. - (1. - raw_phase).powi(4);
        let primary_ink = if a1 {
            0xff000000 | (s.text_color & 0xffffff)
        } else {
            0xff000000 | tones.on_surface
        };
        let secondary_ink = if a1 {
            0xb3000000 | (s.text_color & 0xffffff)
        } else {
            0xff000000 | tones.on_surface_variant
        };
        if a1 {
            let has_live_lyric = s.has_track && !s.lyric.trim().is_empty();
            if has_live_lyric {
                let mut compact_scene = *s;
                compact_scene.material = s.classic_capsule;
                compact_scene.music_mix = 0.;
                compact_scene.custom_geometry = None;
                let lyric_sz = s.font_size.clamp(12., 14.5);
                let lyric_h = (line + 2.).max(lyric_sz + 4.);
                let lyric_box = Rect::new(
                    viewport.x,
                    c.y + (c.h - lyric_h) * 0.5,
                    viewport.w,
                    lyric_h,
                );
                self.music_lyric(s.lyric, lyric_box, lyric_sz, 0., primary_ink, &compact_scene);
            } else if !s.title.trim().is_empty() {
                let title_width = self
                    .text
                    .measure_weighted(s.title, s.font_size as f32, 600)
                    .min(viewport.w);
                self.text_at(
                    s.title,
                    Rect::new(viewport.x, y, title_width, line),
                    s.font_size,
                    600,
                    primary_ink,
                    0.,
                );
                let remaining = (viewport.w - title_width - 8.).max(0.);
                if remaining > 8. && !s.artist.trim().is_empty() {
                    self.text_at(
                        s.artist,
                        Rect::new(viewport.x + title_width + 8., y, remaining, line),
                        (s.font_size * 0.9).clamp(10., 13.),
                        400,
                        secondary_ink,
                        0.,
                    );
                }
            } else {
                self.music_lyric(s.lyric, viewport, s.font_size, 0., primary_ink, s);
            }
        } else {
            if phase < 1. && !s.previous_lyric.is_empty() {
                self.clip(
                    Rect::new(viewport.x, c.y, viewport.w, c.h),
                    0.,
                    (1. - phase) as f32,
                );
                self.text_at(
                    s.previous_lyric,
                    Rect::new(viewport.x, y - 5.5 * phase, viewport.w, line),
                    s.font_size,
                    500,
                    primary_ink,
                    if double { 0.5 } else { 0. },
                );
                self.canvas.pop_layer();
            }
            self.music_lyric(
                s.lyric,
                viewport,
                s.font_size,
                if double { 0.5 } else { 0. },
                primary_ink,
                s,
            );
            if double {
                self.text_at(
                    s.compact_secondary,
                    Rect::new(viewport.x, y + line + 1., viewport.w, second),
                    (s.font_size * 0.78).clamp(9., 11.5),
                    400,
                    secondary_ink,
                    0.5,
                );
            }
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
                0xF2_F5_F8_FB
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
            let top_a: u32 = if pressed { 0xf2 } else if hovered { 0xec } else { 0xe3 };
            let bot_a: u32 = if pressed { 0xf6 } else if hovered { 0xf2 } else { 0xeb };
            let top_rgb = if pressed { 0x1b212e } else if hovered { 0x161b26 } else { 0x11151e };
            let bot_rgb = if pressed { 0x151a25 } else if hovered { 0x111620 } else { 0x0d1119 };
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
        let sub_owned: String;
        let sub_raw: &str = if has_real_lyric && !s.compact_secondary.trim().is_empty() && s.compact_secondary.trim() != main_raw.trim() {
            s.compact_secondary
        } else if has_real_lyric && !s.title.is_empty() {
            if !s.artist.is_empty() {
                sub_owned = format!("{} · {}", s.title, s.artist);
                &sub_owned
            } else {
                s.title
            }
        } else if !s.artist.is_empty() {
            s.artist
        } else {
            "点击展开大卡片"
        };

        let main_elided = self.elided_line(main_raw, text_w, 13.5, 600);
        let sub_elided = self.elided_line(sub_raw, text_w, 12.0, 400);
        let raw_phase = if s.animate {
            (s.lyric_age_ms / 240.).clamp(0., 1.)
        } else {
            1.
        };
        let phase = 1. - (1. - raw_phase).powi(4);
        let main_y = c.y + 0.5 + 3.0 * (1. - phase);
        let main_box = Rect::new(text_x, main_y, text_w, 16.0);

        if has_real_lyric && s.highlight > 0.005 {
            let line_w = self.text.measure_weighted(&main_elided, 13.5, 600).min(text_w);
            let boundary = text_x + line_w * s.highlight.clamp(0., 1.);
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
        self.text_at(&sub_elided, Rect::new(text_x, c.y + 15.5, text_w, 13.5), 12.0, 400, muted, 0.);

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
                format!("G 5h {} · 周 {}",Self::quota_label(tile.hour),Self::quota_label(tile.week))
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
    fn quota_colors(dark: bool) -> (u32,u32,u32,u32,u32) {
        if dark {(0xfff5f6fb,0xffb4bed1,0xff78b8ff,0xff9e9df4,0x477e8ba5)}
        else {(0xff1d2835,0xff4a5b71,0xff176ac5,0xff6454c2,0x38819ab2)}
    }
    fn agent_card(&mut self, s: &Scene<'_>) {
        use crate::agent_island as a;
        let r=Rect::new(0.,0.,s.layout.card.w,s.layout.card.h);
        let dark=s.expressive_dark;
        let (ink,muted,hour,week,track)=Self::quota_colors(dark);
        let background=if dark{0x36687486}else{0x227b90a7};
        let selection=if dark{0x625085c2}else{0x3f6aa7e4};
        let v=s.agent;
        let close=a::close(r);
        self.fill(close,9.,if s.hover==a::COLLAPSE{selection}else{background});
        let (cx,cy)=(close.x+close.w/2.,close.y+close.h/2.);
        self.line((cx-4.,cy-2.),(cx,cy+2.),ink,1.3);
        self.line((cx,cy+2.),(cx+4.,cy-2.),ink,1.3);
        if let Some(q)=v.question(){
            let count=v.prompt.as_ref().map_or(1,|p|p.questions.len());
            let head=format!("Codex 等待回答  ·  {}/{}",v.page+1,count);
            self.text_line(&head,Rect::new(16.,12.,r.w-70.,26.),15.,650,ink);
            // Fit the actual request, not a generic confirmation label.
            let mut lines=Vec::new();
            for paragraph in q.text.split('\n') {
                let mut line=String::new();
                for c in paragraph.chars() {
                    line.push(c);
                    if self.text.measure_weighted(&line,13.,550)>r.w-34. && line.chars().count()>1 {
                        line.pop(); lines.push(line); line=String::from(c);
                    }
                }
                lines.push(line);
            }
            for (i,line) in lines.iter().take(3).enumerate() {
                self.text_line(line,Rect::new(16.,42.+i as f64*17.,r.w-32.,17.),13.,550,ink);
            }
            for (i,label) in q.labels.iter().enumerate(){
                let bounds=a::option(r,i);
                let selected=!v.editing&&v.answer().contains(label);
                self.fill(bounds,8.,if selected||s.hover==a::OPTION+i as i32 {selection}else{background});
                if selected{self.icon(Icon::Check,Rect::new(bounds.x+9.,bounds.y+6.,15.,15.),hour);}
                self.text_line(label,Rect::new(bounds.x+31.,bounds.y,bounds.w-43.,bounds.h),11.5,550,ink);
            }
            if q.custom {
                let bounds=a::custom(r);
                self.fill(bounds,9.,if v.editing{selection}else{background});
                if v.editing {self.outline(bounds,9.,hour,1.);}
                let line=if v.editing {
                    let value=String::from_utf16_lossy(&v.draft);
                    let tail: String=value.chars().rev().take(32).collect::<Vec<_>>().into_iter().rev().collect();
                    format!("{tail}│")
                }else{v.answer().iter().find(|val|!q.labels.contains(val)).cloned().unwrap_or_else(||"输入自定义回复…".into())};
                self.text_line(&line,Rect::new(bounds.x+12.,bounds.y,bounds.w-24.,bounds.h),12.,500,if v.editing{ink}else{muted});
            }
            for (label,bounds,enabled) in [("‹",a::prev(r),v.page>0),("›",a::next(r),v.page+1<count),("发送回复",a::send(r),v.can_send())] {
                let is_send=label=="发送回复";
                if !is_send&&count==1 {continue;}
                self.fill(bounds,9.,if is_send&&enabled{hour}else{background});
                self.text_at(label,bounds,if is_send{11.5}else{18.},650,if is_send&&enabled{if dark{0xff14283b}else{0xffffffff}}else if enabled{ink}else{muted},0.5);
            }
            if !v.feedback.is_empty(){
                let x=if count>1 {114.}else{16.};
                self.text_line(v.feedback,Rect::new(x,r.h-44.,(r.w-x-124.).max(1.),31.),10.5,500,muted);
            }
            return;
        }
        self.text_line("AI 额度",Rect::new(16.,12.,r.w-62.,27.),16.,650,ink);
        let tiles = v.visible_tiles();
        for (i,tile) in tiles.iter().enumerate(){
            let b = a::tile_rect(r, i, tiles.len());
            self.fill(b,14.,background);
            self.quota_tile(tile,b.x+32.,b.y+40.,22.,ink,hour,week,track);
            let w = (b.w - 69.).max(0.);
            let harness = tile.agent() == Some(a::Agent::Harness);
            if let Some(buckets) = tile.antigravity {
                let title = self.elided_line(tile.title(), w, 12., 650);
                self.text_line(&title,Rect::new(b.x+60.,b.y+3.,w,19.),12.,650,ink);
                let gemini = format!("5h {} · 周 {}",Self::quota_label(buckets.gemini[0]),Self::quota_label(buckets.gemini[1]));
                let shared = if buckets.shared[1].is_some() {
                    format!("5h {} · 周 {}",Self::quota_label(buckets.shared[0]),Self::quota_label(buckets.shared[1]))
                } else { format!("5h {}",Self::quota_label(buckets.shared[0])) };
                for (i,(text,color,weight)) in [("Gemini",muted,500),(gemini.as_str(),hour,650),
                    ("Claude / GPT 共享",muted,500),(shared.as_str(),ink,650)].into_iter().enumerate() {
                    let line=self.elided_line(text,w,10.,weight);
                    self.text_line(&line,Rect::new(b.x+60.,b.y+22.+i as f64*13.,w,13.),10.,i32::from(weight),color);
                }
                continue;
            }
            let title = self.elided_line(tile.title(), w, if harness { 12. } else {13.}, 650);
            self.text_line(&title,Rect::new(b.x+60.,b.y+9.,w,22.),if harness { 12. } else {13.},650,ink);
            if tile.is_relay() {
                let primary = self.elided_line(tile.wallet.first().map(String::as_str).unwrap_or("余额 —"),w,11.,550);
                self.text_line(&primary,Rect::new(b.x+60.,b.y+33.,w,16.),11.,550,hour);
                let mode = tile.relay_trigger().map_or("定时检测", a::Agent::name);
                let secondary = self.elided_line(tile.wallet.get(1).map(String::as_str).unwrap_or(mode),w,11.,550);
                self.text_line(&secondary,Rect::new(b.x+60.,b.y+52.,w,16.),11.,550,muted);
            } else if harness {
                let line1 = format!("余额  {}", tile.wallet.first().map(String::as_str).unwrap_or("—"));
                self.text_line(&line1,Rect::new(b.x+60.,b.y+33.,w,16.),11.,550,hour);
                if let Some(balance) = tile.wallet.get(1) {
                    self.text_line(balance,Rect::new(b.x+60.,b.y+52.,w,16.),11.,550,muted);
                }
            } else if let Some(token) = tile.fallback_tokens() {
                let exact = token.remaining_label();
                let line1 = self.elided_line(&exact, w, 11., 550);
                let line1 = if line1 == exact { line1 } else { token.compact_label() };
                self.text_line(&line1,Rect::new(b.x+60.,b.y+33.,w,16.),11.,550,hour);
                let line2 = format!("总量 {}", token.total);
                let line2 = self.elided_line(&line2,w,11.,550);
                self.text_line(&line2,Rect::new(b.x+60.,b.y+52.,w,16.),11.,550,muted);
            } else if tile.is_source() && tile.hour.is_none() && tile.week.is_none() {
                for (i,line) in tile.wallet.iter().take(2).enumerate() {
                    let line=self.elided_line(line,w,11.,550);
                    self.text_line(&line,Rect::new(b.x+60.,b.y+33.+i as f64*19.,w,16.),11.,550,if i==0 {hour} else {muted});
                }
            } else if tile.agent() == Some(a::Agent::ZCode) && tile.hour.is_none() && tile.week.is_none() {
                self.text_line("—",Rect::new(b.x+60.,b.y+33.,w,16.),11.,550,muted);
            } else {
                self.text_line(&format!("5 小时  {}",Self::quota_label(tile.hour)),Rect::new(b.x+60.,b.y+33.,w,16.),11.,550,hour);
                self.text_line(&format!("本周    {}",Self::quota_label(tile.week)),Rect::new(b.x+60.,b.y+52.,w,16.),11.,550,week);
            }
        }
        if v.quota_pages() > 1 {
            for (id, button, label, enabled) in [
                (a::QUOTA_PREV, a::prev(r), "‹", v.quota_page() > 0),
                (a::QUOTA_NEXT, a::next(r), "›", v.quota_page()+1 < v.quota_pages()),
            ] {
                self.fill(button,9.,if enabled && s.hover==id {selection} else {background});
                self.text_at(label,button,18.,650,if enabled {ink} else {muted},0.5);
            }
            self.text_line(&format!("{} / {}",v.quota_page()+1,v.quota_pages()),Rect::new(116.,r.h-44.,r.w-132.,31.),11.,550,muted);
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
            && s.classic_capsule == Material::Acrylic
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
            if s.timer_mono && s.panel.is_some_and(|p| p.kind == 1) {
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
        let g = s.custom_geometry.unwrap_or_else(|| {
            crate::layout::music_geometry(
                s.layout.card.w,
                s.music_layout,
                s.music_mix,
                s.layout_scale,
                s.font_size,
            )
        });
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
        let disabled = ([3, 4, 5].contains(&id) && !s.has_track)
            || (id == 2 && !s.floating)
            || (id == 9 && !s.favorite_enabled)
            || (id == 6 && !s.translation_button);
        let obsidian = Self::obsidian_music(s);
        let mut c = if obsidian { 0xFFF4F1EC } else { s.component_color };
        if disabled {
            c = 0x4d000000 | (c & 0xffffff);
        }
        let feedback = s.feedback.get(id as usize).copied().unwrap_or(0.);
        let press = if s.pressed == id { 0.96 } else { 1. };
        let mut control = if obsidian {
            0xFFFFFFFF
        } else if [3, 4, 5].contains(&id) || id == 6 {
            0xff000000 | self.music_control_ink(s)
        } else {
            c
        };
        if disabled {
            control = 0x4d000000 | (control & 0xffffff);
        }
        let on_accent = if crate::cover_color::contrast(c, 0x17201d)
            > crate::cover_color::contrast(c, 0xffffff)
        {
            0xff17201d
        } else {
            0xffffffff
        };
        let tonal = 0xff000000 | self.m3(s).secondary_container;
        let mix = if s.animate {
            s.play_shape.clamp(0., 1.)
        } else {
            if s.playing {
                1.
            } else {
                0.
            }
        };
        let inset = if s.transport_theme == dotisle_render::transport::TransportTheme::Reef {
            (feedback as f64 * 9.).min(1.5)
        } else {
            0.
        };
        let bg = Rect::new(r.x + inset, r.y + inset, r.w - inset * 2., r.h - inset * 2.);
        let ink_fill = 0xff000000 | self.m3(s).on_surface;
        let light_field_btn = matches!(s.material, Material::LightField | Material::Acrylic);
        if id == 4 && light_field_btn && !Self::obsidian_music(s) && s.transport_theme == dotisle_render::transport::TransportTheme::Reef {
            // 曜光视效主控球：极通透液态光学聚光圆镜（中心透底、底缘聚光微染专辑或冰蓝、上下受光玻璃细环）
            let center = vr(r).center();
            let rad = r.w.min(r.h) * 0.5;
            let boost = if s.pressed == id { 1.45 } else if s.hover == id { 1.22 } else { 1.0 };
            let c_a = |a: f64, rgb: u32| -> Color {
                color((((a * boost).clamp(0., 0.92) * 255.).round() as u32) << 24 | (rgb & 0xffffff))
            };
            let accent_rgb = s.component_color & 0xffffff;
            let has_tint = accent_rgb != 0xFFFFFF && accent_rgb != 0xDDF6FF;
            let glow_mid = if has_tint {
                crate::cover_color::mix(0x768FD8, accent_rgb, 0.58)
            } else {
                0x768FD8
            };
            let glow_bot = if has_tint {
                crate::cover_color::mix(0x9BB5FF, accent_rgb, 0.65)
            } else {
                0x9BB5FF
            };
            let rim_bot = if has_tint {
                crate::cover_color::mix(0xC8DCFF, accent_rgb, 0.45)
            } else {
                0xC8DCFF
            };
            let lens_fill = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, c_a(0.05, 0xFFFFFF)),
                (0.48, c_a(0.12, glow_mid)),
                (1.00, c_a(0.28, glow_bot)),
            ]);
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &lens_fill, None, &Circle::new(center, rad));
            let rim = Gradient::new_linear((r.x, r.y), (r.x, r.y + r.h)).with_stops([
                (0.00, c_a(0.28, 0xFFFFFF)),
                (0.48, c_a(0.09, 0xFFFFFF)),
                (1.00, c_a(0.48, rim_bot)),
            ]);
            self.canvas.stroke(&Stroke::new(1.0), Affine::IDENTITY, &rim, None, &Circle::new(center, rad - 0.5));
            if feedback > 0.001 && !disabled {
                // 曜光柔点 + 曜光扩散环组合按压反馈
                let glow_r = (r.w * 0.86) as f32;
                let fa = (feedback as f64 * 2.4).clamp(0., 0.42);
                let g = Gradient::new_radial(center, glow_r).with_stops([
                    color((((fa * 255.) as u32) << 24) | 0xFFFFFF),
                    color((((fa * 0.42 * 255.) as u32) << 24) | rim_bot),
                    color(0x00000000 | rim_bot),
                ]);
                self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &g, None, &Circle::new(center, glow_r as f64));
                let ring_r = rad + (feedback as f64 / 0.16).clamp(0., 1.) * 9.0;
                self.canvas.stroke(
                    &Stroke::new(1.15),
                    Affine::IDENTITY,
                    color((((fa * 0.85 * 255.) as u32) << 24) | 0xFFFFFF),
                    None,
                    &Circle::new(center, ring_r),
                );
            }
            let size = 24. * press;
            let icon = Rect::new(r.x + (r.w - size) / 2., r.y + (r.h - size) / 2., size, size);
            use dotisle_render::transport_icons::{paint_icon, Glyph};
            if mix < 0.999 {
                self.clip(icon, 0., (1. - mix) as f32);
                paint_icon(&mut self.canvas, Glyph::Play, s.transport_theme, vr(icon), (((1. - mix) * 255.) as u32) << 24 | 0xffffff);
                self.canvas.pop_layer();
            }
            if mix > 0.001 {
                self.clip(icon, 0., mix as f32);
                paint_icon(&mut self.canvas, Glyph::Pause, s.transport_theme, vr(icon), ((mix * 255.) as u32) << 24 | 0xffffff);
                self.canvas.pop_layer();
            }
            return;
        }
        let play_ink = if obsidian && id == 4 {
            // §4.1 暂停主按钮：40×40 正圆 rgba(255,255,255,0.12) 底 + 1px rgba(255,255,255,0.10) 描边
            let disk_sz = r.w.min(r.h);
            let disk = Rect::new(
                r.x + (r.w - disk_sz) * 0.5,
                r.y + (r.h - disk_sz) * 0.5,
                disk_sz,
                disk_sz,
            );
            let active = if s.hover == id || s.pressed == id { 0x2EFFFFFF } else { 0x1FFFFFFF };
            self.fill(disk, disk.h * 0.5, active);
            self.outline(disk, disk.h * 0.5, 0x1AFFFFFF, 1.0);
            0xFFFFFFFF
        } else if obsidian && matches!(id, 3 | 5 | 16) {
            // 上一首 / 下一首 / 音量在默认态不铺圆底，仅响应 hover/pressed 轻态
            if s.hover == id || s.pressed == id {
                self.fill(r, r.h * 0.5, 0x14FFFFFF);
            }
            0xFFFFFFFF
        } else { dotisle_render::transport::background(
            &mut self.canvas,
            id,
            vr(bg),
            s.transport_theme,
            dotisle_render::transport::Colors {
                accent: c,
                on_accent,
                control,
                tonal,
                ink_fill,
            },
            mix,
        ) };
        if feedback > 0.001 && !disabled && light_field_btn {
            // ColorOS 17 按键纯白凝光聚点反馈
            let rad = (r.w * 0.72).max(15.) as f32;
            let fa = (feedback as f64 * 2.2).clamp(0., 0.34);
            let ripple = Gradient::new_radial(vr(r).center(), rad).with_stops([
                color((((fa * 255.) as u32) << 24) | 0xFFFFFF),
                color((((fa * 0.35 * 255.) as u32) << 24) | 0xD8F0FF),
                color(0x00D8F0FF),
            ]);
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &ripple, None, &Circle::new(vr(r).center(), rad as f64));
        } else {
            if feedback > 0.001 && !disabled && ![3, 5].contains(&id) {
                self.fill(r, 12., ((feedback * 255.) as u32) << 24 | 0xffffff);
            }
            if [3, 5].contains(&id) && !disabled && feedback > 0.001 {
                self.fill(
                    r,
                    12.,
                    ((feedback.min(0.12) * 255.) as u32) << 24 | (control & 0xffffff),
                );
            }
        }
        let size = if id == 4 {
            if obsidian { 20. } else { 24. }
        } else {
            if [3, 5].contains(&id) {
                if obsidian { 20. } else { 22. }
            } else if obsidian && id == 16 {
                18.
            } else {
                20.
            }
        } * press;
        let icon = Rect::new(r.x + (r.w - size) / 2., r.y + (r.h - size) / 2., size, size);
        if obsidian && id == 16 {
            self.speaker_filled(icon, control, s.volume_level, s.volume_muted);
            return;
        }
        use dotisle_render::transport_icons::{paint_icon, Glyph};
        if id == 4 {
            let ink = play_ink;
            let theme = if obsidian {
                dotisle_render::transport::TransportTheme::Layered
            } else {
                s.transport_theme
            };
            if mix < 0.999 {
                self.clip(icon, 0., (1. - mix) as f32);
                paint_icon(
                    &mut self.canvas,
                    Glyph::Play,
                    theme,
                    vr(icon),
                    (((1. - mix) * 255.) as u32) << 24 | (ink & 0xffffff),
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
                    ((mix * 255.) as u32) << 24 | (ink & 0xffffff),
                );
                self.canvas.pop_layer();
            }
            return;
        }
        let icon_theme = if obsidian && matches!(id, 3 | 5) {
            dotisle_render::transport::TransportTheme::Layered
        } else {
            s.transport_theme
        };
        let (glyph, ink) = match id {
            3 => (Glyph::Prev, control),
            5 => (Glyph::Next, control),
            7 => (Glyph::Settings, c),
            2 => (Glyph::Shuffle, c),
            6 => (Glyph::Translate, control),
            9 => (Glyph::Heart, c),
            16 => (Glyph::Volume, c),
            _ => return,
        };
        if id == 6 && disabled {
            return;
        }
        let ink = if obsidian && id == 9 && s.favorite_enabled { 0xFFFF375F } else { ink };
        paint_icon(&mut self.canvas, glyph, icon_theme, vr(icon), ink);
    }
    fn obsidian_layout(s: &Scene<'_>) -> bool {
        s.custom_geometry.is_none() && s.music_mix < 0.35
    }

    fn obsidian_music(s: &Scene<'_>) -> bool {
        s.custom_geometry.is_none()
            && s.music_mix <= 2.35
            && s.material == Material::Acrylic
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
    /// The A1 optical-glass shell shared by collapsed rows and expanded cards.
    /// It is deliberately a renderer material, not a tint: near-black 93% body,
    /// a 1 DIP inside vertical edge (18%/5%/10%), a restrained state accent and
    /// a single specular top rim. `state_accent` is supplied by the caller so
    /// focus, todos, resident, update and plugin keep their own restrained hue.
    fn a1_shell(
        &mut self,
        shape: Rect,
        radius: f64,
        path: Option<&BezPath>,
        alpha: f32,
        state_accent: u32,
    ) {
        if let Some(path) = path {
            self.canvas.push_layer(Mix::Normal, alpha, Affine::IDENTITY, path);
        } else {
            self.clip(shape, radius, alpha);
        }
        let body = Gradient::new_linear((shape.x, shape.y), (shape.x, shape.y + shape.h))
            .with_stops([(0., color(0xed060709)), (1., color(0xef08090c))]);
        if let Some(path) = path {
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &body, None, path);
        } else {
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &body,
                None,
                &RoundedRect::from_rect(vr(shape), radius),
            );
        }
        // 音乐卡片仅在左上角封面背后叠放柔化局部光晕，收紧扩散半径避免向右漂染
        let accent_rgb = state_accent & 0xffffff;
        let halo_center = (
            shape.x + (shape.w * 0.13).min(62.),
            shape.y + (shape.h * 0.32).min(62.),
        );
        let halo = Gradient::new_radial(halo_center, (shape.h * 0.54).max(28.) as f32)
            .with_stops([
                (0., color(0x1e << 24 | accent_rgb)),
                (0.55, color(0x09 << 24 | accent_rgb)),
                (1., color(0x00000000 | accent_rgb)),
            ]);
        if let Some(path) = path {
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &halo, None, path);
        } else {
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &halo,
                None,
                &RoundedRect::from_rect(vr(shape), radius),
            );
        }
        // 1 DIP inside vertical edge stops: 18% top, 5% middle, 10% bottom.
        let edge = Gradient::new_linear((shape.x, shape.y), (shape.x, shape.y + shape.h))
            .with_stops([
                (0., color(0x2effffff)),
                (0.5, color(0x0dffffff)),
                (1., color(0x1affffff)),
            ]);
        if let Some(path) = path {
            self.canvas.stroke(&Stroke::new(1.), Affine::IDENTITY, &edge, None, path);
        } else {
            self.canvas.stroke(
                &Stroke::new(1.),
                Affine::IDENTITY,
                &edge,
                None,
                &RoundedRect::from_rect(vr(shape), radius),
            );
        }
        // A restrained inner-bottom depth wash keeps the shell from reading flat.
        let depth = Gradient::new_linear((shape.x, shape.y + shape.h * 0.45), (shape.x, shape.y + shape.h))
            .with_stops([(0., color(0x00000000)), (1., color(0x18000000))]);
        if let Some(path) = path {
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &depth, None, path);
        } else {
            self.canvas.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                &depth,
                None,
                &RoundedRect::from_rect(vr(shape), radius),
            );
        }
        let x = shape.x + shape.w * 0.25;
        let y = shape.y + 1.;
        let light = Gradient::new_linear((x, y), (x + shape.w * 0.5, y))
            .with_stops([color(0x00ffffff), color(0x1affffff), color(0x00ffffff)]);
        let rim = Rect::new(x, y, shape.w * 0.5, 1.);
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &light, None, &vr(rim));
        self.canvas.pop_layer();
    }

    fn obsidian_lyrics(&mut self, g: &lyric_core::music_layout::MusicGeometry, s: &Scene<'_>) {
        let context_width = g.lyric.w.min((g.status_dot.x - g.lyric.x - 8.).max(0.));
        let ink = s.text_color & 0xffffff;
        let obsidian = Self::obsidian_music(s);
        let ctx_alpha = if obsidian { 0x66000000 } else { 0x68000000 };
        let previous = Rect::new(g.lyric.x, g.lyric.y - 22., context_width, 18.);
        self.text_line_fade(
            s.previous_context,
            previous,
            if obsidian { 13.0 } else { 12.0 },
            400,
            ctx_alpha | ink,
            0.,
        );
        let mut lyric = *s;
        if obsidian {
            // §4.1 逐字卡拉 OK 已唱部分使用 sem.music（#FFE0A8），未唱部分在 music_lyric 内按 48% 白绘制
            lyric.progress_color = dotisle_render::tokens::ThemeTokens::DARK.sem_music;
        }
        let lyric_size = if obsidian {
            17.0_f64.max(s.font_size + 3.)
        } else {
            s.font_size + 2.
        };
        self.clip(g.lyric, 0., 1.);
        self.music_lyric(s.lyric, g.lyric, lyric_size, 0., s.text_color, &lyric);
        self.canvas.pop_layer();
        let next = if s.secondary.is_empty() { s.next_context } else { s.secondary };
        self.text_line_fade(
            next,
            Rect::new(g.secondary.x, g.secondary.y, context_width, g.secondary.h),
            if obsidian { 13.0 } else { 12.0 },
            400,
            ctx_alpha | ink,
            0.,
        );
        let wave_rgb = s.progress_color & 0xffffff;
        let meter_color = if obsidian {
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

    fn music_expanded(&mut self, s: &Scene<'_>) {
        let w = s.layout.card.w;
        let g = s.custom_geometry.unwrap_or_else(|| {
            crate::layout::music_geometry(
                w,
                s.music_layout,
                s.music_mix,
                s.layout_scale,
                s.font_size,
            )
        });
        // The A1 reference uses a quieter secondary family than the classic card:
        // artist ≈ #A5, device ≈ #84, next line ≈ #5D on the obsidian field.
        let secondary = if Self::obsidian_music(s) { 0x9E000000 } else { 0xb8000000 }
            | (s.text_color & 0xffffff);
        let immersion = lyric_core::music_layout::immersion_amount(
            s.music_layout,
            s.music_mix,
            s.custom_geometry.is_some(),
        );
        let fluid_layout = Self::obsidian_layout(s);
        let obsidian = Self::obsidian_music(s);
        let side_layout = false;
        let separated_layout = s.custom_geometry.is_none() && (s.music_mix - 1.0).abs() < 0.35;
        let focus_layout = s.custom_geometry.is_none() && (s.music_mix - 2.0).abs() < 0.35;
        let light_field_mode = matches!(s.material, Material::LightField);
        if g.cover.w > 0. && immersion < 0.999 {
            let cr = if obsidian {
                14.
            } else {
                crate::layout::cover_corner_radius(s.radius, g.cover.w, g.cover.h)
            };
            if !obsidian && (fluid_layout || light_field_mode) {
                self.canvas.draw_blurred_rounded_rect(
                    Affine::translate((0., 4.)),
                    vr(g.cover),
                    color(0x4A000000),
                    cr,
                    8.,
                );
            }
            // 切歌封面切换曜光/液态玻璃/亚克力通用外发光脉冲
            let cover_pulse = if !obsidian && matches!(s.material, Material::LightField | Material::Acrylic) && s.animate && s.cover_age_ms >= 0. && s.cover_age_ms < 680. {
                let t = (s.cover_age_ms / 680.).clamp(0., 1.);
                (std::f64::consts::PI * t).sin().powf(0.8)
            } else {
                0.
            };
            if cover_pulse > 0.01 {
                let pa = ((cover_pulse * 0.52 * 255.).round() as u32) << 24;
                self.canvas.draw_blurred_rounded_rect(
                    Affine::IDENTITY,
                    vr(g.cover),
                    color(pa | 0xE6F6FF),
                    cr,
                    7.5,
                );
            }
            self.clip(g.cover, 0., (1. - immersion) as f32);
            self.flipping_cover(g.cover, s);
            // 切歌瞬间在封面玻璃表层斜掠一道极清透折射高光
            if cover_pulse > 0.01 {
                let t = (s.cover_age_ms / 680.).clamp(0., 1.);
                let eased = 1. - (1. - t).powi(3);
                let sx = g.cover.x - g.cover.w * 0.55 + eased * g.cover.w * 2.1;
                let bw = (g.cover.w * 0.34).max(20.);
                let ga = ((cover_pulse * 0.32 * 255.).round() as u32) << 24;
                let sheen = Gradient::new_linear((sx - bw, g.cover.y), (sx + bw, g.cover.y + g.cover.h))
                    .with_stops([
                        (0.0, color(0x00FFFFFF)),
                        (0.5, color(ga | 0xFFFFFF)),
                        (1.0, color(0x00FFFFFF)),
                    ]);
                self.canvas.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    &sheen,
                    None,
                    &RoundedRect::from_rect(vr(g.cover), cr),
                );
            }
            self.canvas.pop_layer();
            if s.source_badge {
                // Only a verified source earns this badge; no fabricated quality tag.
                let b = 18.;
                let (bx, by) = (2., 2.);
                let badge = Rect::new(
                    g.cover.x + g.cover.w - b + bx,
                    g.cover.y + g.cover.h - b + by,
                    b,
                    b,
                );
                if obsidian {
                    // 1px 深黑隔离外圈 + 红宝石渐变底盘 + 顶部柔亮微边 + 居中双连音符
                    self.fill(
                        Rect::new(badge.x - 1.2, badge.y - 1.2, b + 2.4, b + 2.4),
                        (b + 2.4) * 0.5,
                        0xFF07080B,
                    );
                    let disc_center = (badge.x + b * 0.5, badge.y + b * 0.35);
                    let disc_grad = Gradient::new_radial(disc_center, (b * 0.65) as f32).with_stops([
                        (0.0, color(0xFFEF4444)),
                        (1.0, color(0xFFC81E24)),
                    ]);
                    self.canvas.fill(
                        Fill::NonZero,
                        Affine::IDENTITY,
                        &disc_grad,
                        None,
                        &Circle::new((badge.x + b * 0.5, badge.y + b * 0.5), b * 0.5),
                    );
                    self.outline(badge, b * 0.5, 0x2EFFFFFF, 0.75);
                    self.a1_music_note(
                        Rect::new(badge.x + 4.2, badge.y + 4.2, 9.6, 9.6),
                        0xFFFFFFFF,
                    );
                } else {
                    self.fill(badge, b * 0.5, 0xFFE33B30);
                    self.outline(badge, b * 0.5, 0x2EFFFFFF, 0.7);
                    self.icon(Icon::Music, Rect::new(badge.x + 4., badge.y + 4., 10., 10.), 0xFFFFFFFF);
                }
            }
            if !obsidian && (fluid_layout || light_field_mode) {
                let edge_a = ((0.24 + 0.55 * cover_pulse).clamp(0., 0.9) * 255.).round() as u32;
                self.outline(g.cover, cr, (edge_a << 24) | 0xFFFFFF, if cover_pulse > 0.05 { 1.25 } else { 0.85 });
            }
            if !obsidian && (fluid_layout || side_layout) {
                let gloss = Rect::new(g.cover.x + 10., g.cover.y + g.cover.h + 2.5, (g.cover.w - 20.).max(20.), 1.3);
                let shimmer = Gradient::new_linear((gloss.x, gloss.y), (gloss.x + gloss.w, gloss.y))
                    .with_stops([
                        (0.0, color(0x00FFFFFF)),
                        (0.5, color(0x3CFFFFFF)),
                        (1.0, color(0x00FFFFFF)),
                    ]);
                self.canvas.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    &shimmer,
                    None,
                    &RoundedRect::from_rect(vr(gloss), 0.65),
                );
            }
        }
        let head_align = if focus_layout { 0. } else { g.align };
        let title_sz = if fluid_layout || side_layout {
            if obsidian { 17. } else { 18. }
        } else if focus_layout {
            14.5
        } else {
            16. - 2. * immersion
        };
        self.text_line_fade(
            s.title,
            g.title,
            title_sz,
            600,
            0xff000000 | (s.text_color & 0xffffff),
            head_align,
        );
        if !s.mini {
            let artist_col = if obsidian { 0x9E000000 | (s.text_color & 0xffffff) } else { secondary };
            let artist_sz = if fluid_layout || side_layout {
                if obsidian { 13.0 } else { 12.0 }
            } else {
                12.0
            };
            if separated_layout && g.artist.w > 0. {
                // 布局 2「宽幅歌词」：歌手与音频输出设备在同一行并排呈现，避免向下撞到细分隔线或被狭小宽度截断。
                let dev_name = s.audio_device.filter(|name| !name.trim().is_empty()).map(clean_audio_device_name);
                let artist_max = if dev_name.is_some() {
                    (g.artist.w * 0.54).max(60.)
                } else {
                    g.artist.w
                };
                let artist_drawn = self.elided_line(s.artist, artist_max, artist_sz as f32, 400);
                let aw = self.text.measure_weighted(&artist_drawn, artist_sz as f32, 400);
                self.text_at(
                    &artist_drawn,
                    Rect::new(g.artist.x, g.artist.y, aw + 4., g.artist.h),
                    artist_sz,
                    400,
                    artist_col,
                    0.,
                );
                if let Some(cleaned) = dev_name {
                    let dev_x = g.artist.x + aw + 10.;
                    let dev_w = (g.artist.x + g.artist.w - dev_x).max(0.);
                    if dev_w > 28. {
                        let dev_col = if obsidian { 0x7AFFFFFF } else { 0xA8FFFFFF };
                        self.headphones(
                            Rect::new(dev_x, g.artist.y + (g.artist.h - 11.) * 0.5, 11., 11.),
                            dev_col,
                        );
                        self.text_line_fade(
                            cleaned,
                            Rect::new(dev_x + 15., g.artist.y, dev_w - 15., g.artist.h),
                            11.5,
                            400,
                            dev_col,
                            0.,
                        );
                    }
                }
            } else {
                self.text_line_fade(
                    s.artist,
                    g.artist,
                    artist_sz,
                    400,
                    artist_col,
                    head_align,
                );
                if !focus_layout {
                    if let Some(device) = s.audio_device.filter(|name| !name.trim().is_empty()) {
                        let row_gap = if obsidian { 4. } else { 5. };
                        let row_right = if fluid_layout && g.lyric.x > g.artist.x {
                            g.lyric.x - 16.
                        } else {
                            g.artist.x + g.artist.w
                        };
                        let row = Rect::new(
                            g.artist.x,
                            g.artist.y + g.artist.h + row_gap,
                            (row_right - g.artist.x).max(40.),
                            18.,
                        );
                        let dev_col = if obsidian { 0x76FFFFFF } else { 0xA8FFFFFF };
                        self.headphones(
                            Rect::new(row.x, row.y + (row.h - 11.5) * 0.5, 11.5, 11.5),
                            dev_col,
                        );
                        let cleaned = clean_audio_device_name(device);
                        let text_box = Rect::new(row.x + 16., row.y, (row.w - 16.).max(20.), row.h);
                        self.text_line_fade(cleaned, text_box, 12.0, 400, dev_col, 0.);
                    }
                }
            }
        }
        if separated_layout && g.lyric.w > 0. {
            // 「宽幅歌词」顶部信息带与全宽歌词剧场之间的极细居中渐隐分隔线
            let div = Rect::new(20., 73., (w - 40.).max(40.), 1.0);
            let sep_line = Gradient::new_linear((div.x, div.y), (div.x + div.w, div.y)).with_stops([
                (0.0, color(0x00FFFFFF)),
                (0.5, color(0x24FFFFFF)),
                (1.0, color(0x00FFFFFF)),
            ]);
            self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &sep_line, None, &RoundedRect::from_rect(vr(div), 0.5));
        }
        if fluid_layout {
            self.obsidian_lyrics(&g, s);
        } else if immersion > 0.5 {
            let size = (s.font_size + 2.) + (s.font_size + 6.).clamp(20., 23.) * immersion
                - (s.font_size + 2.) * immersion;
            let chars = s.lyric.chars().collect::<Vec<_>>();
            let mut split = chars.len();
            if self.text.measure_weighted(s.lyric, size as f32, 500) > g.lyric.w {
                let (mut low, mut high) = (1, chars.len());
                while low < high {
                    let n = (low + high + 1) / 2;
                    let part = chars[..n].iter().collect::<String>();
                    if self.text.measure_weighted(&part, size as f32, 500) <= g.lyric.w {
                        low = n
                    } else {
                        high = n - 1
                    }
                }
                split = low;
                if let Some(i) = chars[..split].iter().rposition(|c| c.is_whitespace()) {
                    if i > split / 2 {
                        split = i;
                    }
                }
            }
            let first = chars[..split].iter().collect::<String>();
            let second = chars[split..].iter().collect::<String>();
            let rows = if second.trim().is_empty() { 1 } else { 2 };
            let line = 30.;
            let context = (1. - s.controls_opacity) as f32;
            let next = if s.next_context != s.secondary {
                s.next_context
            } else {
                ""
            };
            let text = lyric_core::music_layout::immersive_text_geometry(
                g.height,
                rows,
                !s.previous_context.is_empty(),
                !s.secondary.is_empty(),
                !next.is_empty(),
                s.controls_opacity,
            );
            let mut band = g.lyric;
            band.y = text.current_y;
            if context > 0.001 {
                self.clip(Rect::new(0., 0., w, g.height), 0., context);
                self.text_line(
                    s.previous_context,
                    Rect::new(24., text.previous_y, w - 48., 18.),
                    12.,
                    400,
                    0x60000000 | (s.text_color & 0xffffff),
                );
                self.text_line(
                    next,
                    Rect::new(24., text.next_y, w - 48., 22.),
                    14.,
                    400,
                    0x78000000 | (s.text_color & 0xffffff),
                );
                self.canvas.pop_layer();
            }
            let mut lyric = *s;
            if rows == 1 {
                lyric.highlight = s.highlight;
                self.music_lyric(
                    &first,
                    Rect::new(band.x, band.y, band.w, line),
                    size,
                    0.,
                    s.text_color,
                    &lyric,
                );
            } else {
                let weight = split as f64 / chars.len().max(1) as f64;
                lyric.highlight = (s.highlight / weight.max(0.001)).clamp(0., 1.);
                self.music_lyric(
                    &first,
                    Rect::new(band.x, band.y, band.w, line),
                    size,
                    0.,
                    s.text_color,
                    &lyric,
                );
                lyric.highlight = ((s.highlight - weight) / (1. - weight).max(0.001)).clamp(0., 1.);
                self.music_lyric(
                    second.trim(),
                    Rect::new(band.x, band.y + line + 2., band.w, line),
                    size,
                    0.,
                    s.text_color,
                    &lyric,
                );
            }
            self.text_at(
                s.secondary,
                Rect::new(g.secondary.x, text.secondary_y, g.secondary.w, 18.),
                10.5,
                400,
                secondary,
                0.,
            );
        } else if g.lyric.w > 0. {
            let lyric_sz = if focus_layout {
                19.0_f64.max(s.font_size + 5.0)
            } else if separated_layout {
                18.0_f64.max(s.font_size + 4.0)
            } else {
                s.font_size + 2.
            };
            if focus_layout && obsidian && !s.previous_context.is_empty() && !s.mini {
                let prev_y = (g.lyric.y - 20.).max(67.);
                self.text_line_fade(
                    s.previous_context,
                    Rect::new(24., prev_y, (w - 48.).max(40.), 18.),
                    12.0,
                    400,
                    0x62000000 | (s.text_color & 0xffffff),
                    0.5,
                );
            }
            self.music_lyric(s.lyric, g.lyric, lyric_sz, g.align, s.text_color, s);
        }
        if !s.mini {
            if !fluid_layout && immersion <= 0.5 && g.secondary.w > 0. {
                let sec_col = if obsidian {
                    0x88000000 | (s.text_color & 0xffffff)
                } else {
                    secondary
                };
                self.text_line_fade(s.secondary, g.secondary, 12.5, 400, sec_col, g.align);
            }
            if obsidian && !fluid_layout && s.has_track {
                let wave_rgb = s.progress_color & 0xffffff;
                let meter_color = if wave_rgb != 0xffffff && wave_rgb != 0xddf6ff {
                    0xff000000 | crate::cover_color::mix(wave_rgb, 0xFFE0A8, 0.45)
                } else {
                    dotisle_render::tokens::ThemeTokens::DARK.sem_music
                };
                let (wx, wy) = if g.status_dot.w > 0. {
                    (g.status_dot.x, g.status_dot.y + g.status_dot.h * 0.5)
                } else {
                    (w - 40., 36.)
                };
                self.paint_wave_bars(wx, wy, meter_color, 2.1, 3.5, [6., 11., 16., 11., 6.], s);
            } else if !obsidian && g.status_text.w > 0. {
                let status = if !s.has_track {
                    "等待播放"
                } else if s.playing {
                    "正在播放"
                } else {
                    "已暂停"
                };
                if (side_layout || separated_layout) && light_field_mode {
                    let wave_rgb = s.progress_color & 0xffffff;
                    let active_wave = if wave_rgb != 0xFFFFFF && wave_rgb != 0xDDF6FF {
                        0xEB000000 | crate::cover_color::mix(wave_rgb, 0xFFFFFF, 0.35)
                    } else {
                        0xEBF2FAFF
                    };
                    let paused_wave = 0x70FFFFFF;
                    let status_ink = 0xCCFFFFFF;
                    for (i, bh) in [5.5, 9., 6.].iter().enumerate() {
                        let fallback_pulse = if s.animate {
                            0.42 + 0.56 * ((s.time_ms / 240. + i as f64 * 1.35).sin().abs())
                        } else {
                            0.65
                        };
                        let sc = if s.playing {
                            s.activity_scales[i].max(fallback_pulse)
                        } else {
                            0.42
                        };
                        let h = bh * sc;
                        self.fill(
                            Rect::new(
                                g.status_dot.x + i as f64 * 3.5,
                                g.status_text.y + g.status_text.h / 2. - h / 2.,
                                1.8,
                                h,
                            ),
                            0.9,
                            if s.playing { active_wave } else { paused_wave },
                        );
                    }
                    let tx = g.status_dot.x + 15.;
                    let tw = (g.status_text.x + g.status_text.w - tx).max(20.);
                    self.text_line(
                        status,
                        Rect::new(tx, g.status_text.y, tw, g.status_text.h),
                        9.5,
                        500,
                        status_ink,
                    );
                } else if g.align >= 0.5 {
                    let tw = self
                        .text
                        .measure_weighted(status, 9., 400)
                        .min(g.status_text.w);
                    let total = 4. + 6. + tw;
                    let x = g.status_text.x + (g.status_text.w - total) * 0.5;
                    let dot = self.status_indicator(
                        status,
                        Rect::new(x, g.status_dot.y, 4., 4.),
                        Rect::new(x + 10., g.status_text.y, tw + 2., g.status_text.h),
                    );
                    self.fill(dot, dot.w / 2., s.progress_color);
                    self.text_line(
                        status,
                        Rect::new(x + 10., g.status_text.y, tw + 2., g.status_text.h),
                        9.,
                        400,
                        secondary,
                    );
                } else {
                    let dot = self.status_indicator(status, g.status_dot, g.status_text);
                    self.fill(dot, dot.w / 2., s.progress_color);
                    self.text_line(status, g.status_text, 9., 400, secondary);
                }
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
        let rail = if s.seek_offer {
            0x2e000000 | (s.component_color & 0xffffff)
        } else {
            0x48000000 | (s.component_color & 0xffffff)
        };
        // The same shared painter keeps the island and the control centre previews identical.
        let look = dotisle_render::progress::Look {
            fg: s.component_color,
            track: rail,
            dot: 0x8a000000 | (s.component_color & 0xffffff),
        };
        let wave = if s.animate {
            s.play_shape.clamp(0., 1.)
        } else {
            0.
        };
        let phase = if s.animate {
            s.time_ms / 1000. * 2.
        } else {
            0.
        };
        let spin = if s.progress_thumb_spin && s.animate {
            s.time_ms / 1000. * 0.25
        } else {
            0.
        };
        let thumb = if s.pressed == 10 { 16. } else { 14. };
        let light_field_bar = matches!(s.material, Material::LightField | Material::Acrylic);
        let progress_active = s.hover == 10 || s.pressed == 10;
        if g.track.w > 0. {
            if obsidian {
                self.fill(
                    g.track,
                    g.track.h * 0.5,
                    if progress_active && !s.seek_offer { 0x30ffffff } else { 0x1fffffff },
                );
                let progress_width = g.track.w * s.progress.clamp(0., 1.);
                if !s.seek_offer && progress_width > 0. {
                    let fill = Rect::new(g.track.x, g.track.y, progress_width, g.track.h);
                    let light = Gradient::new_linear((fill.x, fill.y), (fill.x + fill.w, fill.y))
                        .with_stops([color(0xFFFFE0A8), color(0xFFFFFFFF)]);
                    self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &light, None,
                        &RoundedRect::from_rect(vr(fill), (fill.h * 0.5).min(fill.w * 0.5)));
                }
            } else {
                paint_playback_progress(&mut self.canvas, g.track, s.progress, phase, thumb, wave, spin,
                    look, s.progress_bar, s.progress_thumb, s.progress_glow && !s.seek_offer,
                    light_field_bar, progress_active, s.pressed == 10);
            }
            let time_ink = if obsidian { 0x8CFFFFFF } else { secondary };
            self.text_line(&time(s.elapsed), g.elapsed, 12., 400, time_ink);
            self.text_at(
                &if s.duration > 0. {
                    format!("−{}", time((s.duration - s.elapsed).max(0.)))
                } else {
                    "--:--".into()
                },
                g.total,
                12.,
                400,
                time_ink,
                1.,
            );
            if s.seek_offer && g.progress_hit.w > 0. {
                let tones = self.m3(s);
                let r = g.seek_chip;
                if s.seek_confirm {
                    let (cancel, confirm) = lyric_core::music_layout::seek_confirm_pair(r);
                    let fb_cancel = s.feedback.get(14).copied().unwrap_or(0.);
                    let fb_confirm = s.feedback.get(15).copied().unwrap_or(0.);
                    self.fill(
                        cancel,
                        cancel.h / 2.,
                        0xff000000 | tones.secondary_container,
                    );
                    if fb_cancel > 0.001 {
                        self.fill(
                            cancel,
                            cancel.h / 2.,
                            ((fb_cancel * 255.) as u32) << 24
                                | (tones.on_secondary_container & 0xffffff),
                        );
                    }
                    self.text_at(
                        "取消",
                        cancel,
                        12.,
                        600,
                        0xff000000 | tones.on_secondary_container,
                        0.5,
                    );
                    self.fill(confirm, confirm.h / 2., 0xff000000 | tones.primary);
                    if fb_confirm > 0.001 {
                        self.fill(
                            confirm,
                            confirm.h / 2.,
                            ((fb_confirm * 255.) as u32) << 24 | (tones.on_primary & 0xffffff),
                        );
                    }
                    self.text_at(
                        "查看说明",
                        confirm,
                        12.,
                        600,
                        0xff000000 | tones.on_primary,
                        0.5,
                    );
                } else {
                    let fb = s.feedback.get(14).copied().unwrap_or(0.);
                    self.fill(r, r.h / 2., 0xff000000 | tones.secondary_container);
                    if fb > 0.001 {
                        self.fill(
                            r,
                            r.h / 2.,
                            ((fb * 255.) as u32) << 24 | (tones.on_secondary_container & 0xffffff),
                        );
                    }
                    self.text_at(
                        "连接说明",
                        Rect::new(r.x, r.y, r.w, r.h),
                        12.,
                        600,
                        0xff000000 | tones.on_secondary_container,
                        0.5,
                    );
                }
            }
        }
        for (id, r) in g.buttons {
            // A1 paints the three transport keys plus heart/translate/volume; the old
            // shuffle and settings targets stay addressable for classic materials only.
            if r.w <= 0. || (obsidian && matches!(id, 2 | 7)) {
                continue;
            }
            if obsidian && id == 9 {
                if !s.favorite_enabled {
                    continue;
                }
                let hot = s.hover == id || s.pressed == id;
                if hot {
                    self.fill(r, r.h * 0.5, 0x14FFFFFF);
                }
                let icon = Rect::new(r.x + (r.w - 20.) * 0.5, r.y + (r.h - 20.) * 0.5, 20., 20.);
                self.heart_filled(icon, 0xFFFF375F);
                continue;
            }
            if obsidian && id == 6 {
                if !s.translation_button {
                    continue;
                }
                let hot = s.hover == id || s.pressed == id;
                if s.translation_enabled || hot {
                    self.fill(r, r.h * 0.5, if hot { 0x2EFFFFFF } else { 0x1FFFFFFF });
                }
                let icon = Rect::new(r.x + (r.w - 18.) * 0.5, r.y + (r.h - 18.) * 0.5, 18., 18.);
                self.lyric_bubble_icon(
                    icon,
                    if s.translation_enabled { 0xFFFFFFFF } else { 0x99FFFFFF },
                );
                continue;
            }
            self.button(id, r, s);
        }
        if obsidian {
            let rail = g.volume_rail;
            self.fill(rail, rail.h * 0.5, 0x28FFFFFF);
            // No invented fallback: an unavailable endpoint paints an empty rail and
            // only the real endpoint level (or the explicit preview fixture) fills it.
            let level = if s.volume_muted {
                Some(0.)
            } else {
                s.volume_level.map(|v| v as f64 / 100.)
            };
            if let Some(level) = level.filter(|level| *level > 0.001) {
                self.fill(
                    Rect::new(rail.x, rail.y, rail.w * level, rail.h),
                    rail.h * 0.5,
                    0xFFFFFFFF,
                );
            }
        }
        if s.translation_tooltip
            && (s.hover == 16
                || s.hover == 17
                || (s.hover == 6 && s.translation_button))
        {
            let anchor = if s.hover == 17 { 16 } else { s.hover };
            if let Some((_, r)) = g.buttons.iter().find(|(id, _)| *id == anchor) {
                let label=if s.hover==16||s.hover==17 {match s.volume_level {Some(level)=>format!("拖动或滚轮调节音量 · {level}%{}",if s.volume_muted{" · 静音"}else{""}),None=>"暂无可用的音频设备".into()}}else if s.translation_enabled{"隐藏翻译 · 已开启".into()}else{"显示翻译 · 已关闭".into()};
                let tw=if s.hover==16||s.hover==17{if s.volume_muted{224.}else{196.}}else{128.};
                let x=(r.x+r.w/2.-tw/2.).clamp(12.,w-tw-12.);
                let tip=Rect::new(x,r.y-38.,tw,30.);
                self.fill(tip,10.,0xffe9edef);
                self.text_at(&label,Rect::new(tip.x,tip.y+6.,tip.w,18.),11.,500,0xff20272b,0.5);
            }
        }
        self.canvas.pop_layer();
    }
    /// A1 magnetic dock: one dark 236×38 pill, an active music capsule and real
    /// module glyphs. It is painted outside the card clip and shares production hit ids.
    fn music_dock(&mut self, d: &lyric_core::dock_layout::DockGeometry, s: &Scene<'_>) {
        self.canvas.draw_blurred_rounded_rect(
            Affine::translate((0., 8.)),
            vr(d.rect),
            color(0x66000000),
            d.rect.h * 0.5,
            10.,
        );
        self.fill(d.rect, d.rect.h * 0.5, 0xE6181615);
        let edge = Gradient::new_linear((d.rect.x, d.rect.y), (d.rect.x, d.rect.y + d.rect.h))
            .with_stops([(0., color(0x28FFFFFF)), (0.55, color(0x0AFFFFFF)), (1., color(0x12FFFFFF))]);
        self.canvas.stroke(&Stroke::new(1.), Affine::IDENTITY, &edge, None,
            &RoundedRect::from_rect(vr(d.rect), d.rect.h * 0.5));
        let rim = Rect::new(d.rect.x + 26., d.rect.y + 1., d.rect.w - 52., 1.);
        let rim_light = Gradient::new_linear((rim.x, rim.y), (rim.x + rim.w, rim.y))
            .with_stops([(0., color(0x00FFFFFF)), (0.5, color(0x38FFFFFF)), (1., color(0x00FFFFFF))]);
        self.canvas.fill(Fill::NonZero, Affine::IDENTITY, &rim_light, None, &vr(rim));

        use lyric_core::dock_layout::DockAction;
        let hover = |id: i32| s.hover == id || s.pressed == id;
        let active = s.dock_selected;
        let highlight = |this: &mut Self, rect: Rect| {
            this.fill(rect, rect.h * 0.5, 0x2AFFFFFF);
            this.outline(rect, rect.h * 0.5, 0x3DFFFFFF, 1.0);
        };
        let music_active = active == Some(DockAction::Music);
        if music_active {
            highlight(self, d.music);
        } else if hover(crate::DOCK_MUSIC) {
            self.fill(d.music, d.music.h * 0.5, 0x16FFFFFF);
        }
        let music_ink = if music_active { 0xffffffff } else { 0xB8ECEEF2 };
        let music_label = "音乐";
        let music_tw = self.text.measure_weighted(music_label, 11.5, 600);
        let note_sz = 13.0;
        let gap = 5.0;
        let group_w = note_sz + gap + music_tw;
        let group_x = d.music.x + (d.music.w - group_w) * 0.5;
        self.a1_music_note(
            Rect::new(group_x, d.music.y + (d.music.h - note_sz) * 0.5, note_sz, note_sz),
            music_ink,
        );
        self.text_at(
            music_label,
            Rect::new(group_x + note_sz + gap, d.music.y, music_tw + 2., d.music.h),
            11.5,
            600,
            music_ink,
            0.,
        );

        let ink = 0xB8ECEEF2;
        if active == Some(DockAction::Focus) {
            highlight(self, d.focus);
        } else if hover(crate::DOCK_FOCUS) {
            self.fill(d.focus, d.focus.h * 0.5, 0x16FFFFFF);
        }
        self.dock_timer_icon(
            Rect::new(
                d.focus.x + (d.focus.w - 13.) * 0.5,
                d.focus.y + (d.focus.h - 13.5) * 0.5,
                13.,
                13.5,
            ),
            ink,
        );

        if active == Some(DockAction::Todo) {
            highlight(self, d.todo);
        } else if hover(crate::DOCK_TODO) {
            self.fill(d.todo, d.todo.h * 0.5, 0x16FFFFFF);
        }
        self.dock_check_tile(
            Rect::new(
                d.todo.x + (d.todo.w - 13.) * 0.5,
                d.todo.y + (d.todo.h - 13.) * 0.5,
                13.,
                13.,
            ),
            ink,
        );

        if active == Some(DockAction::Resident) {
            highlight(self, d.resident);
        } else if hover(crate::DOCK_RESIDENT) {
            self.fill(d.resident, d.resident.h * 0.5, 0x16FFFFFF);
        }
        let sq = 5.4;
        let gap = 2.4;
        let gx = d.resident.x + (d.resident.w - (sq * 2. + gap)) * 0.5;
        let gy = d.resident.y + (d.resident.h - (sq * 2. + gap)) * 0.5;
        for row in 0..2 {
            for col in 0..2 {
                self.fill(
                    Rect::new(gx + col as f64 * (sq + gap), gy + row as f64 * (sq + gap), sq, sq),
                    1.6,
                    ink,
                );
            }
        }
        self.fill(d.divider, 0.5, 0x26FFFFFF);
        if active == Some(DockAction::ControlCenter) {
            highlight(self, d.control);
        } else if hover(crate::DOCK_CONTROL) {
            self.fill(d.control, d.control.h * 0.5, 0x16FFFFFF);
        }
        self.dock_toggle_icon(
            Rect::new(
                d.control.x + (d.control.w - 13.5) * 0.5,
                d.control.y + (d.control.h - 12.5) * 0.5,
                13.5,
                12.5,
            ),
            ink,
        );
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

    fn dock_timer_icon(&mut self, r: Rect, ink: u32) {
        // 精致秒表图标：顶冠小圆钮 + 清晰描边圆表盘 + 居中圆帽时针。
        let cx = r.x + r.w * 0.5;
        let dial_r = (r.w.min(r.h - 2.6) * 0.5).max(4.0);
        let cy = r.y + r.h - dial_r - 0.6;
        let cap_w = (dial_r * 0.86).max(4.0);
        self.fill(Rect::new(cx - cap_w * 0.5, r.y + 0.2, cap_w, 1.5), 0.75, ink);
        self.canvas.stroke(
            &Stroke::new(1.45),
            Affine::IDENTITY,
            color(ink),
            None,
            &Circle::new((cx, cy), dial_r - 0.7),
        );
        let mut hands = BezPath::new();
        hands.move_to((cx, cy - dial_r * 0.56));
        hands.line_to((cx, cy));
        hands.line_to((cx + dial_r * 0.44, cy + dial_r * 0.28));
        self.canvas.stroke(
            &Stroke::new(1.4).with_caps(Cap::Round).with_join(Join::Round),
            Affine::IDENTITY,
            color(ink),
            None,
            &hands,
        );
    }

    fn dock_check_tile(&mut self, r: Rect, ink: u32) {
        let side = r.w.min(r.h);
        let tile = Rect::new(r.x + (r.w - side) * 0.5, r.y + (r.h - side) * 0.5, side, side);
        self.canvas.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            color(ink),
            None,
            &RoundedRect::from_rect(vr(tile), 3.4),
        );
        let mut check = BezPath::new();
        check.move_to((tile.x + tile.w * 0.26, tile.y + tile.h * 0.52));
        check.line_to((tile.x + tile.w * 0.43, tile.y + tile.h * 0.69));
        check.line_to((tile.x + tile.w * 0.75, tile.y + tile.h * 0.33));
        self.canvas.stroke(
            &Stroke::new(1.85).with_caps(Cap::Round).with_join(Join::Round),
            Affine::IDENTITY,
            color(0xFF141517),
            None,
            &check,
        );
    }

    fn dock_toggle_icon(&mut self, r: Rect, ink: u32) {
        // 极简双开关图标：上开（实心轨道 + 右侧镂空拨钮），下关（细描边空心轨道 + 左侧拨钮），严格居中对齐。
        let h = 5.2;
        let gap = 2.4;
        let total_h = h * 2. + gap;
        let oy = r.y + (r.h - total_h) * 0.5;
        let top = Rect::new(r.x, oy, r.w, h);
        let bottom = Rect::new(r.x, oy + h + gap, r.w, h);
        self.fill(top, h * 0.5, ink);
        let knob = h - 2.2;
        self.fill(
            Rect::new(top.x + top.w - knob - 1.1, top.y + 1.1, knob, knob),
            knob * 0.5,
            0xFF141517,
        );
        self.outline(bottom, h * 0.5, ink, 1.25);
        self.fill(
            Rect::new(bottom.x + 1.4, bottom.y + (h - knob) * 0.5, knob, knob),
            knob * 0.5,
            ink,
        );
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
        // Keep the taskbar tool-card painter on the same legacy geometry as App hit testing.
        let a1_panel = !s.layout.is_taskbar()
            && s.material == Material::Acrylic
            && !s.dynamic_high_contrast;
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
        } else {
            self.music_expanded(s)
        }
    }
    fn satellite(&mut self, s: &Scene<'_>) {
        let mut compact = *s;
        compact.expressive_dark = true;
        let s = &compact;
        let r = s.layout.satellite();
        let reveal = (1. - s.frame.card_reveal / 0.06).clamp(0., 1.);
        if reveal <= 0. {
            return;
        }
        self.clip(
            Rect::new(r.x - 24., r.y - 24., r.w + 48., r.h + 48.),
            0.,
            reveal as f32,
        );
        let tones = self.m3(s);
        let mut surface = Self::surface_spec(s);
        surface.reveal = 0.;
        surface.overlay = 0.;
        self.canvas.draw_blurred_rounded_rect(
            Affine::translate((0., 5.)),
            vr(r),
            color(0x38000000),
            r.h / 2.,
            22. / 3.,
        );
        self.material_surface(r, r.h / 2., surface);
        if let Some((progress, elapsed)) = s.auxiliary_timer {
            crate::liquid_timer::paint_rising(
                &mut self.canvas,
                vr(r),
                r.h / 2.,
                progress,
                elapsed,
                0xff000000 | tones.primary,
                s.animate,
            );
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

    /// 统一绘制 A2 弹窗左缘 `40×40 r=12` 语义色 20% 透明底容器（§5.1 无描边无光晕）。
    fn paint_a2_icon_tile(&mut self, r: Rect, sem_color: u32, icon_y: f64) -> Rect {
        let tk = dotisle_render::tokens::ThemeTokens::DARK;
        let tile = Rect::new(
            r.x + dotisle_render::tokens::A2_PAD,
            icon_y,
            dotisle_render::tokens::A2_ICON_SIZE,
            dotisle_render::tokens::A2_ICON_SIZE,
        );
        self.fill(tile, dotisle_render::tokens::A2_ICON_RADIUS, tk.sem_icon_bg(sem_color));
        tile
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
        // §5.1：40×40 r=12 accent 20% 底，无描边无光晕；20px 盾牌对勾 icon。
        self.fill(g.icon, dotisle_render::tokens::A2_ICON_RADIUS, tk.sem_icon_bg(tk.accent));
        let glyph = Rect::new(g.icon.x + (g.icon.w - 20.) / 2., g.icon.y + (g.icon.h - 20.) / 2., 20., 20.);
        if copied {
            self.icon(Icon::Check, glyph, tk.accent);
        } else {
            self.shield_check_glyph(glyph, tk.accent);
        }
        self.text_line(&source, g.source, 12.0, 400, 0x99ffffff);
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
        self.draw_tracked_text(&shown, g.digits, size, 600, tk.text_primary, size as f64 * 0.04);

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
        self.text_line(&title, Rect::new(title_x, r.y + 24., title_w, 22.), 15.0, 600, tk.text_primary);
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
            self.text_line(label, Rect::new(tx, cell.y + 7., tw, 17.), 12.0, 400, 0x99ffffff);
            let value_text = Self::quota_label(Some(val));
            self.text_line(&value_text, Rect::new(tx, cell.y + 25., tw, 24.), 20.0, 600, tone);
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
            self.text_line(&title, Rect::new(text_x, r.y + 24., w, 22.), 15.0, 600, tk.text_primary);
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
        let ink = tk.text_primary;
        let muted = 0x99ffffff_u32;
        let wellness = matches!(a.icon.as_str(), "WaterReminder" | "StandReminder");
        let device = matches!(a.icon.as_str(), "Headphones" | "Speaker" | "Mouse" | "Keyboard" | "Gamepad" | "Usb");
        let weather = matches!(a.icon.as_str(), "Rain" | "Snow" | "Sun");
        let icon_y = r.y + (r.h - dotisle_render::tokens::A2_ICON_SIZE) / 2.;
        let glyph = if a.hydration.is_some() {
            let tile = hydration_icon_tile(r);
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
                "StandReminder" => tk.sem_health,
                _ if device && a.low => tk.sem_critical,
                _ if device => tk.sem_health,
                _ => tk.accent,
            };
            self.paint_a2_icon_tile(r, sem_bg, icon_y)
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
                    self.fill(Rect::new(x + 8., y + 1., 4., 4.), 2., tk.sem_health);
                    for (p0, p1) in [
                        ((10., 7.), (10., 13.)),
                        ((10., 7.), (4., 9.5)),
                        ((10., 7.), (16., 9.5)),
                        ((10., 13.), (5.5, 19.)),
                        ((10., 13.), (14.5, 19.)),
                    ] {
                        self.line((x + p0.0, y + p0.1), (x + p1.0, y + p1.1), tk.sem_health, 1.6);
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
        if wellness {
            if let Some(water) = a.hydration {
                // §5.1.4 喝水：图标外围 44 直径线宽 3 圆环 + 主标题 + 今日 M / G mL + 右侧单主按钮 +250 mL
                let cx = glyph.x + glyph.w / 2.;
                let cy = glyph.y + glyph.h / 2.;
                let frac = (water.drank_ml as f64 / water.goal_ml.max(1) as f64).clamp(0., 1.) * 100.;
                self.quota_arc(cx, cy, 20.5, 3.0, Some(frac), tk.sem_water, tk.sem_icon_bg(tk.sem_water));
                let Some(crate::capsule_alert::WaterLayout { record, .. }) =
                    crate::capsule_alert::WaterLayout::in_card(r) else { return; };
                let title_w = (record.x - text_x - 12.).max(40.);
                let title_y = r.y + (r.h - 42.) / 2.;
                let title = self.elided_line(&a.title, title_w, 15.0, 600);
                self.text_line(&title, Rect::new(text_x, title_y, title_w, 22.), 15.0, 600, ink);
                let amount = format!("今日 {} / {} mL", water.drank_ml, water.goal_ml);
                self.text_line(&amount, Rect::new(text_x, title_y + 22., title_w, 20.), 13.0, 400, muted);
                self.fill(record, record.h / 2., tk.sem_water);
                self.text_at(&format!("+{} mL", water.serving_ml), record, 13.0, 600, 0xff0e0f11, 0.5);
                return;
            }
            // §5.1.4 久坐：标准 80，语义色 sem.health，次按钮 "好"
            let Some(button) = crate::capsule_alert::WellnessLayout::in_card(r).map(|g| g.dismiss) else { return; };
            let title_w = (button.x - text_x - 12.).max(40.);
            let title = self.elided_line(&a.title, title_w, 15.0, 600);
            let title_y = r.y + (r.h - 42.) / 2.;
            self.text_line(&title, Rect::new(text_x, title_y, title_w, 22.), 15.0, 600, ink);
            self.text_line(&a.detail, Rect::new(text_x, title_y + 22., title_w, 20.), 13.0, 400, muted);
            self.fill(button, button.h / 2., 0x1fffffff);
            self.text_at("好", button, 13.0, 500, ink, 0.5);
            return;
        }
        if a.detail.is_empty() {
            if device && !a.trailing.is_empty() && !a.low {
                // §5.1.4 外设紧凑 64：标题 "AirPods Pro" + 行内 "已连接"(13, 60% 白)；右 92% 13/600 + 24 圆环
                let d = 24.;
                let rt = Rect::new(right_edge - d, r.y + (r.h - d) / 2., d, d);
                let pct = a.trailing.trim_end_matches('%').parse::<f64>().ok();
                self.quota_arc(rt.x + d / 2., rt.y + d / 2., d / 2. - 1.2, 2.4, pct, tk.sem_health, tk.sem_icon_bg(tk.sem_health));
                let pct_rect = Rect::new(rt.x - 56., r.y + (r.h - 20.) / 2., 48., 20.);
                self.text_at(&a.trailing, pct_rect, 13.0, 600, tk.sem_health, 1.);

                let (main_name, suffix) = if let Some(s) = a.title.strip_suffix(" 已连接") {
                    (s, "已连接")
                } else if let Some(s) = a.title.strip_suffix(" 已断开") {
                    (s, "已断开")
                } else {
                    (a.title.as_str(), "")
                };
                let max_name_w = (pct_rect.x - text_x - 8.).max(40.);
                let shown_name = self.elided_line(main_name, max_name_w, 15.0, 600);
                let name_w = self.text.measure_weighted(&shown_name, 15.0, 600).min(max_name_w);
                self.text_line(&shown_name, Rect::new(text_x, r.y + (r.h - 22.) / 2., name_w, 22.), 15.0, 600, ink);
                if !suffix.is_empty() && text_x + name_w + 8. < pct_rect.x - 16. {
                    let sx = text_x + name_w + 8.;
                    self.text_line(suffix, Rect::new(sx, r.y + (r.h - 20.) / 2. + 1., pct_rect.x - sx - 4., 20.), 13.0, 400, muted);
                }
            } else if a.low {
                let title_w = (w - 92.).max(40.);
                self.text_line(&a.title, Rect::new(text_x, r.y + (r.h - 22.) / 2., title_w, 22.), 15.0, 600, ink);
                let pill = Rect::new(right_edge - 64., r.y + (r.h - 32.) / 2., 64., 32.);
                self.fill(pill, 16., tk.sem_icon_bg(tk.sem_critical));
                self.text_at(&a.trailing, pill, 13.0, 600, tk.sem_critical, 0.5);
            } else {
                let title_w = if a.trailing.is_empty() { w } else { (w - 64.).max(40.) };
                self.text_line(&a.title, Rect::new(text_x, r.y + (r.h - 22.) / 2., title_w, 22.), 15.0, 600, ink);
                if !a.trailing.is_empty() {
                    self.text_at(&a.trailing, Rect::new(right_edge - 56., r.y + (r.h - 22.) / 2., 56., 22.), 14.0, 600, ink, 1.);
                }
            }
        } else {
            let trailing_pill = weather && !a.trailing.is_empty();
            let title_w = if trailing_pill { (w - 84.).max(40.) } else { w };
            let title = self.elided_line(&a.title, title_w, 15.0, 600);
            self.text_line(&title, Rect::new(text_x, r.y + 15., title_w, 22.), 15.0, 600, ink);
            for (i, line) in a.detail.lines().take(2).enumerate() {
                let line = self.elided_line(line, title_w, 12.0, 400);
                self.text_line(&line, Rect::new(text_x, r.y + 41. + i as f64 * 20., title_w, 18.), 12.0, 400, muted);
            }
            if trailing_pill {
                let pill = Rect::new(right_edge - 72., r.y + (r.h - 32.) / 2., 72., 32.);
                self.fill(pill, 16., tk.sem_icon_bg(tk.accent));
                self.text_at(&a.trailing, pill, 13.0, 600, tk.accent, 0.5);
            }
            if a.icon.starts_with("Message:") {
                self.fill(Rect::new(right_edge - 6., r.y + r.h / 2. - 3., 6., 6.), 3., tk.sem_health);
            }
        }
    }
    fn notification_content(&mut self, n: &crate::notifications::Notice, r: Rect, dark: bool) {
        let tones = self
            .m3_cache
            .map(|(_, _, c)| c)
            .unwrap_or_else(|| dotisle_domain::dynamic_color::scheme(0x496b55, dark));
        // 统一升级图标容器：居中 42x42 圆角玻璃徽章 + 柔光描边，视觉更稳重立体
        let icon = Rect::new(r.x + 18., r.y + (r.h - 42.) / 2., 42., 42.);
        self.canvas.draw_blurred_rounded_rect(
            Affine::translate((0., 2.)),
            vr(icon),
            color(0x28000000),
            12.,
            4.5,
        );
        if let Some(kind) = n.app_id.strip_prefix("LyricIsland.Device.") {
            let tones = self
                .m3_cache
                .map(|(_, _, c)| c)
                .unwrap_or_else(|| dotisle_domain::monet::scheme(0x496b55, dark));
            self.fill(icon, 13., 0xff000000 | tones.secondary_container);
            self.device_glyph(
                Rect::new(icon.x + 8., icon.y + 8., 26., 26.),
                kind,
                0xff000000 | tones.on_secondary_container,
            );
        } else if let Some(im) = self.notification_icon.clone() {
            self.image(&im, icon, 11., 1.);
        } else {
            self.fill(icon, 11., 0xff3188ee);
            self.text_at(
                &n.app_name.chars().next().unwrap_or('•').to_string(),
                Rect::new(icon.x, icon.y + 3., 42., 34.),
                22.,
                600,
                0xffffffff,
                0.5,
            );
        }
        self.outline(icon, 11., 0x2AFFFFFF, 0.75);
        // 计算正文实际换行，动态按文本组总高垂直居中（修复通知内容视觉偏上）
        let text_x = r.x + 74.;
        let text_w = (r.w - 102.).max(60.);
        let lines = if n.body.trim().is_empty() {
            Vec::new()
        } else {
            self.wrap(&n.body, 12.5, text_w)
        };
        let shown_lines = lines.len().min(2);
        let text_h = match shown_lines {
            0 => 38.,
            1 => 59.,
            _ => 76.,
        };
        let top = r.y + ((r.h - text_h) * 0.5).max(8.);
        self.text_line(
            &n.app_name,
            Rect::new(text_x, top, (r.w - 166.).max(40.), 16.),
            11.5,
            500,
            0xb8000000 | (tones.on_surface_variant & 0xffffff),
        );
        self.text_line(
            "现在",
            Rect::new(r.x + r.w - 74., top + 1., 34., 14.),
            10.,
            400,
            0xa8000000 | (tones.on_surface_variant & 0xffffff),
        );
        let close_box = Rect::new(r.x + r.w - 34., top - 2., 20., 20.);
        self.fill(close_box, 10., 0x14FFFFFF);
        self.icon(
            Icon::Close,
            Rect::new(close_box.x + 3., close_box.y + 3., 14., 14.),
            0xd0000000 | (tones.on_surface_variant & 0xffffff),
        );
        self.text_line(
            &n.title,
            Rect::new(text_x, top + 17., text_w, 21.),
            14.5,
            600,
            0xff000000 | tones.on_surface,
        );
        for (i, line) in lines.iter().take(2).enumerate() {
            self.text_line(
                line,
                Rect::new(text_x, top + 40. + i as f64 * 16.5, text_w, 18.),
                12.5,
                400,
                0xd8000000 | (tones.on_surface_variant & 0xffffff),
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
        n: &crate::notifications::Notice,
        width: f64,
    ) -> Result<f64> {
        Ok(if n.body.trim().is_empty() {
            68.
        } else if self.wrap(&n.body, 12.5, (width - 102.).max(60.)).len() <= 1 {
            84.
        } else {
            98.
        })
    }
    fn osd_content(&mut self, n: &crate::notifications::Notice, r: Rect, dark: bool) {
        if n.app_id == "LyricIsland.Greeting" {
            let tones = self
                .m3_cache
                .map(|(_, _, c)| c)
                .unwrap_or_else(|| dotisle_domain::monet::scheme(0x496b55, dark));
            let accent = 0xff000000 | tones.primary;
            let badge = Rect::new(r.x + 12., r.y + (r.h - 26.) / 2., 26., 26.);
            self.fill(badge, 8., 0x18FFFFFF);
            self.outline(badge, 8., 0x28FFFFFF, 0.7);
            self.icon(
                Icon::Island,
                Rect::new(badge.x + 4., badge.y + 4., 18., 18.),
                accent,
            );
            self.text_line(
                &n.title,
                Rect::new(r.x + 46., r.y + (r.h - 19.) / 2. - 0.5, 76., 20.),
                13.,
                600,
                0xff000000 | tones.on_surface,
            );
            self.text_line(
                &n.body,
                Rect::new(r.x + 122., r.y + (r.h - 16.) / 2., (r.w - 134.).max(40.), 16.),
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
        let icon = Rect::new(r.x + 12., r.y + (r.h - 30.) / 2., 30., 30.);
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
            &n.title,
            Rect::new(r.x + 50., r.y + (r.h - 18.) / 2., 70., 18.),
            12.5,
            600,
            0xff000000 | roles.on_surface,
        );
        self.text_line(
            &n.body,
            Rect::new(r.x + 122., r.y + (r.h - 15.) / 2., (r.w - 134.).max(40.), 15.),
            10.5,
            500,
            tint,
        );
    }
    pub unsafe fn render(&mut self, s: &Scene<'_>, present: bool) -> Result<()> {
        self.paint_scene(s);
        if present {
            crate::frame_stat::tick();
        }
        self.gpu
            .draw(&self.canvas, self.dpi as f64 / 96., present)
            .map_err(err)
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
    fn paint_scene(&mut self, s: &Scene<'_>) {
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
        let music_alpha = if s.transient_only {
            0.
        } else if s.alert.is_some(){
            1.-s.alert_mix
        } else if s.notification.is_some() {
            1. - s.notification_mix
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
            // A1 keeps two shadow layers: a wide low ambient cast and the tight
            // contact shadow. Both stay inside the 24 DIP host margin.
            if a1_shell_active {
                self.canvas.draw_blurred_rounded_rect(
                    Affine::translate((0., 14.)),
                    vr(shape),
                    color(((0x76 as f64 * shadow_mul).round() as u32) << 24),
                    radius,
                    12.,
                );
            }
            // 将外投影晕散半径收束至 24dp 宿主安全边距以内，彻底消除左右与底部矩形裁切黑线并降低离屏开销
            self.canvas.draw_blurred_rounded_rect(
                Affine::translate((0., 3.5)),
                vr(shape),
                shadow,
                radius,
                13. / 3.,
            );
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
        if is_taskbar_widget {
            self.taskbar_widget_surface(shape, radius, s);
        } else if use_a2_popup_shell {
            crate::popup_acrylic::paint_shell(&mut self.canvas, shape, radius);
        } else if a1_shell_active {
            self.a1_shell(shape, radius, curve.as_ref(), 1., state_accent);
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
                    LightFieldCtx {
                        time_ms: s.time_ms,
                        reveal: s.frame.card_reveal,
                        cover_age_ms: s.cover_age_ms,
                        animate: s.animate,
                    },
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
                    LightFieldCtx {
                        time_ms: s.time_ms,
                        reveal: s.frame.card_reveal,
                        cover_age_ms: s.cover_age_ms,
                        animate: s.animate,
                    },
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
                    LightFieldCtx {
                        time_ms: s.time_ms,
                        reveal: s.frame.card_reveal,
                        cover_age_ms: s.cover_age_ms,
                        animate: s.animate,
                    },
                );
                self.canvas.pop_layer();
            }
        } else {
            self.material_surface_impl(
                shape,
                radius,
                surface,
                curve.as_ref(),
                LightFieldCtx {
                    time_ms: s.time_ms,
                    reveal: s.frame.card_reveal,
                    cover_age_ms: s.cover_age_ms,
                    animate: s.animate,
                },
            );
        }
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
                            s.frame.content_offset_y,
                        ))),
                    );
                }
                if s.switching && s.switch_outgoing {
                    let mut old = *s;
                    old.panel = s.previous_panel;
                    let layer = a.collect(|a| a.expanded_view(&old));
                    a.canvas.append(
                        &layer,
                        Some(Affine::translate((
                            s.switch_offset - s.switch_direction * w,
                            s.frame.content_offset_y,
                        ))),
                    );
                }
                let layer = a.collect(|a| a.expanded_view(s));
                a.canvas.append(
                    &layer,
                    Some(Affine::translate((
                        s.switch_offset + s.swipe_offset,
                        s.frame.content_offset_y,
                    ))),
                );
            });
            let scale = (base.w / s.layout.card.w).min(base.h / s.layout.card.h);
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
                    let target_h = if is_mini { 14. } else { s.layout.capsule.h.max(40.) };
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
            self.satellite(&compact);
            self.canvas.pop_layer();
        }
        if let Some(n) = s.notification {
            self.clip(
                shape,
                radius,
                if s.transient_only {
                    1.
                } else {
                    s.notification_mix as f32
                },
            );
            self.notification_content(n, shape, s.expressive_dark);
            self.canvas.pop_layer();
        }
        if let Some(a)=s.alert{
            if a.code.is_some(){
                self.clip(shape,radius,crate::verification_code::content_alpha(shape.h,s.alert_mix));
                self.verification_content(a,crate::verification_code::layout(shape,s.layout.host.w));
            }else{
                self.clip(shape,radius,if s.transient_only{1.}else{s.alert_mix as f32});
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
        if let Some(dock) = s.dock {
            let dock_alpha = expanded_alpha * s.dock_opacity.clamp(0., 1.);
            if dock_alpha > 0.001 {
                self.clip(s.layout.host, 0., dock_alpha as f32);
                self.music_dock(&dock, s);
                self.canvas.pop_layer();
            }
        }
        self.canvas.pop_layer();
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
                self.verification_content(a, crate::verification_code::layout(rect, host.w));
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
            surface.material = Material::Acrylic;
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
    format!("{}:{:02}", s / 60, s % 60)
}
#[derive(Clone, Copy)]
struct LightFieldCtx {
    time_ms: f64,
    reveal: f64,
    cover_age_ms: f64,
    animate: bool,
}
impl Default for LightFieldCtx {
    fn default() -> Self {
        Self { time_ms: 0., reveal: 1., cover_age_ms: 1000., animate: false }
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Material {
    Acrylic,
    LightField,
}
impl Material {
    /// Both capsule modes open the same card and use the same material preference.
    pub fn expanded(settings: &serde_json::Value, _mini: bool) -> Self {
        Self::from_setting(settings["IslandMaterial"].as_str().unwrap_or("Acrylic"))
    }
    pub fn from_setting(value: &str) -> Self {
        match value {
            "Glass" | "LightField" => Self::LightField,
            _ => Self::Acrylic,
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
    /// Independent A1 magnetic dock under the expanded card. `None` means invisible
    /// and click-through; hit routing never guesses a dock where none is painted.
    pub dock: Option<lyric_core::dock_layout::DockGeometry>,
    /// Dock paint alpha. This follows the card reveal while the dock is still
    /// input-gated, so the dock cannot pop into place at settled geometry.
    pub dock_opacity: f64,
    /// The module actually selected in the card, so dock paint and hit agree.
    pub dock_selected: Option<lyric_core::dock_layout::DockAction>,
    /// Real default playback endpoint name, when Core Audio can supply one.
    pub audio_device: Option<&'a str>,
    /// True only when the playing track comes from a verified player whose badge is real.
    pub source_badge: bool,
    pub tool_theme: crate::theme_accent::Accent,
    pub drag_panel: Option<&'a crate::activities::Panel>,
    pub drag_active: bool,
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
    pub swipe_offset: f64,
    pub todo_scroll: f64,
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
    pub previous_compact_secondary: &'a str,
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
    pub practice_move: bool,
    pub favorite_enabled: bool,
    pub has_track: bool,
    pub layout_scale: f64,
    pub activity_scales: [f64; 3],
    pub activity_opacity: f64,
    pub cover_opacity: f64,
    pub cover_age_ms: f64,
    pub outgoing_opacity: f64,
    pub outgoing_y: f64,
    pub taskbar_transparent: bool,
    pub taskbar_light: bool,
    pub taskbar_hovered: bool,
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

fn paint_playback_progress(canvas: &mut VScene, track: Rect, fraction: f64, phase: f64, thumb_size: f64,
    wave: f64, spin: f64, look: dotisle_render::progress::Look, bar: dotisle_render::progress::BarStyle,
    thumb: dotisle_render::progress::ThumbStyle, glow: bool, light_field: bool, progress_active: bool, scrub_pressed: bool) {
    let fraction = fraction.clamp(0., 1.);
    let played = track.w * fraction;
    // 默认风格 (Normal / Thin 且未启用自定义滑块，或标准线条状态) 下启用追光彗星与凝光圆镜；
    // 若用户选择了波浪 (Wavy)、分段、圆点、自定义形状滑块或旋转动画，完整保留原版动效与样式
    let use_lumen_comet = light_field
        && matches!(bar, dotisle_render::progress::BarStyle::Normal | dotisle_render::progress::BarStyle::Thin)
        && thumb == dotisle_render::progress::ThumbStyle::None;
    if use_lumen_comet {
        // 曜光视效（Lumen Glass）进度条：
        // 1) 常态播放：「追光 (Chasing Light)」锥形彗星光束 + 头部弥散光晕（若开启专辑/自定义强调色则柔和融光）
        // 2) 悬停/滑动：「曜光玻璃圆镜 (Condensing Lens)」饱满发光条穿过通透白边圆镜
        let ky = track.y + track.h / 2.;
        let kx = track.x + played;
        let accent_rgb = look.fg & 0xffffff;
        let has_tint = accent_rgb != 0xFFFFFF && accent_rgb != 0xDDF6FF;
        let mix_tint = |base: u32, w: f64| -> u32 {
            if has_tint { crate::cover_color::mix(base, accent_rgb, w) } else { base }
        };
        let glow_tint = mix_tint(0xB8F1FA, 0.72);
        let tail_tint = mix_tint(0xA4DCFF, 0.78);
        let mid_tint = mix_tint(0xD8F2FF, 0.56);
        let rim_tint = mix_tint(0xB8ECFF, 0.68);
        // 极克制暗透底轨（无右端多余点）
        let rail_h = if progress_active || scrub_pressed { 4.2 } else { 3.6 };
        let rail_rect = RoundedRect::from_rect(
            vr(Rect::new(track.x, ky - rail_h / 2., track.w, rail_h)),
            rail_h / 2.,
        );
        canvas.fill(Fill::NonZero, Affine::IDENTITY, color(0x28FFFFFF), None, &rail_rect);

        if progress_active || scrub_pressed {
            // 滑动/悬停态：饱满发光条 + 通透白边液态玻璃圆镜
            if played > 1. {
                canvas.draw_blurred_rounded_rect(
                    Affine::IDENTITY,
                    vr(Rect::new(track.x, ky - 3.6, played, 7.2)),
                    color(0x52000000 | glow_tint),
                    3.6,
                    6.0,
                );
                let grad = Gradient::new_linear((track.x, ky), (kx, ky)).with_stops([
                    (0.00, color(0xEB000000 | tail_tint)),
                    (0.75, color(0xF8000000 | mid_tint)),
                    (1.00, color(0xFFFFFFFF)),
                ]);
                let bar = RoundedRect::from_rect(
                    vr(Rect::new(track.x, ky - 2.5, played, 5.0)),
                    2.5,
                );
                canvas.fill(Fill::NonZero, Affine::IDENTITY, &grad, None, &bar);
            }
            let lens_r = if scrub_pressed { 10.5 } else { 8.5 };
            // 圆镜外围柔光漫射
            let halo = Gradient::new_radial((kx, ky), (lens_r * 1.95) as f32).with_stops([
                (0.0, color(0x3CDDF6FF)),
                (0.55, color(0x18000000 | rim_tint)),
                (1.0, color(0x00000000 | rim_tint)),
            ]);
            canvas.fill(Fill::NonZero, Affine::IDENTITY, &halo, None, &Circle::new((kx, ky), lens_r * 1.95));
            // 半透明冷雾玻璃圆镜本体（可清晰透出底下穿过的发光进度条）
            let lens_body = Gradient::new_radial((kx, ky - lens_r * 0.25), (lens_r * 1.1) as f32).with_stops([
                (0.0, color(0x2EFFFFFF)),
                (0.78, color(0x3C000000 | mid_tint)),
                (1.0, color(0x4CFFFFFF)),
            ]);
            canvas.fill(Fill::NonZero, Affine::IDENTITY, &lens_body, None, &Circle::new((kx, ky), lens_r));
            // 清晰锐利 1.25px 纯白玻璃折射环
            let lens_rim = Gradient::new_linear((kx, ky - lens_r), (kx, ky + lens_r)).with_stops([
                (0.00, color(0xECFFFFFF)),
                (0.50, color(0x8AFFFFFF)),
                (1.00, color(0xDCE2F2FF)),
            ]);
            canvas.stroke(&Stroke::new(1.25), Affine::IDENTITY, &lens_rim, None, &Circle::new((kx, ky), lens_r - 0.6));
        } else if played > 1.5 {
            // 常态播放：「追光」锥形彗星流光束 + 头部弥散光晕
            let breath = 0.88 + 0.12 * (phase * 1.8).sin();
            let glow_w = played.min(34.) * breath;
            canvas.draw_blurred_rounded_rect(
                Affine::IDENTITY,
                vr(Rect::new((kx - glow_w * 0.72).max(track.x), ky - 3.6, glow_w, 7.2)),
                color(0x7C000000 | glow_tint),
                3.6,
                6.8,
            );
            // 构造左细右聚的锥形彗尾 BezPath
            let tail_r = 0.9;
            let head_r = 2.35;
            let x0 = track.x;
            let x1 = (kx - head_r * 0.4).max(x0 + 1.);
            let mut comet = BezPath::new();
            comet.move_to((x0, ky - tail_r));
            comet.line_to((x1, ky - head_r));
            comet.quad_to((kx + head_r * 0.85, ky), (x1, ky + head_r));
            comet.line_to((x0, ky + tail_r));
            comet.close_path();
            let comet_grad = Gradient::new_linear((x0, ky), (kx + 1.5, ky)).with_stops([
                (0.00, color(0x4C000000 | tail_tint)),
                (0.45, color(0xC2000000 | mid_tint)),
                (0.84, color(0xF5EBF9FF)),
                (1.00, color(0xFFFFFFFF)),
            ]);
            canvas.fill(Fill::NonZero, Affine::IDENTITY, &comet_grad, None, &comet);
            // 尖端炽白核心梭光
            let core_w = played.min(14.);
            let core = RoundedRect::from_rect(
                vr(Rect::new(kx - core_w, ky - 1.35, core_w + 0.8, 2.7)),
                1.35,
            );
            let core_grad = Gradient::new_linear((kx - core_w, ky), (kx + 0.8, ky)).with_stops([
                (0.0, color(0x00FFFFFF)),
                (0.55, color(0xDCFFFFFF)),
                (1.0, color(0xFFFFFFFF)),
            ]);
            canvas.fill(Fill::NonZero, Affine::IDENTITY, &core_grad, None, &core);
        }
        return;
    }
    if glow && played > 0.5 {
        let y = track.y + (track.h - 5.6) / 2.;
        canvas.draw_blurred_rounded_rect(Affine::IDENTITY, vr(Rect::new(track.x, y, played, 5.6)),
            color(0x66000000 | (look.fg & 0xffffff)), 2.8, 5.);
    }
    dotisle_render::progress::draw(canvas, vr(track), fraction, phase, 0.7, thumb_size, wave, spin, look, bar, thumb);
    if light_field && (progress_active || scrub_pressed) {
        let ky = track.y + track.h / 2.;
        let kx = track.x + played;
        let hr = if scrub_pressed { 14. } else { 11. };
        let halo = Gradient::new_radial((kx, ky), hr as f32).with_stops([
            (0.0, color(0x46FFFFFF)),
            (0.6, color(0x1C000000 | (look.fg & 0xffffff))),
            (1.0, color(0x00000000)),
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

#[inline]
fn tone_acrylic_cover_channel(lum: f32, v: f32) -> u8 {
    let s_v = (lum + (v - lum) * 1.16).clamp(0., 1.);
    let tone = (s_v * 0.78) / (0.86 + 0.28 * s_v);
    (tone.clamp(0., 1.) * 255.).round() as u8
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
        assert!((90..=112).contains(&mid), "midtone unexpectedly crushed/blown: {mid}");
        assert!(white <= 180, "pure white exceeds contrast cap: {white}");
        assert!(white > mid);
    }
}

#[cfg(test)]
mod a2_popup_material_tests {
    use super::*;
    use crate::surface::Surface;

    #[test]
    fn a1_acrylic_route_excludes_resting_taskbar_and_independent_popups() {
        let a = Material::Acrylic;
        let l = Material::LightField;
        assert!(!a1_shell_route(false, true, false, 0., a, a));
        assert!(a1_shell_route(false, false, false, 1., l, a));
        assert!(!a1_shell_route(false, false, false, 1., a, l));
        assert!(!a1_shell_route(false, false, true, 1., a, a));
        assert!(!a1_shell_route(true, false, false, 1., a, a));
    }

    #[test]
    fn every_popup_route_uses_the_surface_high_contrast_state() {
        for route in [PopupRoute::Island, PopupRoute::BottomOsd, PopupRoute::TopPopup] {
            for material in [Material::Acrylic, Material::LightField] {
                let normal = Surface::expanded(material, false);
                let accessible = normal.with_high_contrast(true);
                let expected = material == Material::Acrylic;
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
            let empty = Surface::expanded(Material::Acrylic, false);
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
    fn hydration_tile_and_text_origin_use_unified_a2_alignment() {
        let card = Rect::new(24., 18., 440., 80.);
        let tile = hydration_icon_tile(card);
        assert_eq!((tile.x, tile.y, tile.w, tile.h), (40., 38., 40., 40.));
        assert_eq!(hydration_text_x(card), tile.x + tile.w + 12.);
    }

    #[test]
    fn hydration_shared_water_layout_stays_intact() {
        let layout = crate::capsule_alert::WaterLayout::in_card(Rect::new(0., 0., 440., 80.))
            .expect("440x80 hydration card must produce WaterLayout");
        assert_eq!((layout.later.w, layout.later.h), (0., 0.));
        assert_eq!((layout.record.x, layout.record.y, layout.record.w, layout.record.h), (336., 24., 88., 32.));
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
