//! Retained drawing commands replayed into Vello Hybrid at the physical viewport size.
//! Keeping commands independent of a GPU lets UI layout and text shaping stay unchanged.
pub use glifo::Glyph;
use glifo::FontEmbolden;
use kurbo::{Affine, BezPath, Diagonal2, Rect, Shape, Stroke};
use peniko::{BlendMode, Brush, BrushRef, Fill, FontData, ImageBrush, ImageBrushRef};
use std::{collections::HashMap, sync::Arc};
use vello_common::paint::{ImageSource, PaintType};
pub use vello_common::{kurbo, peniko};
pub use wgpu;

#[derive(Clone, Debug)]
enum Geometry {
    Rect(Rect),
    Path(BezPath),
}
impl Geometry {
    fn new(shape: &impl Shape) -> Self {
        shape
            .as_rect()
            .map_or_else(|| Self::Path(shape.to_path(0.1)), Self::Rect)
    }
}
#[derive(Clone, Debug)]
enum Command {
    Fill(Fill, Affine, Brush, Option<Affine>, Geometry),
    Stroke(Stroke, Affine, Brush, Option<Affine>, BezPath),
    Layer(BlendMode, f32, Affine, BezPath),
    SoftLayer(Affine, BezPath, f32),
    ClipGroup(Affine, BezPath),
    Pop,
    Append(Scene, Affine),
    Blur(Affine, Rect, peniko::Color, f64, f64),
    Glyphs {
        font: FontData,
        size: f32,
        coords: Vec<i16>,
        transform: Affine,
        brush: Brush,
        fill: Fill,
        /// Synthetic stem darkening, in font units (`upem` space). Zero disables it.
        embolden: f32,
        glyphs: Vec<Glyph>,
    },
}

