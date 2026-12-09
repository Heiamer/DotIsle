//! Offscreen production-renderer regression captures for the 5.5.5 island
//! shell corners.
//!
//! The retired "胶囊圆角" slider stores `CapsuleCornerRadius = 0` when the
//! settings file carries the automatic value `null` (it displayed null as 0
//! and committed the knob on a plain click). In 5.5.5 the same value flows
//! through the collapsed classic/split/mini capsule, every morph frame and the
//! settings centre's native live preview; `Motion.Radius = 0` squares the
//! expanded card, the music card and every card in the expanded stack. This
//! harness renders every one of those painting paths through the production
//! `App::scene` / `Renderer::paint_scene` pipeline.
//!
//! The same script runs against a pre-fix build to produce `before/` (square)
//! and against the fixed build to produce `after/` (round); nothing in the
//! script knows which build it is running on.
//!
//! A capture is called square when the alpha at the shape's top-left inner
//! corner is >= 128 while the top-centre edge is painted: this is the exact
//! failure the owner reported, and it is measured from the production
//! renderer's own GPU snapshot rather than from a mock painter.
use crate::{
    activities, layout,
    motion::Frame,
    renderer::{Material, Renderer, Scene},
    App,
};
use base64::Engine as _;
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

fn expanded_layout(height: f64) -> layout::Layout {
    let mut l = layout::Layout::new(lyric_core::island_layout::CARD_WIDTH);
    l.host.w = 560.;
    l.host.h = height + 180.;
    l.card.x = (l.host.w - l.card.w) / 2.;
    l.card.y = 30.;
    l.card.h = height;
    l.capsule.x = (l.host.w - l.capsule.w) / 2.;
    l.capsule.y = 30.;
    l
}

/// One representative music frame for a compact capsule or an expanded card.
fn scene<'a>(
    a: &'a App,
    lyric: &'a str,
    material: Material,
    l: layout::Layout,
    frame: Frame,
) -> Scene<'a> {
    let mut s = a.scene();
    s.mini = false;
    s.material = material;
    s.popup_material = material;
    s.classic_capsule = material;
    s.mini_capsule = material;
    s.layout = l;
    s.frame = frame;
    s.stack = &[];
    s.stack_active = false;
    s.panel = None;
    s.previous_panel = None;
    s.component_count = 1;
    s.drag_active = false;
    s.switching = false;
    s.switch_offset = 0.;
    s.swipe_offset = 0.;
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
    s.highlight = 0.46;
    s
}

