//! A/B capture harness for the text-quality policy.
//!
//! Renders the same strings under [`TextQuality::baseline`] and
//! [`TextQuality::macos_style`], writes both PNGs, and prints machine-readable
//! metrics (ink amount, dark-pixel count, mean stem run length, pixel diff).
//!
//! Run with:
//! ```text
//! cargo test -p dotisle-render --test text_ab -- --ignored --nocapture
//! ```
//!
//! It is `#[ignore]`d because it needs a real DX12 device, like the other GPU
//! tests in this workspace.

#![cfg(windows)]

use dotisle_render::{
    draw::Text,
    surface::Offscreen,
    text_quality::TextQuality,
};
use vello::{
    kurbo::{Affine, Rect},
    peniko::{Color, Fill},
    Scene,
};

/// Band wide enough for the widest sample at 32 DIP, and one line tall.
const W: u32 = 900;
const H: u32 = 52;

struct Raster {
    pixels: Vec<u8>,
    width: u32,
    height: u32,
}

impl Raster {
    /// Luminance-weighted ink: `sum(255 - luma)` over the image, i.e. how much
    /// light the glyphs removed. Comparable across sizes because the canvas is
    /// the same.
    fn ink(&self) -> u64 {
        self.pixels
            .chunks_exact(4)
            .map(|p| {
                let luma = (p[0] as u32 * 77 + p[1] as u32 * 150 + p[2] as u32 * 29) >> 8;
                255u64.saturating_sub(luma as u64)
            })
            .sum()
    }

    /// Pixels at least 50% covered by ink.
    fn dark_pixels(&self) -> u64 {
        self.pixels
            .chunks_exact(4)
            .filter(|p| {
                let luma = (p[0] as u32 * 77 + p[1] as u32 * 150 + p[2] as u32 * 29) >> 8;
                luma < 128
            })
            .count() as u64
    }

    /// Mean length of horizontal dark runs over rows that contain ink.
    ///
    /// A vertical stem shows up as a short run; widening it by `d` pixels on
    /// each side raises the mean run by about `2d`, so this is the direct
    /// observable for stem darkening.
    fn mean_stem_run(&self) -> f64 {
        let mut runs = 0u64;
        let mut length = 0u64;
        for row in 0..self.height {
            let mut current = 0u64;
            let mut row_has_ink = false;
            for col in 0..self.width {
                let i = ((row * self.width + col) * 4) as usize;
                let p = &self.pixels[i..i + 4];
                let luma = (p[0] as u32 * 77 + p[1] as u32 * 150 + p[2] as u32 * 29) >> 8;
                if luma < 128 {
                    current += 1;
                    row_has_ink = true;
                } else if current > 0 {
                    runs += 1;
                    length += current;
                    current = 0;
                }
            }
            if current > 0 {
                runs += 1;
                length += current;
            }
            let _ = row_has_ink;
        }
        if runs == 0 {
            0.
        } else {
            length as f64 / runs as f64
        }
    }

    fn diff(&self, other: &Self) -> (u64, u32) {
        let mut count = 0u64;
        let mut max = 0u32;
        for (a, b) in self.pixels.chunks_exact(4).zip(other.pixels.chunks_exact(4)) {
            let d = a
                .iter()
                .zip(b.iter())
                .map(|(x, y)| (*x as i32 - *y as i32).unsigned_abs())
                .max()
                .unwrap_or(0);
            if d > 2 {
                count += 1;
            }
            max = max.max(d);
        }
        (count, max)
    }
}

fn render(
    gpu: &mut Offscreen,
    text: &mut Text,
    quality: TextQuality,
    family: Option<&str>,
    sample: &str,
    size: f32,
    path: &std::path::Path,
) -> Raster {
    text.set_quality(quality);
    let mut scene = Scene::new();
    scene.fill(
        Fill::NonZero,
        Affine::IDENTITY,
        Color::WHITE,
        None,
        &Rect::new(0., 0., W as f64, H as f64),
    );
    let band = Rect::new(8., 4., W as f64 - 8., H as f64 - 4.);
    match family {
        Some(family) => text.line_face(
            &mut scene,
            family,
            sample,
            band,
            size,
            0xff000000,
            400,
            0.,
        ),
        // Production UI stack. `line_fixed` (not `draw_argb`) because the latter
        // takes the *baseline* origin and clips from `y - 2` downwards, which
        // hides most of a 32 DIP line; `line_fixed` takes a top-left box and is
        // what the music card and notification card actually call.
        None => text.line_fixed(&mut scene, sample, band, size, 0xff000000, 400, 0.),
    }
    gpu.capture(&scene, W, H, path).expect("capture");
    let image = image::open(path).expect("open capture").to_rgba8();
    Raster {
        width: image.width(),
        height: image.height(),
        pixels: image.into_raw(),
    }
}