#[derive(Clone, Debug, Default)]
pub struct Scene {
    commands: Arc<Vec<Command>>,
}
impl Scene {
    pub fn new() -> Self {
        Self::default()
    }
    fn push(&mut self, c: Command) {
        Arc::make_mut(&mut self.commands).push(c);
    }
    pub fn reset(&mut self) {
        // A presented frame can still own these commands for diagnostics. Detach
        // before clearing instead of cloning every glyph/path just to drop it.
        if let Some(commands) = Arc::get_mut(&mut self.commands) {
            commands.clear();
        } else {
            self.commands = Arc::new(Vec::new());
        }
    }
    pub fn is_empty(&self) -> bool {
        self.commands.is_empty()
    }
    /// A uniform, opaque backdrop needs no Gaussian pass. Require the complete
    /// sampling region to lie inside its sole fill, including transformed cards.
    pub fn uniform_color(&self, region: Rect, source: Affine) -> Option<peniko::Color> {
        let [Command::Fill(_, transform, Brush::Solid(color), _, Geometry::Rect(bounds))] =
            self.commands.as_slice()
        else {
            return None;
        };
        if color.components[3] != 1. {
            return None;
        }
        let inverse = (source * *transform).inverse();
        for point in [
            region.origin(),
            (region.x1, region.y0).into(),
            (region.x0, region.y1).into(),
            (region.x1, region.y1).into(),
        ] {
            let point = inverse * point;
            if !point.x.is_finite() || !point.y.is_finite() || !bounds.contains(point) {
                return None;
            }
        }
        Some(*color)
    }
    pub fn fill<'a>(
        &mut self,
        fill: Fill,
        transform: Affine,
        brush: impl Into<BrushRef<'a>>,
        brush_transform: Option<Affine>,
        shape: &impl Shape,
    ) {
        self.push(Command::Fill(
            fill,
            transform,
            brush.into().to_owned(),
            brush_transform,
            Geometry::new(shape),
        ));
    }
    pub fn stroke<'a>(
        &mut self,
        stroke: &Stroke,
        transform: Affine,
        brush: impl Into<BrushRef<'a>>,
        brush_transform: Option<Affine>,
        shape: &impl Shape,
    ) {
        self.push(Command::Stroke(
            stroke.clone(),
            transform,
            brush.into().to_owned(),
            brush_transform,
            shape.to_path(0.1),
        ));
    }
    pub fn push_layer(
        &mut self,
        blend: impl Into<BlendMode>,
        alpha: f32,
        transform: Affine,
        shape: &impl Shape,
    ) {
        self.push(Command::Layer(
            blend.into(),
            alpha.clamp(0., 1.),
            transform,
            shape.to_path(0.1),
        ));
    }
    pub fn push_clip_layer(&mut self, transform: Affine, shape: &impl Shape) {
        self.push_layer(BlendMode::default(), 1., transform, shape);
    }
    /// Clip the composited result, including filter output that extends past its source.
    pub fn push_isolated_clip_layer(&mut self, transform: Affine, shape: &impl Shape) {
        self.push(Command::ClipGroup(transform, shape.to_path(0.1)));
    }
    /// True Gaussian filtering of a bounded content group; zero keeps the ordinary clip path.
    pub fn push_gaussian_layer(&mut self, transform: Affine, shape: &impl Shape, sigma: f64) {
        let sigma = if sigma.is_finite() {
            sigma.clamp(0., 3.) as f32
        } else {
            0.
        };
        if sigma < 0.015 {
            self.push_clip_layer(transform, shape);
        } else {
            self.push(Command::SoftLayer(transform, shape.to_path(0.1), sigma));
        }
    }
    /// A balanced copy for sampling already-painted content behind a material surface.
    pub fn snapshot(&self) -> Self {
        let mut result = self.clone();
        let mut depth = 0usize;
        for command in self.commands.iter() {
            match command {
                Command::Layer(..) | Command::SoftLayer(..) | Command::ClipGroup(..) => depth += 1,
                Command::Pop => depth = depth.saturating_sub(1),
                _ => {}
            }
        }
        for _ in 0..depth {
            result.pop_layer();
        }
        result
    }
    /// Frost only the sampled backdrop, leaving foreground text and controls sharp.
    pub fn push_frost_layer(&mut self, transform: Affine, shape: &impl Shape, sigma: f64) {
        let sigma = if sigma.is_finite() {
            sigma.clamp(0., 24.) as f32
        } else {
            0.
        };
        if sigma < 0.015 {
            self.push_clip_layer(transform, shape);
        } else {
            self.push(Command::SoftLayer(transform, shape.to_path(0.1), sigma));
        }
    }
    pub fn pop_layer(&mut self) {
        self.push(Command::Pop);
    }
    pub fn append(&mut self, scene: &Scene, transform: Option<Affine>) {
        if !scene.commands.is_empty() {
            self.push(Command::Append(
                scene.clone(),
                transform.unwrap_or(Affine::IDENTITY),
            ));
        }
    }
    pub fn draw_image<'a>(&mut self, image: impl Into<ImageBrushRef<'a>>, transform: Affine) {
        let image = image.into().to_owned();
        let rect = Rect::new(0., 0., image.image.width as f64, image.image.height as f64);
        self.push(Command::Fill(
            Fill::NonZero,
            transform,
            Brush::Image(image),
            None,
            Geometry::Rect(rect),
        ));
    }
    pub fn draw_blurred_rounded_rect(
        &mut self,
        transform: Affine,
        rect: Rect,
        color: peniko::Color,
        radius: f64,
        std_dev: f64,
    ) {
        self.push(Command::Blur(transform, rect, color, radius, std_dev));
    }
    pub fn draw_glyphs<'a>(&'a mut self, font: &FontData) -> GlyphBuilder<'a> {
        GlyphBuilder {
            scene: self,
            font: font.clone(),
            size: 16.,
            coords: vec![],
            transform: Affine::IDENTITY,
            brush: Brush::Solid(peniko::Color::BLACK),
            embolden: 0.,
        }
    }
}
pub struct GlyphBuilder<'a> {
    scene: &'a mut Scene,
    font: FontData,
    size: f32,
    coords: Vec<i16>,
    transform: Affine,
    brush: Brush,
    embolden: f32,
}
impl GlyphBuilder<'_> {
    pub fn font_size(mut self, size: f32) -> Self {
        self.size = size;
        self
    }
    /// Synthetic stem darkening in font units. The value is applied to the
    /// `upem`-sized outline glifo caches, so callers pass
    /// `stem_px * upem / font_size` to get a device-space stem delta of
    /// `stem_px` on each side of a stroke.
    pub fn embolden(mut self, font_units: f32) -> Self {
        self.embolden = font_units;
        self
    }
    pub fn normalized_coords(mut self, coords: &[i16]) -> Self {
        self.coords.extend_from_slice(coords);
        self
    }
    pub fn transform(mut self, transform: Affine) -> Self {
        self.transform = transform;
        self
    }
    pub fn brush<'b>(mut self, brush: impl Into<BrushRef<'b>>) -> Self {
        self.brush = brush.into().to_owned();
        self
    }
    pub fn draw(self, fill: Fill, glyphs: impl IntoIterator<Item = Glyph>) {
        self.scene.push(Command::Glyphs {
            font: self.font,
            size: self.size,
            coords: self.coords,
            transform: self.transform,
            brush: self.brush,
            fill,
            embolden: self.embolden,
            glyphs: glyphs.into_iter().collect(),
        });
    }
}