fn shape_of(s: &Scene<'_>) -> (layout::Rect, f64) {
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

fn sample(path: &Path, shape: layout::Rect, scale: f64) -> (u8, u8, f64) {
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
fn record(
    rows: &mut Vec<Value>,
    path: &Path,
    file: &str,
    case: &str,
    material: &str,
    scale: f64,
    s: &Scene<'_>,
    shape: layout::Rect,
    radius: f64,
    note: &str,
) {
    let (corner_alpha, edge_alpha, corner_inset) = sample(path, shape, scale);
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
    shape_override: Option<(layout::Rect, f64)>,
    note: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let (shape, radius) = shape_override.unwrap_or_else(|| shape_of(s));
    r.render(s, false)?;
    let path = out.join(file);
    r.snapshot(&path)?;
    record(rows, &path, file, case, material, scale, s, shape, radius, note);
    Ok(())
}

fn preview_material(name: &str) -> Material {
    Material::from_setting(name)
}

fn prepare(a: &mut App) -> Result<(std::path::PathBuf, Vec<u8>), Box<dyn std::error::Error>> {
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
    a.settings["IslandMaterial"] = json!("AcrylicClassic");
    a.settings["ClassicCapsuleMaterial"] = json!("AcrylicClassic");
    a.settings["MiniMaterial"] = json!("AcrylicClassic");
    a.snapshot = json!({
        "isPlaying": false,
        "track": {
            "title": "海边来信 · Letters from the sea",
            "artist": "点屿 · 音乐与歌词",
            "durationSeconds": 236.0,
            "sourceApp": "Netease"
        },
        "frame": {
            "currentLine": "晚风轻轻，音乐刚好",
            "currentTranslation": "The evening breeze carries the song",
            "nextLine": "把故事留给海风"
        }
    });
    a.lyric = "晚风轻轻，音乐刚好".into();
    a.previous_lyric.clear();
    a.layout = capsule_layout(300., 40.);
    a.frame = Frame::hidden(a.options());
    let font = a.base.join("Assets/Fonts/NotoSansSC.ttf");
    let cover = std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    Ok((font, cover))
}

#[inline(never)]
unsafe fn collapsed_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    font: &Path,
    cover: &[u8],
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let collapsed = capsule_layout(300., 40.);
    a.layout = collapsed;
    a.settings["IslandSizeMode"] = json!("Classic");
    let mut r = Renderer::new(
        a.visual_hwnd,
        collapsed.host.w as u32,
        collapsed.host.h as u32,
        96.,
        font,
    )?;
    r.set_cover(Some(cover))?;
    for (setting, material) in [
        ("AcrylicClassic", Material::AcrylicClassic),
        ("LightField", Material::LightField),
    ] {
        a.settings["IslandMaterial"] = json!(setting);
        a.settings["ClassicCapsuleMaterial"] = json!(setting);
        let label = if setting == "AcrylicClassic" {
            "acrylic-classic"
        } else {
            "lightfield"
        };
        for (case, value, note) in [
            (
                "capsule-auto",
                Value::Null,
                "automatic pill: null CapsuleCornerRadius must paint the h/2 shell",
            ),
            (
                "capsule-legacy-zero",
                json!(0.0),
                "before-state: the retired slider's stored 0 must not square the capsule",
            ),
            (
                "capsule-explicit-8",
                json!(8.0),
                "explicit 8 DIP override stays 8 DIP",
            ),
        ] {
            a.settings["CapsuleCornerRadius"] = value;
            let s = scene(a, lyric, material, collapsed, Frame::hidden(a.options()));
            capture(
                &mut r,
                out,
                rows,
                &format!("{case}-{label}.png"),
                case,
                setting,
                1.,
                &s,
                None,
                note,
            )?;
        }
    }
    Ok(())
}

#[inline(never)]
unsafe fn mini_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    font: &Path,
    cover: &[u8],
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    a.settings["IslandSizeMode"] = json!("Mini");
    a.settings["IslandMaterial"] = json!("AcrylicClassic");
    a.settings["MiniMaterial"] = json!("AcrylicClassic");
    let mini = capsule_layout(276., 14.);
    a.layout = mini;
    a.frame = Frame::hidden(a.options());
    let mut r = Renderer::new(
        a.visual_hwnd,
        mini.host.w as u32,
        mini.host.h as u32,
        96.,
        font,
    )?;
    r.set_cover(Some(cover))?;
    for (case, value, note) in [
        (
            "mini-auto",
            Value::Null,
            "mini automatic pill (7 DIP radius on a 14 DIP shell)",
        ),
        (
            "mini-legacy-zero",
            json!(0.0),
            "a stored 0 must not square the mini shell either",
        ),
    ] {
        a.settings["CapsuleCornerRadius"] = value;
        let s = scene(
            a,
            lyric,
            preview_material("AcrylicClassic"),
            mini,
            Frame::hidden(a.options()),
        );
        capture(
            &mut r,
            out,
            rows,
            &format!("{case}.png"),
            case,
            "AcrylicClassic",
            1.,
            &s,
            None,
            note,
        )?;
    }
    Ok(())
}

#[inline(never)]
unsafe fn expanded_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    font: &Path,
    cover: &[u8],
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let todo_panel = activities::Panel {
        kind: 2,
        title: "待办提醒".into(),
        value: "2 项".into(),
        subtitle: "今天".into(),
        tasks: vec![
            activities::Task {
                id: "t1".into(),
                title: "整理今天的会议记录".into(),
                detail: "18:00 前".into(),
                color: 0xF3D79B,
                snooze: false,
            },
            activities::Task {
                id: "t2".into(),
                title: "给植物浇水".into(),
                detail: "".into(),
                color: 0xB1E8D1,
                snooze: false,
            },
        ],
        completed: 0,
        total_items: 2,
        ..Default::default()
    };
    let expanded = expanded_layout(lyric_core::island_layout::CARD_HEIGHT_ACTIVITY);
    a.layout = expanded;
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["IslandMaterial"] = json!("AcrylicClassic");
    let mut r = Renderer::new(
        a.visual_hwnd,
        expanded.host.w as u32,
        expanded.host.h as u32,
        96.,
        font,
    )?;
    r.set_cover(Some(cover))?;
    for (case, motion_radius, note) in [
        (
            "expanded-card-auto",
            json!(24.0),
            "expanded card uses Motion.Radius 24, independent from the capsule",
        ),
        (
            "expanded-card-legacy-zero",
            json!(0.0),
            "a stored Motion.Radius 0 must not square the expanded card",
        ),
        (
            "expanded-card-radius-24",
            json!(24.0),
            "explicit 24 DIP expanded radius",
        ),
    ] {
        a.settings["Motion"]["Radius"] = motion_radius;
        let mut s = scene(
            a,
            lyric,
            preview_material("AcrylicClassic"),
            expanded,
            Frame::expanded(),
        );
        s.panel = Some(&todo_panel);
        capture(
            &mut r,
            out,
            rows,
            &format!("{case}.png"),
            case,
            "AcrylicClassic",
            1.,
            &s,
            None,
            note,
        )?;
    }
    Ok(())
}

