//! Frame-time cost of the text-quality policy, measured through
//! [`Renderer::prepare`] — the same CPU stage the app reports in
//! `cpu_timings[0..2]`.
//!
//! Run with:
//! ```text
//! cargo test -p dotisle-render --release --test text_perf -- --ignored --nocapture
//! ```
//!
//! It reports two numbers per policy:
//!
//! * **cold** — the first frame, where every glyph outline misses glifo's
//!   outline cache and pays `kurbo::expand_path`.
//! * **warm** — the median of later frames, where outlines come from cache.
//!
//! The difference between policies on the warm path is the real per-frame cost;
//! the cold path is what the first paint of a card costs.

#![cfg(windows)]

use dotisle_render::{draw::Text, text_quality::TextQuality};
use std::time::Instant;
use vello::{
    kurbo::{Affine, Rect},
    peniko::{Color, Fill},
    wgpu, Renderer, Scene,
};

const W: u32 = 476;
const H: u32 = 192;
const FRAMES: usize = 60;

fn open_device() -> (wgpu::Device, wgpu::Queue) {
    let mut descriptor = wgpu::InstanceDescriptor::new_without_display_handle();
    descriptor.backends = wgpu::Backends::DX12;
    descriptor.backend_options.dx12.shader_compiler = wgpu::Dx12Compiler::Fxc;
    let instance = wgpu::Instance::new(descriptor);
    let adapter = pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions {
        power_preference: wgpu::PowerPreference::HighPerformance,
        ..Default::default()
    }))
    .expect("DX12 adapter");
    pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
        label: Some("text-perf"),
        required_limits: wgpu::Limits {
            max_non_sampler_bindings: 4096,
            ..Default::default()
        },
        ..Default::default()
    }))
    .expect("DX12 device")
}

/// A music-card-shaped text load: title, artist, two time labels, and a
/// lyric line, at the sizes the card actually uses.
fn build_scene(text: &mut Text, quality: TextQuality) -> Scene {
    text.set_quality(quality);
    let mut scene = Scene::new();
    scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        Color::from_rgb8(12, 12, 14),
        None,
        &Rect::new(0., 0., W as f64, H as f64),
    );
    let white = 0xfff2f3f5;
    let grey = 0xffa1a4ab;
    text.line_fixed(
        &mut scene,
        "夜航西飞",
        Rect::new(16., 20., 300., 44.),
        20.,
        white,
        600,
        0.,
    );
    text.line_fixed(
        &mut scene,
        "The Midnight Sun",
        Rect::new(16., 46., 300., 66.),
        14.,
        grey,
        400,
        0.,
    );
    text.line_fixed(
        &mut scene,
        "0:42",
        Rect::new(16., 150., 60., 170.),
        12.,
        grey,
        400,
        0.,
    );
    text.line_fixed(
        &mut scene,
        "3:58",
        Rect::new(400., 150., 460., 170.),
        12.,
        grey,
        400,
        0.,
    );
    text.line_fixed(
        &mut scene,
        "我们穿过云层，看见整片海",
        Rect::new(16., 110., 440., 134.),
        16.,
        white,
        400,
        0.,
    );
    scene
}

fn median(mut values: Vec<f64>) -> f64 {
    values.sort_by(|a, b| a.partial_cmp(b).unwrap());
    values[values.len() / 2]
}

#[test]
#[ignore = "requires a real Windows DX12 device"]
fn policy_frame_cost() {
    let (device, queue) = open_device();
    let format = wgpu::TextureFormat::Rgba8Unorm;
    let mut text = Text::new_lazy_japanese();

    // Process-level warm-up: the very first `Renderer::new` + `prepare` in a
    // process pays for pipeline creation and font enumeration. Do it once on a
    // throwaway renderer so neither policy is charged for it.
    {
        let scene = build_scene(&mut text, TextQuality::baseline());
        let mut renderer = Renderer::new(&device, format, W, H);
        let mut encoder = device.create_command_encoder(&Default::default());
        renderer
            .prepare(&device, &queue, &mut encoder, &scene, 1., W, H)
            .unwrap();
    }

    // Two passes with opposite order: the second policy in a pass inherits a
    // warm glyph/outline cache, so a single ordering would bias the numbers.
    // Warm-path medians should agree across passes; that is the real cost.
    for pass in 0..2 {
        let order = if pass == 0 {
            [("baseline", TextQuality::baseline()), ("macos", TextQuality::macos_style())]
        } else {
            [("macos", TextQuality::macos_style()), ("baseline", TextQuality::baseline())]
        };
        for (name, quality) in order {
            let scene = build_scene(&mut text, quality);
            let mut renderer = Renderer::new(&device, format, W, H);
            let mut encoder = device.create_command_encoder(&Default::default());

            let started = Instant::now();
            renderer
                .prepare(&device, &queue, &mut encoder, &scene, 1., W, H)
                .unwrap();
            let cold = started.elapsed().as_secs_f64() * 1000.;

            let mut warm = Vec::with_capacity(FRAMES);
            for _ in 0..FRAMES {
                let started = Instant::now();
                renderer
                    .prepare(&device, &queue, &mut encoder, &scene, 1., W, H)
                    .unwrap();
                warm.push(started.elapsed().as_secs_f64() * 1000.);
            }
            // `cpu_timings[1]` is the replay stage alone; it is the part the
            // glyph policy touches, so report it next to the wall-clock numbers.
            let replay = renderer.cpu_timings[1];
            println!(
                "{{\"pass\":{pass},\"policy\":\"{name}\",\"cold_ms\":{cold:.3},\
                 \"warm_median_ms\":{:.3},\"warm_min_ms\":{:.3},\"replay_ms\":{replay:.3}}}",
                median(warm.clone()),
                warm.iter().cloned().fold(f64::INFINITY, f64::min),
            );
        }
    }
}