struct CachedImage {
    source: ImageSource,
    last_used: u64,
}
type ImageKey = (
    u64,
    u32,
    u32,
    std::mem::Discriminant<peniko::ImageFormat>,
    std::mem::Discriminant<peniko::ImageAlphaType>,
);
fn image_key(i: &peniko::ImageData) -> ImageKey {
    (
        i.data.id(),
        i.width,
        i.height,
        std::mem::discriminant(&i.format),
        std::mem::discriminant(&i.alpha_type),
    )
}
#[derive(Default)]
struct PaintCache {
    images: HashMap<ImageKey, CachedImage>,
    frame: u64,
}
impl PaintCache {
    fn prepare(
        &mut self,
        commands: &[Command],
        renderer: &mut vello_hybrid::Renderer,
        resources: &mut vello_hybrid::Resources,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        encoder: &mut wgpu::CommandEncoder,
    ) {
        for command in commands {
            let brush = match command {
                Command::Fill(_, _, b, _, _)
                | Command::Stroke(_, _, b, _, _)
                | Command::Glyphs { brush: b, .. } => b,
                Command::Append(child, _) => {
                    self.prepare(&child.commands, renderer, resources, device, queue, encoder);
                    continue;
                }
                _ => continue,
            };
            if let Brush::Image(i) = brush {
                let key = image_key(&i.image);
                if let Some(image) = self.images.get_mut(&key) {
                    image.last_used = self.frame;
                    continue;
                }
                let ImageSource::Pixmap(pixmap) = ImageSource::from_peniko_image_data(&i.image)
                else {
                    unreachable!()
                };
                let id = renderer.upload_image(resources, device, queue, encoder, &pixmap);
                self.images.insert(
                    key,
                    CachedImage {
                        source: ImageSource::opaque_id_with_transparency_hint(
                            id,
                            pixmap.may_have_transparency(),
                        ),
                        last_used: self.frame,
                    },
                );
            }
        }
    }
    fn resolve(&mut self, brush: &Brush) -> PaintType {
        match brush {
            Brush::Solid(c) => PaintType::Solid(*c),
            Brush::Gradient(g) => PaintType::Gradient(g.clone()),
            Brush::Image(i) => {
                let key = image_key(&i.image);
                let cached = self
                    .images
                    .get_mut(&key)
                    .expect("image must be uploaded before replay");
                cached.last_used = self.frame;
                PaintType::Image(ImageBrush {
                    image: cached.source.clone(),
                    sampler: i.sampler,
                })
            }
        }
    }
    fn maintain(&mut self) {
        self.frame = self.frame.wrapping_add(1);
    }
    fn retire(
        &mut self,
        renderer: &mut vello_hybrid::Renderer,
        resources: &mut vello_hybrid::Resources,
        encoder: &mut wgpu::CommandEncoder,
    ) {
        // Clear freed slots after this frame's draws. Reusing a slot earlier would let
        // an encoded clear overwrite the queue's newly uploaded pixels.
        let stale: Vec<_> = self
            .images
            .iter()
            .filter(|(_, v)| self.frame.wrapping_sub(v.last_used) > 2)
            .map(|(k, _)| *k)
            .collect();
        for key in stale {
            if let Some(CachedImage {
                source: ImageSource::OpaqueId { id, .. },
                ..
            }) = self.images.remove(&key)
            {
                renderer.destroy_image(resources, encoder, id);
            }
        }
    }
}