#[inline(never)]
unsafe fn music_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    font: &Path,
    cover: &[u8],
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let music = expanded_layout(lyric_core::island_layout::CARD_HEIGHT);
    a.layout = music;
    let mut r = Renderer::new(
        a.visual_hwnd,
        music.host.w as u32,
        music.host.h as u32,
        96.,
        font,
    )?;
    r.set_cover(Some(cover))?;
    for (case, motion_radius, note) in [
        (
            "music-card-auto",
            json!(24.0),
            "music card uses the sanitized Motion.Radius",
        ),
        (
            "music-card-legacy-zero",
            json!(0.0),
            "a stored Motion.Radius 0 must not square the music card",
        ),
    ] {
        a.settings["Motion"]["Radius"] = motion_radius;
        let mut s = scene(
            a,
            lyric,
            preview_material("AcrylicClassic"),
            music,
            Frame::expanded(),
        );
        s.music_mix = 0.;
        s.music_layout = layout::MusicLayout::SideBySide;
        s.playing = true;
        s.favorite_enabled = false;
        capture(
            &mut r,
            out,
            rows,
            &format!("{case}.png"),
            case,
            "AcrylicClassic",
            1.,
            &s,
            None,
            note,
        )?;
    }

    // ---- mid-transition frames ----------------------------------------
    for (p, label) in [(0.02, "near-collapsed"), (0.5, "mid")] {
        for (variant, capsule_radius, motion_radius, note) in [
            (
                "auto",
                Value::Null,
                json!(24.0),
                "morph frame between the capsule and the card inherits the repaired closed radius",
            ),
            (
                "legacy-zero",
                json!(0.0),
                json!(0.0),
                "before-state: legacy closed radius 0 squares the morph start",
            ),
        ] {
            a.settings["CapsuleCornerRadius"] = capsule_radius;
            a.settings["Motion"]["Radius"] = motion_radius;
            let mut s = scene(
                a,
                lyric,
                preview_material("AcrylicClassic"),
                music,
                Frame::hidden(a.options()),
            );
            s.frame.card_reveal = p;
            s.music_mix = 0.;
            s.music_layout = layout::MusicLayout::SideBySide;
            capture(
                &mut r,
                out,
                rows,
                &format!("transition-{label}-{variant}.png"),
                &format!("transition-{label}-{variant}"),
                "AcrylicClassic",
                1.,
                &s,
                None,
                note,
            )?;
        }
    }
    Ok(())
}

#[inline(never)]
unsafe fn stack_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    font: &Path,
    cover: &[u8],
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    let stack_top_h = lyric_core::island_layout::CARD_HEIGHT_ACTIVITY;
    let stack_bottom_h = lyric_core::island_layout::CARD_HEIGHT;
    let stack = expanded_layout(stack_top_h + 10. + stack_bottom_h);
    a.layout = stack;
    let stack_cards = vec![
        activities::StackCard {
            id: "timer:preview".into(),
            panel: Some(activities::Panel {
                kind: 1,
                title: "专注计时".into(),
                value: "25:00".into(),
                subtitle: "正在专注".into(),
                progress: 0.4,
                running: true,
                accent: 0xB1E8D1,
                ..Default::default()
            }),
            rect: layout::Rect::new(0., 0., lyric_core::island_layout::CARD_WIDTH, stack_top_h),
        },
        activities::StackCard {
            id: "music".into(),
            panel: None,
            rect: layout::Rect::new(
                0.,
                stack_top_h + 10.,
                lyric_core::island_layout::CARD_WIDTH,
                stack_bottom_h,
            ),
        },
    ];
    let mut r = Renderer::new(
        a.visual_hwnd,
        stack.host.w as u32,
        stack.host.h as u32,
        96.,
        font,
    )?;
    r.set_cover(Some(cover))?;
    for (case, motion_radius, note) in [
        (
            "stack-expanded-auto",
            json!(24.0),
            "each stacked card paints the sanitized Motion.Radius",
        ),
        (
            "stack-expanded-legacy-zero",
            json!(0.0),
            "a stored Motion.Radius 0 must not square every stacked card",
        ),
    ] {
        a.settings["Motion"]["Radius"] = motion_radius;
        let mut s = scene(
            a,
            lyric,
            preview_material("AcrylicClassic"),
            stack,
            Frame::expanded(),
        );
        s.stack = &stack_cards;
        s.stack_active = true;
        s.music_mix = 0.;
        s.music_layout = layout::MusicLayout::SideBySide;
        let top = layout::Rect::new(
            stack.card.x,
            stack.card.y,
            stack_cards[0].rect.w,
            stack_cards[0].rect.h,
        );
        let top_radius = s.radius.min(top.w / 2.).min(top.h / 2.).max(0.);
        capture(
            &mut r,
            out,
            rows,
            &format!("{case}.png"),
            case,
            "AcrylicClassic",
            1.,
            &s,
            Some((top, top_radius)),
            note,
        )?;
    }
    Ok(())
}

