//! All visible pixels, including text, artwork, icons and focus rings, are Vello scenes.
use crate::text_quality::TextQuality;
use parley::{
    Alignment, AlignmentOptions, FontContext, FontStack, FontWeight, Layout, LayoutContext,
    PositionedLayoutItem, StyleProperty,
};
use std::{collections::HashMap, sync::Arc};
use vello::{
    kurbo::{Affine, BezPath, Circle, Line, Rect, RoundedRect, Stroke},
    peniko::{Color, Fill, FontData, ImageData},
    Glyph, Scene,
};

mod lyric_halo;
pub use lyric_halo::LyricHalo;

/// A read-only memory mapping of a font file. The multi-megabyte CJK fonts stay
/// file-backed: the pages are shareable and the memory manager can evict them
/// under pressure, instead of pinning a private heap copy for the whole session.
struct FontFile {
    view: windows::Win32::System::Memory::MEMORY_MAPPED_VIEW_ADDRESS,
    len: usize,
    mapping: windows::Win32::Foundation::HANDLE,
    file: windows::Win32::Foundation::HANDLE,
}
unsafe impl Send for FontFile {}
unsafe impl Sync for FontFile {}
impl std::convert::AsRef<[u8]> for FontFile {
    fn as_ref(&self) -> &[u8] {
        unsafe {
            if self.len == 0 {
                &[]
            } else {
                std::slice::from_raw_parts(self.view.Value as *const u8, self.len)
            }
        }
    }
}
impl Drop for FontFile {
    fn drop(&mut self) {
        unsafe {
            if !self.view.Value.is_null() {
                let _ = windows::Win32::System::Memory::UnmapViewOfFile(self.view);
            }
            let _ = windows::Win32::Foundation::CloseHandle(self.mapping);
            let _ = windows::Win32::Foundation::CloseHandle(self.file);
        }
    }
}
impl FontFile {
    fn map(path: &std::path::Path) -> std::result::Result<Self, String> {
        use std::os::windows::ffi::OsStrExt;
        use windows::{
            core::PCWSTR,
            Win32::{
                Storage::FileSystem::{
                    CreateFileW, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, OPEN_EXISTING,
                },
                System::Memory::{CreateFileMappingW, MapViewOfFile, FILE_MAP_READ, PAGE_READONLY},
            },
        };
        unsafe {
            let wide: Vec<u16> = path.as_os_str().encode_wide().chain(Some(0)).collect();
            let file = CreateFileW(
                PCWSTR(wide.as_ptr()),
                windows::Win32::Foundation::GENERIC_READ.0,
                FILE_SHARE_READ,
                None,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                None,
            )
            .map_err(|e| e.to_string())?;
            let len = std::fs::metadata(path)
                .map(|m| m.len() as usize)
                .unwrap_or(0);
            let mapping = match CreateFileMappingW(file, None, PAGE_READONLY, 0, 0, PCWSTR::null())
            {
                Ok(m) => m,
                Err(e) => {
                    let _ = windows::Win32::Foundation::CloseHandle(file);
                    return Err(e.to_string());
                }
            };
            let view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            if view.Value.is_null() && len > 0 {
                let _ = windows::Win32::Foundation::CloseHandle(mapping);
                let _ = windows::Win32::Foundation::CloseHandle(file);
                return Err("font map view failed".into());
            }
            Ok(Self {
                view,
                len,
                mapping,
                file,
            })
        }
    }
}