fn contains_filter(commands: &[Command]) -> bool {
    commands.iter().any(|c| match c {
        Command::SoftLayer(..) => true,
        Command::Append(child, _) => contains_filter(&child.commands),
        _ => false,
    })
}
fn layer_contains_filter(commands: &[Command]) -> bool {
    let mut depth = 0usize;
    for c in commands {
        match c {
            Command::SoftLayer(..) => return true,
            Command::Append(child, _) if contains_filter(&child.commands) => return true,
            Command::Layer(..) | Command::ClipGroup(..) => depth += 1,
            Command::Pop => {
                if depth == 0 {
                    return false;
                }
                depth -= 1
            }
            _ => {}
        }
    }
    false
}
fn replay(
    commands: &[Command],
    root: Affine,
    scene: &mut vello_hybrid::Scene,
    resources: &mut vello_hybrid::Resources,
    cache: &mut PaintCache,
    layers: &mut Vec<bool>,
) {
    for (index, command) in commands.iter().enumerate() {
        match command {
            Command::Fill(fill, tr, brush, bt, shape) => {
                scene.set_transform(root * *tr);
                scene.set_paint_transform(bt.unwrap_or(Affine::IDENTITY));
                scene.set_paint(cache.resolve(brush));
                scene.set_fill_rule(*fill);
                match shape {
                    Geometry::Rect(r) => scene.fill_rect(r),
                    Geometry::Path(p) => scene.fill_path(p),
                }
            }
            Command::Stroke(stroke, tr, brush, bt, path) => {
                scene.set_transform(root * *tr);
                scene.set_paint_transform(bt.unwrap_or(Affine::IDENTITY));
                scene.set_paint(cache.resolve(brush));
                scene.set_stroke(stroke.clone());
                scene.stroke_path(path);
            }
            Command::Layer(blend, alpha, tr, path) => {
                scene.set_transform(root * *tr);
                scene.set_fill_rule(Fill::NonZero);
                // A plain clip needs no isolated color texture. Opacity groups still
                // use a real layer so overlapping children receive group alpha once.
                // Filters shift their input viewport. Clip their parents after compositing,
                // so inherited clip paths stay in the output coordinate system.
                let clip = *alpha == 1.
                    && *blend == BlendMode::default()
                    && !layer_contains_filter(&commands[index + 1..]);
                if clip {
                    scene.push_clip_path(path)
                } else {
                    scene.push_layer(Some(path), Some(*blend), Some(*alpha), None, None);
                }
                layers.push(clip);
            }
            Command::ClipGroup(tr, path) => {
                scene.set_transform(root * *tr);
                scene.set_fill_rule(Fill::NonZero);
                scene.push_layer(Some(path), None, None, None, None);
                layers.push(false);
            }
            Command::SoftLayer(tr, path, sigma) => {
                scene.set_transform(root * *tr);
                scene.set_fill_rule(Fill::NonZero);
                let filter = vello_common::filter_effects::Filter::from_function(
                    vello_common::filter_effects::FilterFunction::Blur { radius: *sigma },
                );
                scene.push_layer(Some(path), None, None, None, Some(filter));
                layers.push(false);
            }
            Command::Pop => {
                if layers.pop() == Some(true) {
                    scene.pop_clip_path()
                } else {
                    scene.pop_layer()
                }
            }
            Command::Append(child, tr) => {
                replay(&child.commands, root * *tr, scene, resources, cache, layers)
            }
            Command::Blur(tr, rect, color, radius, std_dev) => {
                scene.set_transform(root * *tr);
                scene.reset_paint_transform();
                scene.set_paint(*color);
                scene.fill_blurred_rounded_rect(rect, *radius as f32, *std_dev as f32, false);
            }
            Command::Glyphs {
                font,
                size,
                coords,
                transform,
                brush,
                fill,
                embolden,
                glyphs,
            } => {
                scene.set_transform(root * *transform);
                scene.reset_paint_transform();
                scene.set_paint(cache.resolve(brush));
                scene.set_fill_rule(*fill);
                // Keep unhinted outlines, including variable fonts, on the proven rendering path.
                let run = scene
                    .glyph_run(resources, font)
                    .font_size(*size)
                    .normalized_coords(coords)
                    .hint(false);
                // Zero keeps the builder's default (no expansion) so the baseline
                // command stream and its outline cache are untouched.
                let run = if *embolden > 0. {
                    run.font_embolden(FontEmbolden::new(Diagonal2::new(
                        *embolden as f64,
                        *embolden as f64,
                    )))
                } else {
                    run
                };
                run.fill_glyphs(glyphs.iter().copied());
            }
        }
    }
}

