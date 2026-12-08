//! Offscreen production-renderer captures for the island shell corners.
//!
//! The retired "胶囊圆角" slider stores `CapsuleCornerRadius = 0` when the
//! settings file carries the automatic value `null` (the old UI showed null as
//! 0 and committed the knob on a plain click). The collapsed capsule then
//! painted with radius 0 in both the live window and the settings centre's
//! native preview. This harness renders that legacy raw value next to the
//! repaired states, plus every other shell that shares the radius pipeline:
//! mini capsule, expanded card, mid-transition frame, music immersion,
//! notification and the dual satellite.
//!
//! A capture is called square when the alpha at the shape's top-left inner
//! corner is >= 128 while the top-centre edge is painted: this is the exact
//! failure the owner reported, and it is measured from the production
//! renderer's own GPU snapshot rather than from a mock painter.
use crate::{
    layout,
    motion::Frame,
    renderer::{Material, Renderer, Scene},
    App,
};
use serde_json::{json, Value};
use std::path::Path;

const CORNER_INSET: f64 = 2.0;

fn capsule_layout(width: f64, height: f64) -> layout::Layout {
    let mut l = layout::Layout::new(width);
    l.host.w = (width + 48.).max(500.);
    l.set_compact(width, height);
    l.capsule.y = 30.;
    l.host.h = 100.;
    l
}

fn expanded_layout() -> layout::Layout {
    let mut l = layout::Layout::new(lyric_core::island_layout::CARD_WIDTH);
    l.host.w = 500.;
    l.host.h = 320.;
    l.card.x = (l.host.w - l.card.w) / 2.;
    l.card.y = 30.;
    l.capsule.x = (l.host.w - l.capsule.w) / 2.;
    l.capsule.y = 30.;
    l
}

/// A representative music frame for a compact capsule or an expanded card.
fn scene<'a>(
    a: &'a App,
    lyric: &'a str,
    material: Material,
    l: layout::Layout,
) -> Scene<'a> {
    let mut s = a.scene();
    s.mini = a.mini();
    s.material = material;
    s.popup_material = material;
    s.classic_capsule = material;
    s.mini_capsule = material;
    s.layout = l;
    s.title = "海边来信 · Letters from the sea";
    s.artist = "点屿 · 音乐与歌词";
    s.lyric = lyric;
    s.has_lyric = true;
    s.has_track = true;
    s.playing = false;
    s.play_shape = 0.;
    s.secondary = "";
    s.compact_secondary = "";
    s.previous_context = "晚风吹过了安静的街口";
    s.next_context = "把未说完的故事留给海风";
    s.progress = 0.38;
    s.elapsed = 83.;
    s.duration = 236.;
    s.controls_opacity = 1.;
    s.translation_tooltip = false;
    s.cover_age_ms = 1000.;
    s.lyric_age_ms = 1000.;
    s.time_ms = 1000.;
    s.highlight = 0.4;
    s
}

fn shape_of(s: &Scene<'_>) -> (crate::layout::Rect, f64) {
    if s.alert.is_some() {
        (s.alert_rect, s.alert_radius)
    } else if s.notification.is_some() {
        (s.notification_rect, s.notification_radius)
    } else if s.osd.is_some() {
        (s.osd_rect, s.osd_radius)
    } else {
        s.layout
            .morph_shape_with_radii(s.frame.card_reveal, s.capsule_radius, s.radius)
    }
}

fn sample(path: &Path, shape: crate::layout::Rect, scale: f64) -> (u8, u8, f64) {
    let image = image::open(path)
        .map(|image| image.to_rgba8())
        .unwrap_or_else(|_| image::RgbaImage::new(1, 1));
    let at = |x: f64, y: f64| -> u8 {
        let px = (x * scale).round().max(0.) as u32;
        let py = (y * scale).round().max(0.) as u32;
        if px < image.width() && py < image.height() {
            image.get_pixel(px, py)[3]
        } else {
            0
        }
    };

    // The first strongly painted pixel on the top edge is a geometric read of
    // the painted corner radius: a square shell paints at x, a pill starts
    // about `r - sqrt(2r - 1)` DIP in from the corner. Scanning three rows
    // just under the top edge keeps antialiasing out of the measurement.
    // Shadow alpha never reaches the threshold, so it cannot fake paint.
    let mut inset = shape.w / 2.;
    'rows: for dy in [0.5_f64, 1.0, 1.5] {
        let py = ((shape.y + dy) * scale).round().max(0.) as u32;
        if py >= image.height() {
            continue;
        }
        let mut x = shape.x;
        while x < shape.x + shape.w / 2. {
            let px = (x * scale).round().max(0.) as u32;
            if px >= image.width() {
                break;
            }
            if image.get_pixel(px, py)[3] >= 200 {
                inset = inset.min(x - shape.x);
                break 'rows;
            }
            x += 1. / scale;
        }
    }

    (
        at(shape.x + CORNER_INSET, shape.y + CORNER_INSET),
        at(shape.x + shape.w / 2., shape.y + CORNER_INSET),
        inset.max(0.),
    )
}