pub fn color(rgb: u32) -> Color {
    Color::from_rgb8((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8)
}
pub fn alpha(rgb: u32, a: f32) -> Color {
    Color::from_rgba8(
        (rgb >> 16) as u8,
        (rgb >> 8) as u8,
        rgb as u8,
        (a.clamp(0., 1.) * 255.) as u8,
    )
}
pub fn rect(x: f64, y: f64, w: f64, h: f64) -> Rect {
    Rect::new(x, y, x + w, y + h)
}
static FACE_OVERFLOW: std::sync::OnceLock<std::sync::Mutex<Vec<(String, f32, f64)>>> =
    std::sync::OnceLock::new();
fn record_face_overflow(text: &str, size: f32, excess: f64) {
    if excess <= 0. {
        return;
    }
    let log = FACE_OVERFLOW.get_or_init(|| std::sync::Mutex::new(Vec::new()));
    if let Ok(mut log) = log.lock() {
        if let Some(row) = log.iter_mut().find(|(t, s, _)| t == text && *s == size) {
            row.2 = row.2.max(excess);
        } else {
            log.push((text.to_string(), size, excess));
        }
    }
}
/// Google Sans Flex (SIL OFL) covers Latin and digits; CJK falls through to Noto.
pub const LATIN_FONTS: [&str; 4] = [
    "GoogleSansFlex-Regular.ttf",
    "GoogleSansFlex-Medium.ttf",
    "GoogleSansFlex-SemiBold.ttf",
    "GoogleSansFlex-Bold.ttf",
];
const THEME_FONTS: [(&str, &str); 6] = [
    ("Space Grotesk", "SpaceGrotesk.ttf"),
    ("Space Mono", "SpaceMono-Regular.ttf"),
    ("Doto", "Doto.ttf"),
    ("Fusion Pixel 12px Prop zh-Hans", "FusionPixel12.ttf"),
    ("Source Serif 4", "SourceSerif4.ttf"),
    ("Noto Serif SC", "NotoSerifSC.ttf"),
];
pub struct Text {
    deferred_faces: Vec<(&'static str, std::path::PathBuf)>,
    system_fonts: bool,
    registered: Vec<fontique::Blob<u8>>,
    family: String,
    fonts: FontContext,
    context: LayoutContext<()>,
    cache: HashMap<(String, u32, u16, bool), Layout<()>>,
    /// Layouts shaped with an explicit face. Kept apart from the UI cache so the
    /// pinned default metrics in `cache` are never disturbed by a face swap.
    face_cache: HashMap<(String, String, u32, u16), Layout<()>>,
    resources: HashMap<(u64, u32), FontData>,
    /// `units_per_em` per (blob id, face index). Needed to convert a device-space
    /// stem delta into the font-unit expansion glifo caches at `upem` size.
    /// Interior mutability keeps the glyph loop from borrowing `self` mutably
    /// while a layout is borrowed immutably.
    upem: std::cell::RefCell<HashMap<(u64, u32), f32>>,
    /// Captured text-quality policy. It is a field rather than a global read so
    /// that switching it can invalidate exactly the shaping caches it affects.
    quality: TextQuality,
    ink_cache: HashMap<(String, u32, u16, bool), (f64, f64)>,
    /// Japanese fallback is registered only when text contains Japanese kana.
    japanese: Option<std::path::PathBuf>,
}
impl Text {
    /// 注册 Windows 自带 `SegUIVar.ttf`（回退 `segoeui.ttf` / `seguisb.ttf`）以提供标准西文与数字字形，
    /// 仅单文件注册而不启用全量系统字体目录扫描，保障冷启动速度与字库隔离测试契约。
    pub fn register_windows_ui_fonts(&mut self) {
        #[cfg(windows)]
        {
            let windir = std::env::var_os("WINDIR")
                .map(std::path::PathBuf::from)
                .unwrap_or_else(|| std::path::PathBuf::from(r"C:\Windows"));
            let fonts_dir = windir.join("Fonts");
            for file in ["SegUIVar.ttf", "segoeui.ttf", "seguisb.ttf"] {
                let path = fonts_dir.join(file);
                if path.is_file() && self.register(&path).is_ok() && file == "SegUIVar.ttf" {
                    break;
                }
            }
        }
    }
    /// No bundled fonts: callers that must not depend on the executable's folder register their own.
    pub fn empty() -> Self {
        Self {
            deferred_faces: vec![],
            system_fonts: false,
            registered: vec![],
            family: crate::tokens::DEFAULT_LATIN_FAMILY.into(),
            fonts: FontContext {
                collection: fontique::Collection::new(fontique::CollectionOptions {
                    system_fonts: false,
                    ..Default::default()
                }),
                source_cache: Default::default(),
            },
            context: LayoutContext::new(),
            cache: HashMap::new(),
            face_cache: HashMap::new(),
            resources: HashMap::new(),
            upem: Default::default(),
            quality: TextQuality::active(),
            ink_cache: HashMap::new(),
            japanese: None,
        }
    }
    pub fn new() -> Self {
        let mut text = Self::new_lazy_japanese();
        text.warm_japanese();
        text
    }
    /// Register the primary fonts now; layout registers Japanese on first use.
    pub fn new_lazy_japanese() -> Self {
        let mut text = Self::empty();
        text.register_windows_ui_fonts();
        let dir = Self::font_dir().join("Assets/Fonts");
        for name in LATIN_FONTS.iter().chain(["NotoSansSC.ttf"].iter()) {
            let _ = text.register(&dir.join(name));
        }
        text.deferred_faces = THEME_FONTS
            .iter()
            .map(|(family, file)| (*family, dir.join(file)))
            .collect();

        text.japanese = Some(dir.join("NotoSansJP.ttf"));
        text
    }
    fn ensure_face(&mut self, family: &str) {
        while let Some(index) = self
            .deferred_faces
            .iter()
            .position(|(name, _)| name.eq_ignore_ascii_case(family))
        {
            let (_, path) = self.deferred_faces.remove(index);
            let _ = self.register(&path);
        }
    }

    fn ensure_script(&mut self, text: &str) {
        if self.japanese.is_some()
            && text
                .chars()
                .any(|c| matches!(c as u32,0x3040..=0x30ff|0x31f0..=0x31ff|0xff66..=0xff9d))
        {
            self.warm_japanese();
        }
    }
    fn font_dir() -> std::path::PathBuf {
        std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(std::path::Path::to_path_buf))
            .filter(|p| p.join("Assets/Fonts").is_dir())
            .unwrap_or_else(|| std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../.."))
    }
    /// Load the deferred Japanese fallback. Safe to call repeatedly; a missing file
    /// only leaves the system-font fallback in place.
    pub fn defer_japanese(&mut self, path: std::path::PathBuf) {
        self.japanese = Some(path);
    }
    pub fn warm_japanese(&mut self) {
        if let Some(path) = self.japanese.take() {
            let _ = self.register(&path);
        }
    }
    pub fn draw(
        &mut self,
        scene: &mut Scene,
        text: &str,
        x: f64,
        y: f64,
        size: f32,
        rgb: u32,
        bold: bool,
        max: f64,
    ) {
        self.draw_argb(scene, text, x, y, size, 0xff000000 | rgb, bold, max);
    }
    pub fn draw_argb(
        &mut self,
        scene: &mut Scene,
        text: &str,
        x: f64,
        y: f64,
        size: f32,
        argb: u32,
        bold: bool,
        max: f64,
    ) {
        self.draw_style(
            scene,
            text,
            x,
            y,
            size,
            argb,
            if bold { 600 } else { 400 },
            max,
            false,
        );
    }
    // Share ellipsis and fallback shaping between the crisp line and its halo.
    fn fitted_layout_key(
        &mut self,
        text: &str,
        size: f32,
        weight: u16,
        max: f64,
        display: bool,
    ) -> Option<(String, u32, u16, bool)> {
        let mut key = self.layout_key(text, size, weight, display);
        if self.cache[&key].width() as f64 > max {
            let chars = text.chars().collect::<Vec<_>>();
            let (mut low, mut high) = (0, chars.len());
            while low < high {
                let mid = (low + high).div_ceil(2);
                let candidate = format!("{}…", chars[..mid].iter().collect::<String>());
                if self.measure_weighted(&candidate, size, weight) <= max {
                    low = mid
                } else {
                    high = mid - 1
                }
            }
            let fitted = format!("{}…", chars[..low].iter().collect::<String>());
            if self.measure_weighted(&fitted, size, weight) > max {
                return None;
            }
            key = self.layout_key(&fitted, size, weight, display);
        }
        Some(key)
    }
    fn draw_style(
        &mut self,
        scene: &mut Scene,
        text: &str,
        x: f64,
        y: f64,
        size: f32,
        argb: u32,
        weight: u16,
        max: f64,
        display: bool,
    ) {
        if text.is_empty() || max <= 0. {
            return;
        }
        let Some(key) = self.fitted_layout_key(text, size, weight, max, display) else {
            return;
        };
        let layout = &self.cache[&key];
        scene.push_clip_layer(Affine::IDENTITY, &rect(x, y - 2., max, size as f64 * 1.7));
        for line in layout.lines() {
            for item in line.items() {
                if let PositionedLayoutItem::GlyphRun(g) = item {
                    let run = g.run();
                    let font = run.font();
                    let id = (font.data.id(), font.index);
                    // Blob is an Arc share (both parley and vello re-export the same
                    // linebender FontData), so no per-font file copy is kept in memory.
                    let font = self
                        .resources
                        .entry(id)
                        .or_insert_with(|| FontData::new(font.data.clone(), font.index))
                        .clone();
                    let embolden = self.embolden_units(id, run.font_size());
                    let mut gx = g.offset();
                    let gy = g.baseline();
                    scene
                        .draw_glyphs(&font)
                        .font_size(run.font_size())
                        .normalized_coords(run.normalized_coords())
                        .embolden(embolden)
                        .transform(Affine::translate((x, y)))
                        .brush(alpha(argb, (argb >> 24) as f32 / 255.))
                        .draw(
                            Fill::NonZero,
                            g.glyphs().map(|glyph| {
                                let out = Glyph {
                                    id: glyph.id as u32,
                                    x: gx + glyph.x,
                                    y: gy - glyph.y,
                                };
                                gx += glyph.advance;
                                out
                            }),
                        );
                }
            }
        }
        if layout.width() as f64 > max {
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                alpha(argb, (argb >> 24) as f32 / 255.),
                None,
                &Circle::new((x + max - 3., y + size as f64), 1.),
            );
        }
        scene.pop_layer();
    }
    pub fn line(
        &mut self,
        scene: &mut Scene,
        text: &str,
        r: Rect,
        size: f32,
        argb: u32,
        bold: bool,
        align: f64,
    ) {
        if text.is_empty() || r.width() <= 0. || r.height() <= 0. {
            return;
        }
        let width = self.measure(text, size, bold).min(r.width());
        let key = (
            text.to_string(),
            size.to_bits(),
            if bold { 600 } else { 400 },
            false,
        );
        let line_height = self
            .cache
            .get(&key)
            .map(|l| l.height() as f64)
            .unwrap_or(size as f64 * 1.45);
        let y = r.y0 + (r.height() - line_height) / 2.;
        scene.push_clip_layer(Affine::IDENTITY, &r);
        self.draw_argb(
            scene,
            text,
            r.x0 + (r.width() - width) * align,
            y,
            size,
            argb,
            bold,
            r.width(),
        );
        scene.pop_layer();
    }
    fn enable_system_fonts(&mut self) {
        if !self.system_fonts {
            self.system_fonts = true;
            let mut fonts = FontContext::new();
            for blob in &self.registered {
                fonts.collection.register_fonts(blob.clone(), None);
            }
            self.fonts = fonts;
            self.cache.clear();
            self.face_cache.clear();
            self.ink_cache.clear();
        }
    }
    /// `Noto Sans SC`、空值或旧默认 `Google Sans Flex` 统一映射到 Segoe UI Variable + Noto 兜底。
    pub fn set_family(&mut self, family: &str) {
        let trimmed = family.trim();
        let family = if trimmed.is_empty()
            || trimmed.eq_ignore_ascii_case("Noto Sans SC")
            || trimmed.eq_ignore_ascii_case("Google Sans Flex")
            || trimmed.eq_ignore_ascii_case(crate::tokens::DEFAULT_LATIN_FAMILY)
        {
            crate::tokens::DEFAULT_LATIN_FAMILY
        } else {
            trimmed
        };
        if self.family != family {
            self.ensure_face(family);
            self.family = family.into();
            if family != crate::tokens::DEFAULT_LATIN_FAMILY
                && !family.eq_ignore_ascii_case("Noto Sans SC")
                && !THEME_FONTS.iter()
                    .any(|(name, _)| name.eq_ignore_ascii_case(family))
            {
                self.enable_system_fonts();
            }
            self.cache.clear();
            self.face_cache.clear();
            self.ink_cache.clear();
        }
    }
    /// Bundled families can be selected without installing them system-wide.
    pub fn bundled_family(name: &str) -> bool {
        THEME_FONTS
            .iter()
            .any(|(family, _)| family.eq_ignore_ascii_case(name.trim()))
    }
    /// Canonical installed family name, case-insensitively matched; `None` for unknown fonts.
    pub fn system_family(name: &str) -> Option<String> {
        static NAMES: std::sync::OnceLock<Vec<String>> = std::sync::OnceLock::new();
        let names = NAMES.get_or_init(|| {
            let mut fonts = FontContext::new();
            let mut list = fonts
                .collection
                .family_names()
                .map(str::to_owned)
                .collect::<Vec<_>>();
            list.sort_by_key(|n| n.to_lowercase());
            list.dedup_by(|a, b| a.eq_ignore_ascii_case(b));
            list
        });
        let name = name.trim();
        names.iter().find(|n| n.eq_ignore_ascii_case(name)).cloned()
    }
    /// Installed families for the settings picker. Bundled-only families are not listed.
    pub fn system_families() -> Vec<String> {
        let mut fonts = FontContext::new();
        let mut list = fonts
            .collection
            .family_names()
            .map(str::to_owned)
            .collect::<Vec<_>>();
        list.sort_by_key(|n| n.to_lowercase());
        list.dedup_by(|a, b| a.eq_ignore_ascii_case(b));
        list
    }
    /// Single-line drawing anchored by the baseline, so a taller or shorter system font
    /// cannot move the text inside the same rectangle. Used where the layout is fixed.
    pub fn line_fixed(
        &mut self,
        scene: &mut Scene,
        text: &str,
        r: Rect,
        size: f32,
        argb: u32,
        weight: u16,
        align: f64,
    ) {
        if text.is_empty() || r.width() <= 0. || r.height() <= 0. {
            return;
        }
        let width = self.measure_weighted(text, size, weight).min(r.width());
        let baseline = self.fixed_baseline(text, size, weight);
        let y = r.center().y + size as f64 * 0.34 - baseline;
        scene.push_clip_layer(Affine::IDENTITY, &r);
        self.draw_style(
            scene,
            text,
            r.x0 + (r.width() - width) * align,
            y,
            size,
            argb,
            weight,
            r.width(),
            false,
        );
        scene.pop_layer();
    }
    /// The font baseline `line_fixed` will anchor for this text/size/weight.
    /// Popup layouts use it to place mixed-size copy on one shared baseline.
    pub fn fixed_baseline(&mut self, text: &str, size: f32, weight: u16) -> f64 {
        let key = self.layout_key(text, size, weight, false);
        self.cache[&key]
            .lines()
            .next()
            .map(|l| l.metrics().baseline as f64)
            .unwrap_or(size as f64 * 0.8)
    }
    /// Fixed-baseline line painted with an explicit family, keeping the UI cache untouched.
    pub fn line_face(
        &mut self,
        scene: &mut Scene,
        family: &str,
        text: &str,
        r: Rect,
        size: f32,
        argb: u32,
        weight: u16,
        align: f64,
    ) {
        if text.is_empty() || r.width() <= 0. || r.height() <= 0. {
            return;
        }
        let width = self.face_width(family, text, size, weight).min(r.width());
        let key = self.layout_key(text, size, weight, false);
        let baseline = self.cache[&key]
            .lines()
            .next()
            .map(|l| l.metrics().baseline as f64)
            .unwrap_or(size as f64 * 0.8);
        let y = r.center().y + size as f64 * 0.34 - baseline;
        self.draw_face_fixed(
            scene,
            family,
            text,
            r.x0 + (r.width() - width) * align,
            y,
            size,
            argb,
            weight,
            r.width(),
        );
    }
    /// Shaped layout for an explicit face. It lives in its own cache so the pinned
    /// default metrics used by every other text node are never invalidated.
    fn face_key(
        &mut self,
        family: &str,
        text: &str,
        size: f32,
        weight: u16,
    ) -> (String, String, u32, u16) {
        self.ensure_face(family);
        self.ensure_script(text);
        let key = (family.to_string(), text.to_string(), size.to_bits(), weight);
        if !self.face_cache.contains_key(&key) {
            if self.face_cache.len() > 256 {
                self.face_cache.clear();
            }
            let safe = family.replace('\'', " ");
            let mut builder = self.context.ranged_builder(&mut self.fonts, text, 1., true);
            builder.push_default(StyleProperty::FontSize(size));
            builder.push_default(StyleProperty::FontStack(FontStack::Source(
                format!("'{safe}', 'Noto Sans SC', 'Noto Sans JP', sans-serif").into(),
            )));
            builder.push_default(StyleProperty::FontWeight(FontWeight::new(weight as f32)));
            // 所有显式字体同样开启 OpenType 等宽数字（tabular-nums），消除倒计时/秒表跳动。
            builder.push_default(StyleProperty::FontFeatures(
                parley::style::FontSettings::from("\"tnum\" 1"),
            ));
            let tracking = self.quality.tracking_px(size);
            if tracking != 0. {
                builder.push_default(StyleProperty::LetterSpacing(tracking));
            }
            let mut layout = builder.build(text);
            layout.break_all_lines(None);
            layout.align(None, Alignment::Start, AlignmentOptions::default());
            self.face_cache.insert(key.clone(), layout);
        }
        key
    }
    pub fn face_width(&mut self, family: &str, text: &str, size: f32, weight: u16) -> f64 {
        if text.is_empty() {
            return 0.;
        }
        let key = self.face_key(family, text, size, weight);
        self.face_cache[&key].width() as f64
    }
    /// Face swap with pinned metrics: baseline, width budget and clip rectangle all
    /// come from the original face. The replacement face only supplies glyph outlines,
    /// so no control rect can move; overflow is clipped and logged, never silent.
    pub fn draw_face_fixed(
        &mut self,
        scene: &mut Scene,
        family: &str,
        text: &str,
        x: f64,
        y: f64,
        size: f32,
        argb: u32,
        weight: u16,
        max: f64,
    ) {
        if text.is_empty() || max <= 0. {
            return;
        }
        let key = self.layout_key(text, size, weight, false);
        let baseline = self.cache[&key]
            .lines()
            .next()
            .map(|l| l.metrics().baseline as f64)
            .unwrap_or(size as f64 * 0.8);
        let mut shown = text.to_string();
        let full = self.face_width(family, &shown, size, weight);
        let mut width = full;
        if width > max {
            let chars = text.chars().collect::<Vec<_>>();
            let (mut low, mut high) = (0, chars.len());
            while low < high {
                let mid = (low + high).div_ceil(2);
                let candidate = format!("{}…", chars[..mid].iter().collect::<String>());
                if self.face_width(family, &candidate, size, weight) <= max {
                    low = mid
                } else {
                    high = mid - 1
                }
            }
            shown = format!("{}…", chars[..low].iter().collect::<String>());
            width = self.face_width(family, &shown, size, weight);
            record_face_overflow(text, size, (full - max).max(0.));
            if width > max {
                return;
            }
        }
        let shaped = self.face_key(family, &shown, size, weight);
        let face_baseline = self.face_cache[&shaped]
            .lines()
            .next()
            .map(|l| l.metrics().baseline as f64)
            .unwrap_or(size as f64 * 0.8);
        scene.push_clip_layer(Affine::IDENTITY, &rect(x, y - 2., max, size as f64 * 1.7));
        let layout = self.face_cache.remove(&shaped).unwrap();
        self.paint_layout(scene, &layout, x, y + baseline - face_baseline, max, argb);
        self.face_cache.insert(shaped, layout);
        if width > max {
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                alpha(argb, (argb >> 24) as f32 / 255.),
                None,
                &Circle::new((x + max - 3., y + size as f64), 1.),
            );
        }
        scene.pop_layer();
    }
    /// Overflow audit: every (line, size) pair whose replacement face was wider
    /// than the pinned budget, with the excess in dp.
    pub fn face_overflow_log() -> Vec<(String, f32, f64)> {
        FACE_OVERFLOW
            .get_or_init(|| std::sync::Mutex::new(Vec::new()))
            .lock()
            .map(|v| v.clone())
            .unwrap_or_default()
    }
    /// Shapes one sample with an arbitrary installed family without touching the UI cache.
    pub fn preview_line(
        &mut self,
        scene: &mut Scene,
        family: &str,
        text: &str,
        r: Rect,
        size: f32,
        argb: u32,
        weight: u16,
    ) {
        if text.is_empty() || r.width() <= 0. || r.height() <= 0. {
            return;
        }
        self.enable_system_fonts();
        let safe = family.replace("'", " ").replace(",", " ");
        let stack = format!("'{}', 'Noto Sans SC', 'Noto Sans JP', sans-serif", safe);
        let mut builder = self.context.ranged_builder(&mut self.fonts, text, 1., true);
        builder.push_default(StyleProperty::FontSize(size));
        builder.push_default(StyleProperty::FontStack(FontStack::Source(stack.into())));
        builder.push_default(StyleProperty::FontWeight(FontWeight::new(weight as f32)));
        let tracking = self.quality.tracking_px(size);
        if tracking != 0. {
            builder.push_default(StyleProperty::LetterSpacing(tracking));
        }
        let mut layout = builder.build(text);
        layout.break_all_lines(None);
        layout.align(None, Alignment::Start, AlignmentOptions::default());
        let width = (layout.width() as f64).min(r.width());
        let baseline = layout
            .lines()
            .next()
            .map(|l| l.metrics().baseline as f64)
            .unwrap_or(size as f64 * 0.8);
        let y = r.center().y + size as f64 * 0.34 - baseline;
        scene.push_clip_layer(Affine::IDENTITY, &r);
        self.paint_layout(
            scene,
            &layout,
            r.x0 + ((r.width() - width) / 2.).max(0.),
            y,
            r.width(),
            argb,
        );
        scene.pop_layer();
    }
    fn paint_layout(
        &mut self,
        scene: &mut Scene,
        layout: &Layout<()>,
        x: f64,
        y: f64,
        _max: f64,
        argb: u32,
    ) {
        for line in layout.lines() {
            for item in line.items() {
                if let PositionedLayoutItem::GlyphRun(g) = item {
                    let run = g.run();
                    let font = run.font();
                    let id = (font.data.id(), font.index);
                    let font = self
                        .resources
                        .entry(id)
                        .or_insert_with(|| FontData::new(font.data.clone(), font.index))
                        .clone();
                    let embolden = self.embolden_units(id, run.font_size());
                    let mut gx = g.offset();
                    let gy = g.baseline();
                    scene
                        .draw_glyphs(&font)
                        .font_size(run.font_size())
                        .normalized_coords(run.normalized_coords())
                        .embolden(embolden)
                        .transform(Affine::translate((x, y)))
                        .brush(alpha(argb, (argb >> 24) as f32 / 255.))
                        .draw(
                            Fill::NonZero,
                            g.glyphs().map(|glyph| {
                                let out = Glyph {
                                    id: glyph.id as u32,
                                    x: gx + glyph.x,
                                    y: gy - glyph.y,
                                };
                                gx += glyph.advance;
                                out
                            }),
                        );
                }
            }
        }
    }
    pub fn register(&mut self, path: &std::path::Path) -> Result<(), String> {
        // Prefer a file mapping so the bytes are shareable and evictable; a plain
        // read is only the fallback for filesystems that cannot be mapped.
        let bytes: Arc<dyn AsRef<[u8]> + Send + Sync> = match FontFile::map(path) {
            Ok(mapped) => Arc::new(mapped),
            Err(_) => Arc::new(std::fs::read(path).map_err(|e| e.to_string())?),
        };
        let blob = fontique::Blob::new(bytes);
        self.fonts.collection.register_fonts(blob.clone(), None);
        self.registered.push(blob);
        self.cache.clear();
        self.ink_cache.clear();
        self.upem.borrow_mut().clear();
        Ok(())
    }
    /// 切换文字质量策略。tracking 参与排版宽度，所以换策略必须重建排版缓存；
    /// 膨胀量只影响轮廓，glifo 的轮廓缓存自带 embolden 分量，无需清理。
    pub fn set_quality(&mut self, quality: TextQuality) {
        if self.quality == quality {
            return;
        }
        self.quality = quality;
        self.cache.clear();
        self.face_cache.clear();
        self.ink_cache.clear();
    }
    pub fn quality(&self) -> TextQuality {
        self.quality
    }
    /// 该字形的 stem darkening 量（字体单位）。查不到 `head` 表时返回 0，
    /// 即退化为不加粗，而不是让整段文字消失。
    fn embolden_units(&self, id: (u64, u32), size: f32) -> f32 {
        if !self.quality.stem_darkening {
            return 0.;
        }
        let mut cache = self.upem.borrow_mut();
        let upem = if let Some(value) = cache.get(&id) {
            *value
        } else {
            let Some(font) = self.resources.get(&id) else {
                return 0.;
            };
            use skrifa::raw::TableProvider as _;
            let value = skrifa::FontRef::from_index(font.data.data(), font.index)
                .ok()
                .and_then(|f| f.head().ok())
                .map_or(0., |head| head.units_per_em() as f32);
            cache.insert(id, value);
            value
        };
        self.quality.embolden_font_units(size, upem)
    }
    fn layout_key(
        &mut self,
        text: &str,
        size: f32,
        weight: u16,
        display: bool,
    ) -> (String, u32, u16, bool) {
        self.ensure_script(text);
        let key = (text.to_string(), size.to_bits(), weight, display);
        if !self.cache.contains_key(&key) {
            if self.cache.len() > 512 {
                self.cache.clear();
                self.ink_cache.clear();
            }
            let safe = self.family.replace('\'', " ");
            let mut builder = self.context.ranged_builder(&mut self.fonts, text, 1., true);
            builder.push_default(StyleProperty::FontSize(size));
            builder.push_default(StyleProperty::FontStack(FontStack::Source(
                format!(
                    "'{safe}', 'Segoe UI Variable Text', 'Segoe UI Variable Display', 'Segoe UI', 'Google Sans Flex', 'Noto Sans SC', 'Noto Sans JP', sans-serif"
                )
                .into(),
            )));
            builder.push_default(StyleProperty::FontWeight(FontWeight::new(
                crate::tokens::clamp_ui_weight(weight) as f32,
            )));
            // swash CSS 语法解析要求 OpenType tag 带引号，未加引号的 "tnum" 会被静默忽略。
            builder.push_default(StyleProperty::FontFeatures(
                parley::style::FontSettings::from("\"tnum\" 1"),
            ));
            // 小字号加宽、大字收紧。parley 的 LetterSpacing 直接作用在 advance 上，
            // 因此宽度、省略号拟合与裁剪矩形会一起变化，不需要额外补偿。
            let tracking = self.quality.tracking_px(size);
            if tracking != 0. {
                builder.push_default(StyleProperty::LetterSpacing(tracking));
            }
            let mut layout = builder.build(text);
            layout.break_all_lines(None);
            layout.align(None, Alignment::Start, AlignmentOptions::default());
            let missing = !self.system_fonts
                && layout.lines().any(|line| {
                    line.items().any(|item| {
                        if let PositionedLayoutItem::GlyphRun(g) = item {
                            g.glyphs().any(|v| v.id == 0)
                        } else {
                            false
                        }
                    })
                });
            if missing {
                self.enable_system_fonts();
                return self.layout_key(text, size, weight, display);
            }
            self.cache.insert(key.clone(), layout);
        }
        key
    }
    pub fn measure(&mut self, text: &str, size: f32, bold: bool) -> f64 {
        self.measure_weighted(text, size, if bold { 600 } else { 400 })
    }
    pub fn measure_weighted(&mut self, text: &str, size: f32, weight: u16) -> f64 {
        if text.is_empty() {
            return 0.;
        }
        let key = self.layout_key(text, size, weight, false);
        self.cache[&key].width() as f64
    }
    pub fn line_weighted(
        &mut self,
        scene: &mut Scene,
        text: &str,
        r: Rect,
        size: f32,
        argb: u32,
        weight: u16,
        align: f64,
    ) {
        if text.is_empty() || r.width() <= 0. || r.height() <= 0. {
            return;
        }
        let width = self.measure_weighted(text, size, weight).min(r.width());
        let key = self.layout_key(text, size, weight, false);
        let h = self.cache[&key].height() as f64;
        scene.push_clip_layer(Affine::IDENTITY, &r);
        self.draw_style(
            scene,
            text,
            r.x0 + (r.width() - width) * align,
            r.y0 + (r.height() - h) / 2.,
            size,
            argb,
            weight,
            r.width(),
            false,
        );
        scene.pop_layer();
    }
    pub fn centered(
        &mut self,
        scene: &mut Scene,
        text: &str,
        r: Rect,
        size: f32,
        rgb: u32,
        bold: bool,
    ) {
        // The same shaping cache determines centering, including Chinese fallback runs.
        let _ = self.measure(text, size, bold);
        let width = self
            .cache
            .get(&(
                text.to_string(),
                size.to_bits(),
                if bold { 600 } else { 400 },
                false,
            ))
            .map(|l| l.width() as f64)
            .unwrap_or(0.);
        self.draw(
            scene,
            text,
            r.x0 + (r.width() - width.min(r.width() - 8.)) / 2.,
            r.y0 + (r.height() - size as f64 * 1.35) / 2.,
            size,
            rgb,
            bold,
            r.width() - 8.,
        );
    }
}
/// G2 continuous corners meet the straight edge with zero curvature.
pub fn continuous_rect(r: Rect, radius: f64) -> BezPath {
    let radius = if radius.is_finite() {
        radius
            .max(0.)
            .min(r.width().max(0.) / 2.)
            .min(r.height().max(0.) / 2.)
    } else {
        0.
    };
    let mut p = BezPath::new();
    if radius <= 0.001 {
        p.move_to((r.x0, r.y0));
        p.line_to((r.x1, r.y0));
        p.line_to((r.x1, r.y1));
        p.line_to((r.x0, r.y1));
        p.close_path();
        return p;
    }
    let a = radius;
    let corner = |p: &mut BezPath, cx: f64, cy: f64, xx: f64, xy: f64, yx: f64, yy: f64| {
        let pt = |x: f64, y: f64| (cx + (xx * x + yx * y) * a, cy + (xy * x + yy * y) * a);
        p.curve_to(pt(0.62, 0.), pt(0.40, 0.), pt(0.20, 0.20));
        p.curve_to(pt(0., 0.40), pt(0., 0.62), pt(0., 1.));
    };
    p.move_to((r.x1 - a, r.y0));
    corner(&mut p, r.x1, r.y0, -1., 0., 0., 1.);
    p.line_to((r.x1, r.y1 - a));
    corner(&mut p, r.x1, r.y1, 0., -1., -1., 0.);
    p.line_to((r.x0 + a, r.y1));
    corner(&mut p, r.x0, r.y1, 1., 0., 0., -1.);
    p.line_to((r.x0, r.y0 + a));
    corner(&mut p, r.x0, r.y0, 0., 1., 1., 0.);
    p.close_path();
    p
}
pub fn fill(scene: &mut Scene, r: Rect, radius: f64, rgb: u32) {
    scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        color(rgb),
        None,
        &continuous_rect(r, radius),
    );
}
/// Circular corners for control tracks; independent of continuous card corners.
pub fn rounded_rect(r: Rect, radius: f64) -> RoundedRect {
    RoundedRect::from_rect(r, radius.clamp(0., r.width().min(r.height()).max(0.) / 2.))
}
pub fn fill_rounded(scene: &mut Scene, r: Rect, radius: f64, rgb: u32) {
    scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        color(rgb),
        None,
        &rounded_rect(r, radius),
    );
}
pub fn outline_rounded(scene: &mut Scene, r: Rect, radius: f64, rgb: u32, width: f64) {
    scene.stroke(
        &Stroke::new(width),
        Affine::IDENTITY,
        color(rgb),
        None,
        &rounded_rect(r, radius),
    );
}
pub fn outline(scene: &mut Scene, r: Rect, radius: f64, rgb: u32, width: f64) {
    scene.stroke(
        &Stroke::new(width),
        Affine::IDENTITY,
        color(rgb),
        None,
        &continuous_rect(r, radius),
    );
}
pub fn circle(scene: &mut Scene, x: f64, y: f64, r: f64, rgb: u32) {
    scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        color(rgb),
        None,
        &Circle::new((x, y), r),
    );
}
pub fn line(scene: &mut Scene, a: (f64, f64), b: (f64, f64), rgb: u32, width: f64) {
    scene.stroke(
        &Stroke::new(width),
        Affine::IDENTITY,
        color(rgb),
        None,
        &Line::new(a, b),
    );
}
pub fn image(scene: &mut Scene, img: &ImageData, r: Rect, radius: f64) {
    scene.push_clip_layer(Affine::IDENTITY, &continuous_rect(r, radius));
    let scale = (r.width() / img.width as f64).max(r.height() / img.height as f64);
    let tr = Affine::translate((
        r.center().x - img.width as f64 * scale / 2.,
        r.center().y - img.height as f64 * scale / 2.,
    )) * Affine::scale(scale);
    scene.draw_image(&vello::peniko::ImageBrush::from(img.clone()), tr);
    scene.pop_layer();
}
pub fn ring(scene: &mut Scene, c: (f64, f64), radius: f64, progress: f64, rgb: u32, width: f64) {
    let mut p = BezPath::new();
    let n = (progress.clamp(0., 1.) * 180.).ceil() as usize;
    if n == 0 {
        return;
    }
    for i in 0..=n {
        let a =
            -std::f64::consts::FRAC_PI_2 + progress * std::f64::consts::TAU * i as f64 / n as f64;
        let pt = (c.0 + a.cos() * radius, c.1 + a.sin() * radius);
        if i == 0 {
            p.move_to(pt)
        } else {
            p.line_to(pt)
        }
    }
    scene.stroke(
        &Stroke::new(width).with_caps(vello::kurbo::Cap::Round),
        Affine::IDENTITY,
        color(rgb),
        None,
        &p,
    );
}
#[derive(Clone, Copy, Debug)]
pub enum Icon {
    Home,
    Music,
    Focus,
    Todo,
    Settings,
    Play,
    Pause,
    Next,
    Prev,
    Plus,
    Check,
    Close,
    Arrow,
    Island,
    Sun,
    Moon,
    Back,
    Trash,
    Reset,
    Search,
    Volume,
    Folder,
    Import,
    Leaf,
    Stop,
    Minimize,
    Maximize,
    Restore,
    Translate,
    Heart,
    Move,
}
pub fn icon(scene: &mut Scene, kind: Icon, x: f64, y: f64, size: f64, rgb: u32) {
    if crate::material_symbols::icon(scene, kind, x, y, size, rgb) {
        return;
    }
    legacy_icon(scene, kind, x, y, size, rgb)
}
pub fn apple_transport(scene: &mut Scene, kind: Icon, x: f64, y: f64, size: f64, rgb: u32) {
    legacy_icon(scene, kind, x, y, size, rgb)
}
fn legacy_icon(scene: &mut Scene, kind: Icon, x: f64, y: f64, size: f64, rgb: u32) {
    let tr = Affine::translate((x, y)) * Affine::scale(size / 24.);
    let mut p = BezPath::new();
    match kind {
        Icon::Home => {
            p.move_to((3., 10.));
            p.line_to((12., 3.));
            p.line_to((21., 10.));
            p.move_to((5., 9.));
            p.line_to((5., 21.));
            p.line_to((10., 21.));
            p.line_to((10., 15.));
            p.line_to((14., 15.));
            p.line_to((14., 21.));
            p.line_to((19., 21.));
            p.line_to((19., 9.));
        }
        Icon::Music => {
            p.move_to((10., 17.));
            p.line_to((10., 5.));
            p.line_to((20., 3.));
            p.line_to((20., 15.));
            p.move_to((10., 9.));
            p.line_to((20., 7.));
        }
        Icon::Focus => {
            p.move_to((9., 2.));
            p.line_to((15., 2.));
            p.move_to((12., 6.));
            p.line_to((12., 13.));
            p.line_to((15., 15.));
        }
        Icon::Todo => {
            p.move_to((4., 6.));
            p.line_to((6., 8.));
            p.line_to((9., 4.));
            p.move_to((12., 6.));
            p.line_to((21., 6.));
            p.move_to((4., 13.));
            p.line_to((6., 15.));
            p.line_to((9., 11.));
            p.move_to((12., 13.));
            p.line_to((21., 13.));
            p.move_to((4., 21.));
            p.line_to((21., 21.));
        }
        Icon::Settings => {
            for i in 0..32 {
                let angle = (i as f64 + 0.5) * std::f64::consts::TAU / 32.;
                let r = if i % 4 < 2 { 8. } else { 10. };
                let pt = (12. + angle.cos() * r, 12. + angle.sin() * r);
                if i == 0 {
                    p.move_to(pt)
                } else {
                    p.line_to(pt)
                }
            }
            p.close_path();
        }
        Icon::Translate => {
            p.move_to((3., 5.));
            p.line_to((15., 5.));
            p.move_to((9., 2.));
            p.line_to((9., 5.));
            p.move_to((12., 5.));
            p.curve_to((11., 11.), (7., 14.), (3., 16.));
            p.move_to((5., 8.));
            p.curve_to((7., 12.), (10., 15.), (13., 16.));
            p.move_to((13., 21.));
            p.line_to((17.5, 10.));
            p.line_to((22., 21.));
            p.move_to((15., 17.));
            p.line_to((20., 17.));
        }
        Icon::Heart => {
            p.move_to((12., 21.));
            p.curve_to((7., 17.), (2., 13.), (2., 8.));
            p.curve_to((2., 2.), (9., 1.), (12., 6.));
            p.curve_to((15., 1.), (22., 2.), (22., 8.));
            p.curve_to((22., 13.), (17., 17.), (12., 21.));
            p.close_path();
        }
        Icon::Move => {
            for (a, b) in [
                ((12., 2.), (12., 22.)),
                ((2., 12.), (22., 12.)),
                ((8., 6.), (12., 2.)),
                ((12., 2.), (16., 6.)),
                ((8., 18.), (12., 22.)),
                ((12., 22.), (16., 18.)),
                ((6., 8.), (2., 12.)),
                ((2., 12.), (6., 16.)),
                ((18., 8.), (22., 12.)),
                ((22., 12.), (18., 16.)),
            ] {
                p.move_to(a);
                p.line_to(b);
            }
        }
        Icon::Play => {
            p.move_to((8.5, 4.7));
            p.curve_to((7., 3.8), (6.5, 4.3), (6.5, 6.));
            p.line_to((6.5, 18.));
            p.curve_to((6.5, 19.7), (7., 20.2), (8.5, 19.3));
            p.line_to((19., 13.3));
            p.curve_to((20.6, 12.4), (20.6, 11.6), (19., 10.7));
            p.close_path();
            scene.fill(Fill::NonZero, tr, color(rgb), None, &p);
            return;
        }
        Icon::Pause => {
            for x in [6.5, 14.] {
                scene.fill(
                    Fill::NonZero,
                    tr,
                    color(rgb),
                    None,
                    &RoundedRect::from_rect(rect(x, 4., 3.5, 16.), 1.2),
                );
            }
            return;
        }
        Icon::Next | Icon::Prev => {
            let flip = matches!(kind, Icon::Prev);
            let f = |x: f64| if flip { 24. - x } else { x };
            for x in [2.5, 12.] {
                let mut q = BezPath::new();
                q.move_to((f(x + 1.), 5.2));
                q.curve_to((f(x), 4.5), (f(x), 4.8), (f(x), 6.));
                q.line_to((f(x), 18.));
                q.curve_to((f(x), 19.2), (f(x), 19.5), (f(x + 1.), 18.8));
                q.line_to((f(x + 8.9), 13.));
                q.curve_to((f(x + 10.2), 12.2), (f(x + 10.2), 11.8), (f(x + 8.9), 11.));
                q.close_path();
                scene.fill(Fill::NonZero, tr, color(rgb), None, &q);
            }
            return;
        }
        Icon::Plus => {
            p.move_to((12., 5.));
            p.line_to((12., 19.));
            p.move_to((5., 12.));
            p.line_to((19., 12.));
        }
        Icon::Check => {
            p.move_to((5., 12.));
            p.line_to((10., 17.));
            p.line_to((19., 7.));
        }
        Icon::Close => {
            p.move_to((6., 6.));
            p.line_to((18., 18.));
            p.move_to((18., 6.));
            p.line_to((6., 18.));
        }
        Icon::Arrow => {
            p.move_to((4., 12.));
            p.line_to((20., 12.));
            p.move_to((14., 6.));
            p.line_to((20., 12.));
            p.line_to((14., 18.));
        }
        Icon::Back => {
            p.move_to((20., 12.));
            p.line_to((4., 12.));
            p.move_to((10., 6.));
            p.line_to((4., 12.));
            p.line_to((10., 18.));
        }
        Icon::Island => {
            p.move_to((8., 6.));
            p.line_to((16., 6.));
            p.curve_to((24., 6.), (24., 18.), (16., 18.));
            p.line_to((8., 18.));
            p.curve_to((0., 18.), (0., 6.), (8., 6.));
            p.close_path();
        }
        Icon::Sun => {
            for i in 0..8 {
                let a = i as f64 * std::f64::consts::FRAC_PI_4;
                p.move_to((12. + a.cos() * 8., 12. + a.sin() * 8.));
                p.line_to((12. + a.cos() * 10., 12. + a.sin() * 10.));
            }
        }
        Icon::Moon => {
            let q = (73f64 / 2.).sqrt();
            let top = (14. - q, 10. - q);
            let bottom = (14. + q, 10. + q);
            let a = (top.1 - 12.).atan2(top.0 - 12.);
            let b = (bottom.1 - 12.).atan2(bottom.0 - 12.);
            for i in 0..=48 {
                let angle = a - (std::f64::consts::TAU - (b - a)) * i as f64 / 48.;
                let pt = (12. + 9. * angle.cos(), 12. + 9. * angle.sin());
                if i == 0 {
                    p.move_to(pt)
                } else {
                    p.line_to(pt)
                }
            }
            let a = (bottom.1 - 8.).atan2(bottom.0 - 16.);
            let b = (top.1 - 8.).atan2(top.0 - 16.) + std::f64::consts::TAU;
            for i in 1..=48 {
                let angle = a + (b - a) * i as f64 / 48.;
                p.line_to((16. + 9. * angle.cos(), 8. + 9. * angle.sin()));
            }
            p.close_path();
            scene.fill(Fill::NonZero, tr, color(rgb), None, &p);
            return;
        }
        Icon::Trash => {
            p.move_to((4., 6.));
            p.line_to((20., 6.));
            p.move_to((9., 3.));
            p.line_to((15., 3.));
            p.move_to((6., 6.));
            p.line_to((7., 21.));
            p.line_to((17., 21.));
            p.line_to((18., 6.));
            p.move_to((10., 10.));
            p.line_to((10., 17.));
            p.move_to((14., 10.));
            p.line_to((14., 17.));
        }
        Icon::Reset => {
            p.move_to((4., 4.));
            p.line_to((4., 10.));
            p.line_to((10., 10.));
            p.move_to((4., 10.));
            p.curve_to((9., -1.), (23., 4.), (21., 14.));
            p.curve_to((20., 22.), (8., 25.), (4., 17.));
        }
        Icon::Search => {
            p.move_to((16., 16.));
            p.line_to((21., 21.));
        }
        Icon::Volume => {
            p.move_to((3., 9.));
            p.line_to((7., 9.));
            p.line_to((12., 5.));
            p.line_to((12., 19.));
            p.line_to((7., 15.));
            p.line_to((3., 15.));
            p.close_path();
            p.move_to((16., 8.));
            p.curve_to((20., 10.), (20., 14.), (16., 16.));
            p.move_to((19., 4.));
            p.curve_to((26., 8.), (26., 16.), (19., 20.));
        }
        Icon::Folder => {
            p.move_to((3., 6.));
            p.line_to((10., 6.));
            p.line_to((12., 9.));
            p.line_to((21., 9.));
            p.line_to((21., 20.));
            p.line_to((3., 20.));
            p.close_path();
        }
        Icon::Import => {
            p.move_to((12., 3.));
            p.line_to((12., 15.));
            p.move_to((7., 10.));
            p.line_to((12., 15.));
            p.line_to((17., 10.));
            p.move_to((4., 16.));
            p.line_to((4., 21.));
            p.line_to((20., 21.));
            p.line_to((20., 16.));
        }
        Icon::Leaf => {
            p.move_to((5., 19.));
            p.curve_to((0., 8.), (14., 2.), (21., 3.));
            p.curve_to((22., 15.), (16., 22.), (5., 19.));
            p.move_to((4., 21.));
            p.line_to((15., 10.));
        }
        Icon::Stop => {
            p.move_to((6., 6.));
            p.line_to((18., 6.));
            p.line_to((18., 18.));
            p.line_to((6., 18.));
            p.close_path();
        }
        Icon::Minimize => {
            p.move_to((5., 12.));
            p.line_to((19., 12.));
        }
        Icon::Maximize => {
            p.move_to((6., 6.));
            p.line_to((18., 6.));
            p.line_to((18., 18.));
            p.line_to((6., 18.));
            p.close_path();
        }
        Icon::Restore => {
            p.move_to((5., 9.));
            p.line_to((9., 9.));
            p.line_to((9., 5.));
            p.line_to((19., 5.));
            p.line_to((19., 15.));
            p.line_to((15., 15.));
            p.move_to((9., 9.));
            p.line_to((9., 19.));
            p.line_to((19., 19.));
            p.line_to((19., 9.));
        }
    }
    scene.stroke(
        &Stroke::new(1.8)
            .with_caps(vello::kurbo::Cap::Round)
            .with_join(vello::kurbo::Join::Round),
        tr,
        color(rgb),
        None,
        &p,
    );
    let mut round = |cx, cy, r| {
        scene.stroke(
            &Stroke::new(1.8),
            tr,
            color(rgb),
            None,
            &Circle::new((cx, cy), r),
        )
    };
    match kind {
        Icon::Music => {
            round(6.5, 17.5, 3.5);
            round(16.5, 15.5, 3.5)
        }
        Icon::Focus => round(12., 14., 8.),
        Icon::Sun => round(12., 12., 4.),
        Icon::Settings => round(12., 12., 3.4),
        Icon::Search => round(10.5, 10.5, 6.5),
        _ => {}
    }
}