/// Persistent CPU preparation and GPU resources; no compute rasterizer is constructed.
pub struct Renderer {
    pub cpu_timings: [f64; 3],
    renderer: vello_hybrid::Renderer,
    resources: vello_hybrid::Resources,
    scene: vello_hybrid::Scene,
    paints: PaintCache,
}
impl Renderer {
    pub fn new(
        device: &wgpu::Device,
        format: wgpu::TextureFormat,
        width: u32,
        height: u32,
    ) -> Self {
        Self::with_filter_policy(device, format, width, height, false)
    }

    pub fn with_filter_policy(
        device: &wgpu::Device,
        format: wgpu::TextureFormat,
        width: u32,
        height: u32,
        defer_filter_pipeline: bool,
    ) -> Self {
        let settings = vello_hybrid::RenderSettings {
            defer_filter_pipeline,
            memory_settings: vello_hybrid::MemorySettings {
                // Covers are decoded to thumbnail sizes by the callers. Allocate image pages lazily.
                image_atlas_config: vello_hybrid::AtlasConfig {
                    atlas_size: (1024, 1024),
                    ..Default::default()
                },
                layers_config: vello_hybrid::LayersConfig {
                    min_texture_size: vello_hybrid::SizeU16::new(256),
                    ..Default::default()
                },
            },
            ..Default::default()
        };
        let (renderer, resources) = vello_hybrid::Renderer::new_with(
            device,
            &vello_hybrid::RenderTargetConfig {
                format,
                width,
                height,
            },
            settings,
        );
        Self {
            cpu_timings: [0.; 3],
            renderer,
            resources,
            scene: vello_hybrid::Scene::new(width as u16, height as u16),
            paints: PaintCache::default(),
        }
    }
    pub fn render(
        &mut self,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        encoder: &mut wgpu::CommandEncoder,
        scene: &Scene,
        scale: f64,
        width: u32,
        height: u32,
        view: &wgpu::TextureView,
    ) -> Result<(), String> {
        self.prepare(device, queue, encoder, scene, scale, width, height)?;
        self.render_prepared(device, queue, encoder, width, height, view)
    }
    /// Prepare paths and image uploads while the preceding frame is on the GPU.
    pub fn prepare(
        &mut self,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        encoder: &mut wgpu::CommandEncoder,
        scene: &Scene,
        scale: f64,
        width: u32,
        height: u32,
    ) -> Result<(), String> {
        let w = u16::try_from(width).map_err(|_| "render width exceeds 65535")?;
        let h = u16::try_from(height).map_err(|_| "render height exceeds 65535")?;
        let started = std::time::Instant::now();
        self.scene.reset_and_resize(w, h);
        self.paints.maintain();
        self.paints.prepare(
            &scene.commands,
            &mut self.renderer,
            &mut self.resources,
            device,
            queue,
            encoder,
        );
        let prepared_at = std::time::Instant::now();
        replay(
            &scene.commands,
            Affine::scale(scale),
            &mut self.scene,
            &mut self.resources,
            &mut self.paints,
            &mut Vec::new(),
        );

        self.cpu_timings[0] = prepared_at.duration_since(started).as_secs_f64() * 1000.;
        self.cpu_timings[1] = prepared_at.elapsed().as_secs_f64() * 1000.;
        Ok(())
    }
    /// Encode the prepared scene once a swapchain texture becomes available.
    pub fn render_prepared(
        &mut self,
        device: &wgpu::Device,
        queue: &wgpu::Queue,
        encoder: &mut wgpu::CommandEncoder,
        width: u32,
        height: u32,
        view: &wgpu::TextureView,
    ) -> Result<(), String> {
        let started = std::time::Instant::now();
        self.renderer
            .render(
                &self.scene,
                &mut self.resources,
                device,
                queue,
                encoder,
                &vello_hybrid::RenderSize { width, height },
                view,
                &vello_hybrid::TextureBindings::new(),
            )
            .map_err(|e| e.to_string())?;
        self.cpu_timings[2] = started.elapsed().as_secs_f64() * 1000.;
        self.paints
            .retire(&mut self.renderer, &mut self.resources, encoder);
        Ok(())
    }
}