#[test]
#[ignore = "requires a real Windows DX12 device"]
fn ab_text_quality_matrix() {
    let out = std::env::temp_dir().join("dotisle-text-ab");
    std::fs::create_dir_all(&out).unwrap();
    let mut gpu = Offscreen::new(W, H).expect("offscreen device");
    let mut text = Text::new_lazy_japanese();

    // (family, sample) pairs. `None` means the production UI stack. Samples stay
    // short enough that 32 DIP still fits inside the 520 px band.
    let cases: [(&str, Option<&str>, &str); 4] = [
        ("ui-mixed", None, "DotIsle 点屿"),
        ("segoe", Some("Segoe UI Variable"), "Hamburgefons 0123"),
        ("noto-sc", Some("Noto Sans SC"), "中文小字永和九年"),
        ("noto-sc-stem", Some("Noto Sans SC"), "中田由甲申"),
    ];
    let sizes = [12.0f32, 13.0, 14.0, 16.0, 20.0, 32.0];

    let mut rows = Vec::new();
    for (name, family, sample) in cases {
        for size in sizes {
            let base_path = out.join(format!("{name}-{size}-baseline.png"));
            let mac_path = out.join(format!("{name}-{size}-macos.png"));
            let base = render(
                &mut gpu,
                &mut text,
                TextQuality::baseline(),
                family,
                sample,
                size,
                &base_path,
            );
            let mac = render(
                &mut gpu,
                &mut text,
                TextQuality::macos_style(),
                family,
                sample,
                size,
                &mac_path,
            );
            let (diff_px, diff_max) = base.diff(&mac);
            let row = format!(
                "{{\"case\":\"{name}\",\"size\":{size},\
                 \"ink_base\":{},\"ink_macos\":{},\"ink_delta_pct\":{:.2},\
                 \"dark_base\":{},\"dark_macos\":{},\
                 \"stem_base\":{:.3},\"stem_macos\":{:.3},\"stem_delta\":{:.3},\
                 \"diff_px\":{diff_px},\"diff_max\":{diff_max}}}",
                base.ink(),
                mac.ink(),
                (mac.ink() as f64 - base.ink() as f64) * 100. / base.ink().max(1) as f64,
                base.dark_pixels(),
                mac.dark_pixels(),
                base.mean_stem_run(),
                mac.mean_stem_run(),
                mac.mean_stem_run() - base.mean_stem_run(),
            );
            println!("{row}");
            rows.push(row);
        }
    }
    std::fs::write(
        out.join("metrics.json"),
        format!("[\n{}\n]\n", rows.join(",\n")),
    )
    .unwrap();
    println!("captures: {}", out.display());
}

/// CJK stress test: a dense glyph must not collapse into a solid blob.
///
/// Counts "holes" — connected background regions fully enclosed by ink — inside
/// the glyph box. Dense Chinese characters rely on those counters to stay
/// legible; if darkening is too strong they fill in and the hole count drops.
/// A 3x3 median-free flood fill from the border is enough for this check.
#[test]
#[ignore = "requires a real Windows DX12 device"]
fn dense_cjk_keeps_its_counters() {
    let out = std::env::temp_dir().join("dotisle-text-ab-cjk");
    std::fs::create_dir_all(&out).unwrap();
    let mut gpu = Offscreen::new(W, H).expect("offscreen device");
    let mut text = Text::new_lazy_japanese();
    // 鑫 has three stacked 金 components: very dense at 12 DIP.
    let sample = "鑫 曩 鬱";
    for size in [12.0f32, 13.0] {
        let base = render(
            &mut gpu,
            &mut text,
            TextQuality::baseline(),
            Some("Noto Sans SC"),
            sample,
            size,
            &out.join(format!("cjk-{size}-base.png")),
        );
        let mac = render(
            &mut gpu,
            &mut text,
            TextQuality::macos_style(),
            Some("Noto Sans SC"),
            sample,
            size,
            &out.join(format!("cjk-{size}-mac.png")),
        );
        let (base_holes, base_ink) = counters(&base);
        let (mac_holes, mac_ink) = counters(&mac);
        println!(
            "{{\"size\":{size},\"holes_base\":{base_holes},\"holes_macos\":{mac_holes},\
             \"ink_base\":{base_ink},\"ink_macos\":{mac_ink}}}"
        );
        // The darkening may close a few tiny counters, but must not merge them
        // wholesale: losing more than a third means the glyph is smearing.
        assert!(
            mac_holes * 3 >= base_holes * 2,
            "size {size}: counters collapsed {base_holes} -> {mac_holes}"
        );
    }
}