#[cfg(test)]
mod continuous_tests {
    use super::*;
    use vello::kurbo::{PathEl, Shape};
    #[test]
    fn corners_have_straight_tangents_and_match_curvature_at_midpoint() {
        let p = continuous_rect(rect(0., 0., 200., 100.), 24.);
        let els = p.elements();
        let (PathEl::MoveTo(a), PathEl::CurveTo(b, c, d), PathEl::CurveTo(e, f, g)) =
            (els[0], els[1], els[2])
        else {
            panic!("expected two cubic segments per corner")
        };
        assert_eq!(a.y, b.y);
        assert_eq!(b.y, c.y);
        assert_eq!(e.x, f.x);
        assert_eq!(f.x, g.x);
        let v1 = d - c;
        let v2 = e - d;
        assert!((v1 - v2).hypot() < 1e-9);
        let k1 = v1.cross((d - c) - (c - b)) / v1.hypot().powi(3);
        let k2 = v2.cross((f - e) - (e - d)) / v2.hypot().powi(3);
        assert!((k1 - k2).abs() < 1e-9);
        assert_eq!(p.bounding_box(), rect(0., 0., 200., 100.));
    }
    #[test]
    fn radius_clamps_to_small_edges_and_invalid_input_is_square() {
        for radius in [0., 4., 200., f64::NAN] {
            let p = continuous_rect(rect(4., 6., 20., 12.), radius);
            let b = p.bounding_box();
            assert_eq!(b, rect(4., 6., 20., 12.));
            assert!(p.elements().iter().all(|e| match e {
                PathEl::MoveTo(p) | PathEl::LineTo(p) => p.x.is_finite() && p.y.is_finite(),
                PathEl::CurveTo(a, b, c) =>
                    [a, b, c].iter().all(|p| p.x.is_finite() && p.y.is_finite()),
                _ => true,
            }));
        }
    }
}