#[cfg(test)]
mod scene_storage_tests {
    use super::*;
    #[test]
    fn uniform_backdrop_requires_opaque_complete_coverage() {
        let mut scene = Scene::new();
        let bounds = Rect::new(0., 0., 400., 300.);
        scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            peniko::Color::WHITE,
            None,
            &bounds,
        );
        let sample = Rect::new(10., 10., 90., 90.);
        assert_eq!(
            scene.uniform_color(sample, Affine::IDENTITY),
            Some(peniko::Color::WHITE)
        );
        assert!(scene
            .uniform_color(sample, Affine::translate((100., 100.)))
            .is_none());
        assert!(scene
            .uniform_color(Rect::new(-1., 0., 10., 10.), Affine::IDENTITY)
            .is_none());
        scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            peniko::Color::BLACK,
            None,
            &sample,
        );
        assert!(scene.uniform_color(sample, Affine::IDENTITY).is_none());
        scene.reset();
        scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            peniko::Color::TRANSPARENT,
            None,
            &bounds,
        );
        assert!(scene.uniform_color(sample, Affine::IDENTITY).is_none());
    }
    #[test]
    fn reset_detaches_while_the_presented_frame_remains_valid() {
        let mut scene = Scene::new();
        scene.fill(
            Fill::NonZero,
            Affine::IDENTITY,
            peniko::Color::BLACK,
            None,
            &Rect::new(0., 0., 10., 10.),
        );
        let presented = scene.clone();
        let old = Arc::as_ptr(&presented.commands);
        scene.reset();
        assert!(scene.is_empty());
        assert_eq!(presented.commands.len(), 1);
        assert_eq!(Arc::as_ptr(&presented.commands), old);
        assert_eq!(scene.commands.capacity(), 0);
    }
    #[test]
    fn reset_reuses_the_buffer_when_no_snapshot_owns_it() {
        let mut scene = Scene::new();
        scene.pop_layer();
        let capacity = scene.commands.capacity();
        scene.reset();
        assert!(scene.is_empty());
        assert_eq!(scene.commands.capacity(), capacity);
    }
}