/// `(enclosed background regions, ink)` for one raster.
fn counters(raster: &Raster) -> (u32, u64) {
    let (w, h) = (raster.width as usize, raster.height as usize);
    let dark = |x: usize, y: usize| {
        let i = (y * w + x) * 4;
        let p = &raster.pixels[i..i + 4];
        let luma = (p[0] as u32 * 77 + p[1] as u32 * 150 + p[2] as u32 * 29) >> 8;
        luma < 128
    };
    let mut seen = vec![false; w * h];
    let mut stack = Vec::new();
    for x in 0..w {
        stack.push((x, 0));
        stack.push((x, h - 1));
    }
    for y in 0..h {
        stack.push((0, y));
        stack.push((w - 1, y));
    }
    while let Some((x, y)) = stack.pop() {
        if x >= w || y >= h || seen[y * w + x] || dark(x, y) {
            continue;
        }
        seen[y * w + x] = true;
        stack.extend([(x + 1, y), (x.wrapping_sub(1), y), (x, y + 1), (x, y.wrapping_sub(1))]);
    }
    // Remaining unvisited non-dark cells are enclosed background. Count
    // connected components of at least two pixels so single AA specks don't
    // count as counters.
    let mut holes = 0u32;
    for y in 1..h - 1 {
        for x in 1..w - 1 {
            if seen[y * w + x] || dark(x, y) {
                continue;
            }
            let mut area = 0u32;
            let mut stack = vec![(x, y)];
            seen[y * w + x] = true;
            while let Some((cx, cy)) = stack.pop() {
                area += 1;
                for (nx, ny) in [
                    (cx + 1, cy),
                    (cx.wrapping_sub(1), cy),
                    (cx, cy + 1),
                    (cx, cy.wrapping_sub(1)),
                ] {
                    if nx < w && ny < h && !seen[ny * w + nx] && !dark(nx, ny) {
                        seen[ny * w + nx] = true;
                        stack.push((nx, ny));
                    }
                }
            }
            if area >= 2 {
                holes += 1;
            }
        }
    }
    (holes, raster.ink())
}

/// Verifies the two policies actually diverge, and that the baseline policy
/// still produces a non-empty raster (so the diff is meaningful).
#[test]
#[ignore = "requires a real Windows DX12 device"]
fn baseline_and_macos_style_differ_on_small_text() {
    let out = std::env::temp_dir().join("dotisle-text-ab-smoke");
    std::fs::create_dir_all(&out).unwrap();
    let mut gpu = Offscreen::new(W, H).expect("offscreen device");
    let mut text = Text::new_lazy_japanese();
    let base = render(
        &mut gpu,
        &mut text,
        TextQuality::baseline(),
        None,
        "DotIsle 点屿",
        12.0,
        &out.join("base.png"),
    );
    let mac = render(
        &mut gpu,
        &mut text,
        TextQuality::macos_style(),
        None,
        "DotIsle 点屿",
        12.0,
        &out.join("mac.png"),
    );
    assert!(base.dark_pixels() > 50, "baseline must draw text");
    assert!(mac.dark_pixels() > base.dark_pixels(), "stem darkening must add ink");
    let (diff_px, _) = base.diff(&mac);
    assert!(diff_px > 0, "policies must differ");

    // Switching back must restore the baseline raster bit-for-bit: the policy is
    // the only thing that changed, so nothing may leak through the caches.
    let again = render(
        &mut gpu,
        &mut text,
        TextQuality::baseline(),
        None,
        "DotIsle 点屿",
        12.0,
        &out.join("base-again.png"),
    );
    let (leak, worst) = base.diff(&again);
    assert_eq!(leak, 0, "baseline drifted after a policy switch (max {worst})");
    assert_eq!(base.pixels, again.pixels);
}