#[cfg(test)]
mod deferred_font_tests {
    use super::*;
    #[test]
    fn a_theme_loads_only_its_requested_face_once() {
        let mut text = Text::new_lazy_japanese();
        assert_eq!(text.deferred_faces.len(), THEME_FONTS.len());
        let initial = text.registered.len();
        assert!(text.face_width("Noto Serif SC", "点屿", 24., 600) > 0.);
        assert_eq!(text.registered.len(), initial + 1);
        assert_eq!(text.deferred_faces.len(), THEME_FONTS.len() - 1);
        text.face_width("Noto Serif SC", "点屿", 24., 600);
        assert_eq!(text.registered.len(), initial + 1);
        assert!(!text.system_fonts);
    }
    #[test]
    fn explicit_faces_register_the_japanese_fallback_when_needed() {
        let mut text = Text::new_lazy_japanese();
        assert!(text.japanese.is_some());
        assert!(text.face_width("Space Mono", "君に届け", 14., 400) > 0.);
        assert!(text.japanese.is_none());
    }
    #[test]
    fn bundled_noto_does_not_enable_the_system_font_catalog() {
        let mut text = Text::new_lazy_japanese();
        let initial = text.registered.len();
        text.set_family("Noto Sans SC");
        assert_eq!(text.registered.len(), initial);
        assert!(!text.system_fonts);
        assert!(text.face_width("Noto Sans SC", "点屿 Memory 123", 16., 600) > 0.);
        assert_eq!(text.registered.len(), initial);
        assert!(!text.system_fonts);
    }
    #[test]
    fn bundled_mono_families_exist_and_space_mono_digits_share_one_advance() {
        assert!(Text::bundled_family("space mono"));
        assert!(Text::bundled_family("Doto"));
        assert!(!Text::bundled_family("Noto Sans SC"));
        let mut text = Text::new_lazy_japanese();
        let widths = ('0'..='9')
            .map(|ch| text.face_width("Space Mono", &ch.to_string(), 24., 600))
            .collect::<Vec<_>>();
        let max = widths.iter().cloned().fold(f64::NEG_INFINITY, f64::max);
        let min = widths.iter().cloned().fold(f64::INFINITY, f64::min);
        assert!(min > 0.);
        assert!(max - min < 0.01, "digit advances differ: {widths:?}");
    }
    #[test]
    fn segoe_ui_variable_and_tnum_digits_work() {
        let mut text = Text::new_lazy_japanese();
        assert!(!text.system_fonts);
        assert_eq!(text.family, crate::tokens::DEFAULT_LATIN_FAMILY);
        let widths = ('0'..='9')
            .map(|ch| text.measure_weighted(&ch.to_string(), 24., 600))
            .collect::<Vec<_>>();
        let max = widths.iter().cloned().fold(f64::NEG_INFINITY, f64::max);
        let min = widths.iter().cloned().fold(f64::INFINITY, f64::min);
        assert!(min > 0.);
        assert!(
            (widths[1] - widths[0]).abs() < 0.01,
            "tnum failed to equalize '1' and '0': {widths:?}"
        );
        assert!(
            max - min < 0.5,
            "tnum digit advances differ excessively: {widths:?}"
        );
        assert!(text.measure_weighted("点屿 12月2日 18:42", 16., 600) > 0.);
    }
}