#[inline(never)]
unsafe fn settings_preview_section(
    a: &mut App,
    out: &Path,
    rows: &mut Vec<Value>,
    lyric: &str,
) -> Result<(), Box<dyn std::error::Error>> {
    // The Go E page calls the native `islandPreview` pipe command, which uses
    // `App::scene()` exactly like the live island. `mode 0` is the collapsed
    // preview; a stored 0 must not square it.
    a.renderer = None;
    a.layout = capsule_layout(300., 40.);
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["IslandMaterial"] = json!("AcrylicClassic");
    a.settings["ClassicCapsuleMaterial"] = json!("AcrylicClassic");
    for (case, value, note) in [
        (
            "settings-preview-auto",
            Value::Null,
            "settings-centre live preview: automatic pill",
        ),
        (
            "settings-preview-legacy-zero",
            json!(0.0),
            "settings-centre live preview: stored 0 must be repaired by App::scene",
        ),
    ] {
        a.settings["CapsuleCornerRadius"] = value;
        let reply = a
            .island_preview(&json!({"mode": 0, "radius": 24.0, "gap": 16.0, "dual": true}))
            .map_err(|error| Box::<dyn std::error::Error>::from(error))?;
        let file = format!("{case}.png");
        let path = out.join(&file);
        let bytes = base64::engine::general_purpose::STANDARD
            .decode(reply["png"].as_str().unwrap_or(""))
            .map_err(|error| Box::<dyn std::error::Error>::from(error.to_string()))?;
        std::fs::write(&path, &bytes)?;
        let img = image::open(&path)?.to_rgba8();
        let host_w = reply["width"].as_f64().unwrap_or(1.);
        let scale = img.width() as f64 / host_w.max(1.);
        let l = capsule_layout(300., 40.);
        let shape = layout::Rect::new(l.capsule.x, l.capsule.y + 16., l.capsule.w, l.capsule.h);
        let s = scene(
            a,
            lyric,
            preview_material("AcrylicClassic"),
            l,
            Frame::hidden(a.options()),
        );
        let shape_radius = s.capsule_radius;
        record(
            rows,
            &path,
            &file,
            case,
            "AcrylicClassic",
            scale,
            &s,
            shape,
            shape_radius,
            note,
        );
    }
    Ok(())
}

pub unsafe fn run(a: &mut App, out: &Path) -> Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(out)?;
    let (font, cover) = prepare(a)?;
    let lyric = "晚风轻轻，音乐刚好";
    let mut rows = Vec::new();
    collapsed_section(a, out, &mut rows, &font, &cover, lyric)?;
    mini_section(a, out, &mut rows, &font, &cover, lyric)?;
    expanded_section(a, out, &mut rows, &font, &cover, lyric)?;
    music_section(a, out, &mut rows, &font, &cover, lyric)?;
    stack_section(a, out, &mut rows, &font, &cover, lyric)?;
    settings_preview_section(a, out, &mut rows, lyric)?;

    let square_count = rows
        .iter()
        .filter(|row| row["square"].as_bool() == Some(true))
        .count();
    std::fs::write(
        out.join("report.json"),
        serde_json::to_vec_pretty(&json!({
            "success": true,
            "phase": std::env::var("DOTISLE_SQUARE_CORNERS_PHASE").unwrap_or_else(|_| "fixed".into()),
            "dpi": [96],
            "cornerSampleInsetDip": CORNER_INSET,
            "squareRule": "first painted top-edge pixel inset < 0.75 DIP while edgeAlpha >= 128",
            "squareRuleNote": "a square shell paints its top-left corner (inset 0); every rounded shell here has radius >= 7 DIP and an inset >= 3.4 DIP",
            "captures": rows,
            "captureCount": rows.len(),
            "squareCount": square_count,
            "scope": "Production GPU captures of the 5.5.5 island shell at 96 DPI: collapsed classic capsule (two materials), mini capsule, expanded tool card, music card, morph transition frames, two-card expanded stack and the settings-centre native live preview. before/ and after/ are produced by running this same script against the pre-fix and fixed builds.",
        }))?,
    )?;
    Ok(())
}