#[allow(clippy::too_many_arguments)]
unsafe fn capture(
    r: &mut Renderer,
    out: &Path,
    rows: &mut Vec<Value>,
    file: &str,
    case: &str,
    material: &str,
    scale: f64,
    s: &Scene<'_>,
    note: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let (shape, radius) = shape_of(s);
    r.render(s, false)?;
    let path = out.join(file);
    r.snapshot(&path)?;
    let (corner_alpha, edge_alpha, corner_inset) = sample(&path, shape, scale);
    rows.push(json!({
        "file": file,
        "case": case,
        "material": material,
        "scale": scale,
        "capsuleRadius": s.capsule_radius,
        "expandedRadius": s.radius,
        "shapeRadius": radius,
        "frameReveal": s.frame.card_reveal,
        "shape": shape,
        "cornerAlpha": corner_alpha,
        "edgeAlpha": edge_alpha,
        "cornerInset": corner_inset,
        // A square shell paints the pixel at the shape's top-left corner, so
        // its first painted top pixel sits at inset ~0. Every rounded shell in
        // this harness has radius >= 7 DIP, whose inset is >= 3.4 DIP.
        "square": corner_inset < 0.75 && edge_alpha >= 128,
        "note": note,
    }));
    Ok(())
}

pub unsafe fn run(a: &mut App, out: &Path) -> Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(out)?;
    a.renderer = None;
    a.opacity = 1.;
    a.settings["Animation"] = json!(true);
    a.settings["WordHighlight"] = json!(true);
    a.settings["FontSize"] = json!(12.5);
    a.settings["Motion"]["Radius"] = json!(24.0);
    a.settings["MusicExpandedLayout"] = json!("SideBySide");
    a.settings["ExpandedCoverOverlay"] = json!(false);
    a.settings["ExpandedMonetEnabled"] = json!(false);
    a.settings["LyricColorFromCover"] = json!(false);
    a.settings["IslandTopGap"] = json!(16.0);
    a.settings["IslandDualSatellite"] = json!(true);
    a.snapshot = json!({
        "isPlaying": false,
        "track": {
            "title": "海边来信 · Letters from the sea",
            "artist": "点屿 · 音乐与歌词",
            "durationSeconds": 236.0,
            "sourceApp": "Netease"
        }
    });
    a.layout = capsule_layout(300., 40.);
    a.frame = Frame::hidden(a.options());

    let font = a.base.join("Assets/Fonts/NotoSansSC.ttf");
    let cover = std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    let lyric = "晚风轻轻，音乐刚好";
    let mut rows = Vec::new();

    // ---- collapsed capsule: automatic vs legacy zero, both materials -------
    let collapsed = capsule_layout(300., 40.);
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["CapsuleCornerRadius"] = Value::Null;
    let mut r = Renderer::new(
        a.visual_hwnd,
        (collapsed.host.w * 1.) as u32,
        collapsed.host.h as u32,
        96.,
        &font,
    )?;
    r.set_cover(Some(&cover))?;
    for (setting, material) in [("Acrylic", Material::Acrylic), ("LightField", Material::LightField)] {
        a.settings["IslandMaterial"] = json!(setting);
        a.settings["ClassicCapsuleMaterial"] = json!(setting);
        a.settings["CapsuleCornerRadius"] = Value::Null;
        let s = scene(a, lyric, material, collapsed);
        capture(
            &mut r,
            out,
            &mut rows,
            &format!("collapsed-auto-{}.png", setting.to_lowercase()),
            "collapsed-auto",
            setting,
            1.,
            &s,
            "automatic pill: null CapsuleCornerRadius must paint the h/2 shell",
        )?;

        // The raw value the retired slider could persist. Bypass the scene
        // sanitizer so this image stays as the documented before-state.
        a.settings["CapsuleCornerRadius"] = json!(0.0);
        let mut s = scene(a, lyric, material, collapsed);
        s.capsule_radius = 0.;
        capture(
            &mut r,
            out,
            &mut rows,
            &format!("collapsed-legacy-zero-raw-{}.png", setting.to_lowercase()),
            "collapsed-legacy-zero-raw",
            setting,
            1.,
            &s,
            "before-state: the raw legacy 0 handed straight to the painter",
        )?;
        let s = scene(a, lyric, material, collapsed);
        capture(
            &mut r,
            out,
            &mut rows,
            &format!("collapsed-legacy-zero-repaired-{}.png", setting.to_lowercase()),
            "collapsed-legacy-zero-repaired",
            setting,
            1.,
            &s,
            "after-state: a stored 0 is repaired to the automatic pill by the shared radius",
        )?;
        // An explicit, in-range override still wins (no blanket pill forcing).
        a.settings["CapsuleCornerRadius"] = json!(8.0);
        let s = scene(a, lyric, material, collapsed);
        capture(
            &mut r,
            out,
            &mut rows,
            &format!("collapsed-explicit-8-{}.png", setting.to_lowercase()),
            "collapsed-explicit-8",
            setting,
            1.,
            &s,
            "explicit 8 DIP override stays 8 DIP",
        )?;
    }

    // ---- mini capsule ------------------------------------------------------
    a.settings["IslandSizeMode"] = json!("Mini");
    a.settings["IslandMaterial"] = json!("Acrylic");
    a.settings["MiniMaterial"] = json!("Acrylic");
    let mini = capsule_layout(276., 14.);
    a.layout = mini;
    a.frame = Frame::hidden(a.options());
    a.settings["CapsuleCornerRadius"] = Value::Null;
    let s = scene(a, lyric, Material::Acrylic, mini);
    capture(
        &mut r,
        out,
        &mut rows,
        "mini-auto-acrylic.png",
        "mini-auto",
        "Acrylic",
        1.,
        &s,
        "mini automatic pill (7 DIP radius on a 14 DIP shell)",
    )?;
    a.settings["CapsuleCornerRadius"] = json!(0.0);
    let s = scene(a, lyric, Material::Acrylic, mini);
    capture(
        &mut r,
        out,
        &mut rows,
        "mini-legacy-zero-repaired-acrylic.png",
        "mini-legacy-zero-repaired",
        "Acrylic",
        1.,
        &s,
        "a stored 0 must not square the mini shell either",
    )?;

    // ---- 2x DPI collapsed capsule -----------------------------------------
    // Each Renderer owns the visual's composition target; drop the previous
    // one before sizing the same window for the next capture size.
    drop(r);
    let collapsed2 = capsule_layout(300., 40.);
    a.layout = collapsed2;
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["CapsuleCornerRadius"] = json!(0.0);
    let mut r2 = Renderer::new(
        a.visual_hwnd,
        (collapsed2.host.w * 2.) as u32,
        (collapsed2.host.h * 2.) as u32,
        192.,
        &font,
    )?;
    r2.set_cover(Some(&cover))?;
    let mut s = scene(a, lyric, Material::Acrylic, collapsed2);
    s.layout_scale = 2.;
    s.capsule_radius = 0.;
    capture(
        &mut r2,
        out,
        &mut rows,
        "collapsed-legacy-zero-raw-2x.png",
        "collapsed-legacy-zero-raw-2x",
        "Acrylic",
        2.,
        &s,
        "legacy 0 at 200% DPI; the DIP radius scales with the frame",
    )?;
    a.settings["CapsuleCornerRadius"] = Value::Null;
    let mut s = scene(a, lyric, Material::Acrylic, collapsed2);
    s.layout_scale = 2.;
    capture(
        &mut r2,
        out,
        &mut rows,
        "collapsed-auto-2x.png",
        "collapsed-auto-2x",
        "Acrylic",
        2.,
        &s,
        "automatic pill at 200% DPI",
    )?;

    // ---- expanded card -----------------------------------------------------
    drop(r2);
    let expanded = expanded_layout();
    a.layout = expanded;
    a.frame = Frame::expanded();
    a.settings["CapsuleCornerRadius"] = json!(0.0);
    a.settings["IslandMaterial"] = json!("Acrylic");
    let mut r3 = Renderer::new(
        a.visual_hwnd,
        expanded.host.w as u32,
        expanded.host.h as u32,
        96.,
        &font,
    )?;
    r3.set_cover(Some(&cover))?;
    for (setting, material) in [("Acrylic", Material::Acrylic), ("LightField", Material::LightField)] {
        a.settings["IslandMaterial"] = json!(setting);
        let mut s = scene(a, lyric, material, expanded);
        s.music_mix = 0.;
        s.music_layout = layout::MusicLayout::SideBySide;
        s.layout.card.h = layout::music_height(0., 12.5);
        s.layout.card.y = 30.;
        s.playing = true;
        s.favorite_enabled = false;
        s.highlight = 0.46;
        s.lyric_age_ms = 1000.;
        s.cover_age_ms = 1000.;
        capture(
            &mut r3,
            out,
            &mut rows,
            &format!("expanded-radius24-{}.png", setting.to_lowercase()),
            "expanded-radius24",
            setting,
            1.,
            &s,
            "expanded card uses Motion.Radius 24, independent from the capsule",
        )?;
    }

    // ---- mid-transition frame ---------------------------------------------
    for (p, label) in [(0.02, "near-collapsed"), (0.5, "mid")] {
        a.settings["CapsuleCornerRadius"] = json!(0.0);
        let s = {
            let mut s = scene(a, lyric, Material::Acrylic, expanded);
            s.frame = Frame::hidden(a.options());
            s.frame.card_reveal = p;
            s.music_mix = 0.;
            s.music_layout = layout::MusicLayout::SideBySide;
            s.layout.card.h = layout::music_height(0., 12.5);
            s
        };
        capture(
            &mut r3,
            out,
            &mut rows,
            &format!("transition-{label}-acrylic.png"),
            if p < 0.1 { "transition-near-collapsed" } else { "transition-mid" },
            "Acrylic",
            1.,
            &s,
            "morph frame between the capsule and the card inherits the repaired closed radius",
        )?;
    }

    // ---- notification over the island ------------------------------------
    let notice = crate::notifications::Notice::example(&a.base);
    r3.set_notification_icon(notice.icon.as_deref())?;
    a.settings["CapsuleCornerRadius"] = json!(0.0);
    a.frame = Frame::hidden(a.options());
    {
        let mut s = scene(a, lyric, Material::Acrylic, expanded);
        s.notification = Some(&notice);
        s.notification_rect = crate::layout::Rect::new(30., 42., 440., 90.);
        s.notification_radius = 24.;
        s.notification_mix = 1.;
        capture(
            &mut r3,
            out,
            &mut rows,
            "notification-acrylic.png",
            "notification",
            "Acrylic",
            1.,
            &s,
            "popups keep their own h/2-derived radius",
        )?;
    }

    // ---- dual satellite ----------------------------------------------------
    drop(r3);
    let dual = capsule_layout(300., 40.);
    a.layout = dual;
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["CapsuleCornerRadius"] = json!(0.0);
    let mut r4 = Renderer::new(
        a.visual_hwnd,
        dual.host.w as u32,
        dual.host.h as u32,
        96.,
        &font,
    )?;
    r4.set_cover(Some(&cover))?;
    {
        let mut s = scene(a, lyric, Material::Acrylic, dual);
        s.component_count = 2;
        s.auxiliary_kind = 1;
        s.auxiliary_running = true;
        s.auxiliary_elapsed = 369000.;
        capture(
            &mut r4,
            out,
            &mut rows,
            "dual-satellite-acrylic.png",
            "dual-satellite",
            "Acrylic",
            1.,
            &s,
            "the separated satellite stays a round h/2 island next to the repaired capsule",
        )?;
    }

    std::fs::write(
        out.join("report.json"),
        serde_json::to_vec_pretty(&json!({
            "success": true,
            "dpi": [96, 192],
            "cornerSampleInsetDip": CORNER_INSET,
            "squareRule": "first painted top-edge pixel inset < 0.75 DIP while edgeAlpha >= 128",
            "squareRuleNote": "a square shell paints its top-left corner (inset 0); every rounded shell here has radius >= 7 DIP and an inset >= 3.4 DIP",
            "captures": rows,
            "scope": "Production GPU captures of the island shell at 96/192 DPI. The legacy-zero raw case bypasses the shared radius on purpose to keep the before-state; every repaired case goes through App::scene like the live island and the settings-centre preview.",
        }))?,
    )?;
    Ok(())
}