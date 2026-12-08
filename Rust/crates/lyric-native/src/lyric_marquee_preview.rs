//! Offline production-renderer captures for the collapsed capsule's lyric marquee.
//!
//! Issue #20 is about the live lyric row inside the collapsed dynamic-island
//! capsule. The same overflowing line is rendered at the start dwell,
//! mid-scroll and end dwell, plus a short line that must stay still and the
//! animation-off ellipsis fallback. Paused playback is used on purpose: the
//! capsule marquee must not depend on the transport clock.
use crate::{
    layout,
    motion::Frame,
    renderer::{Material, Renderer},
    App,
};
use serde_json::json;
use std::path::Path;

pub unsafe fn run(a: &mut App, out: &Path) -> Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(out)?;
    a.renderer = None;
    a.opacity = 1.;
    a.settings["Animation"] = json!(true);
    a.settings["WordHighlight"] = json!(true);
    a.settings["FontSize"] = json!(12.5);
    a.settings["AutoCompactWidth"] = json!(true);
    a.settings["AutoCompactMaxWidth"] = json!(420.);

    let font = a.base.join("Assets/Fonts/NotoSansSC.ttf");
    let cover = std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    let auto_max = a.settings["AutoCompactMaxWidth"]
        .as_f64()
        .unwrap_or(420.)
        .clamp(140., 480.);
    let long = "风把远方的故事轻轻送来落在此刻的旋律里越过漫长黑夜的第一缕晨光仍在前方等着我们继续向前走穿过城市醒来之前的沉默把名字留给下一阵风";
    let short = "晚风轻轻";

    for (setting, material, label) in [
        ("SmokedCrystal", Material::SmokedCrystal, "smoked-crystal"),
        ("LightField", Material::LightField, "lightfield"),
        ("AcrylicClassic", Material::AcrylicClassic, "acrylic-classic"),
    ] {
        let mut captures = Vec::new();
        let mut cases = Vec::new();
        a.settings["IslandMaterial"] = json!(setting);
        a.settings["ClassicCapsuleMaterial"] = json!(setting);
        a.settings["MiniMaterial"] = json!(setting);
        a.frame = Frame::hidden(a.options());
        let a1 = material != Material::LightField;
        let (left, right) = crate::compact::text_insets(a1);
        let size = crate::compact::classic_lyric_size(12.5, a1, false);
        // The 5.5.5 capsule lyric path paints at weight 600 for both materials.
        let weight = 600;
        // One production renderer at a time: the HWND must not carry two
        // DirectComposition swapchains. The long line always reaches the auto
        // width limit, so this surface is already the long capsule's host.
        let mut pill = Renderer::new(
            a.visual_hwnd,
            (auto_max + 48.) as u32,
            68,
            96.,
            &font,
        )?;
        pill.set_cover(Some(cover.as_slice()))?;
        let long_raw = measure_line(&mut pill, long, size, weight)?;
        let short_raw = measure_line(&mut pill, short, size, weight)?;
        // Mirror the owner's AutoCompactWidth rule: text + both insets + 4 DIP,
        // clamped to the user's maximum. A short line therefore gets a short pill.
        let long_w = (long_raw + left + right + 4.).clamp(140., auto_max);
        let short_w = (short_raw + left + right + 4.).clamp(140., auto_max);
        let lane_w = long_w - left - right;
        let short_lane_w = short_w - left - right;
        let overflow = overflow(long_raw, lane_w)?;
        let long_layout = capsule_layout(long_w);
        let short_layout = capsule_layout(short_w);

        for (stage, age_ms, highlight) in stages(overflow) {
            let mut s = scene(a, long, material, &long_layout, age_ms, highlight);
            s.classic_capsule = material;
            s.highlight = highlight;
            pill.render(&s, false)?;
            let file = format!("capsule-long-{label}-{stage}.png");
            pill.snapshot(&out.join(&file))?;
            captures.push(file.clone());
            cases.push(json!({
                "capture": file, "surface": "capsule", "material": label, "stage": stage,
                "capsuleWidth": long_w,
                "elapsedMs": age_ms,
                "offset": Renderer::lyric_marquee_offset(overflow, age_ms),
                "highlight": highlight, "playing": false,
            }));
        }

        let mut s = scene(a, long, material, &long_layout, 1200., 0.3);
        s.classic_capsule = material;
        s.animate = false;
        pill.render(&s, false)?;
        let file = format!("capsule-long-{label}-animation-off.png");
        pill.snapshot(&out.join(&file))?;
        captures.push(file.clone());
        cases.push(json!({
            "capture": file, "surface": "capsule", "material": label,
            "stage": "animation-off-fallback", "capsuleWidth": long_w,
            "elapsedMs": 1200., "offset": 0.,
            "highlight": 0.3, "playing": false,
        }));
        drop(pill);

        // The short control uses the same auto compact width the owner would pick.
        let mut short_pill = Renderer::new(
            a.visual_hwnd,
            (short_w + 48.) as u32,
            short_layout.host.h as u32,
            96.,
            &font,
        )?;
        short_pill.set_cover(Some(cover.as_slice()))?;
        // 3.6 s is mid-scroll for the long line: a fitting line still sits at
        // the origin, so this control proves the short pill never moves.
        let mut s = scene(a, short, material, &short_layout, 3600., 0.4);
        s.classic_capsule = material;
        short_pill.render(&s, false)?;
        let file = format!("capsule-short-{label}.png");
        short_pill.snapshot(&out.join(&file))?;
        captures.push(file.clone());
        cases.push(json!({
            "capture": file, "surface": "capsule", "material": label,
            "stage": "short-control", "capsuleWidth": short_w,
            "elapsedMs": 3600., "offset": 0.,
            "highlight": 0.4, "playing": false,
        }));
        drop(short_pill);

        std::fs::write(
            out.join(format!("report-{label}.json")),
            serde_json::to_vec_pretty(&json!({
                "success": true,
                "material": label,
                "hostWidth": long_w + 48.,
                "capsuleWidth": long_w,
                "capsuleLaneWidth": lane_w,
                "shortCapsuleWidth": short_w,
                "shortCapsuleLaneWidth": short_lane_w,
                "autoCompactWidth": true,
                "autoCompactMaxWidth": auto_max,
                "capsuleLyricSize": size,
                "capsuleLyricWeight": weight,
                "capsuleOverflow": overflow,
                "dwellMs": Renderer::LYRIC_MARQUEE_DWELL_S * 1000.,
                "speedDipPerSecond": Renderer::LYRIC_MARQUEE_SPEED_DIP_S,
                "return": "instant",
                "captures": captures,
                "cases": cases,
                "fonts": ["NotoSansSC.ttf", "SegUIVar.ttf"],
                "scope": "Synthetic production GPU captures of the collapsed capsule at 96 DPI with the owner's AutoCompactWidth rule; the short control is a short pill, and paused playback proves the marquee is driven by its own clock, not the transport. The expanded card's lyric path is untouched.",
            }))?,
        )?;
    }
    Ok(())
}

fn capsule_layout(capsule_w: f64) -> layout::Layout {
    let mut l = layout::Layout::new(260.);
    l.host.w = capsule_w + 48.;
    l.host.h = 68.;
    l.set_compact(capsule_w, 40.);
    l
}

fn measure_line(
    r: &mut Renderer,
    text: &str,
    size: f64,
    weight: u16,
) -> Result<f64, String> {
    unsafe { r.measure_line_weighted(text, size, weight) }
        .map_err(|error| error.to_string())
}

fn overflow(full_w: f64, lane_w: f64) -> Result<f64, String> {
    let overflow = (full_w - lane_w).max(0.);
    if overflow <= 0. {
        return Err(format!("preview lyric does not overflow ({full_w} <= {lane_w})"));
    }
    Ok(overflow)
}

fn stages(overflow: f64) -> [(&'static str, f64, f64); 3] {
    let travel_ms = overflow / Renderer::LYRIC_MARQUEE_SPEED_DIP_S * 1000.;
    [
        ("start", 1200., 0.30),
        ("middle", 1200. + travel_ms / 2., 0.55),
        ("end", 1200. + travel_ms, 0.90),
    ]
}

fn scene<'a>(
    a: &'a App,
    lyric: &'a str,
    material: Material,
    layout: &layout::Layout,
    age_ms: f64,
    highlight: f64,
) -> crate::renderer::Scene<'a> {
    let mut s = a.scene();
    s.mini = false;
    s.material = material;
    s.popup_material = material;
    s.classic_capsule = material;
    s.layout = *layout;
    s.frame = Frame::hidden(a.options());
    s.component_count = 1;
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
    s.lyric_glow = true;
    s.cover_age_ms = 1000.;
    s.lyric_age_ms = age_ms;
    s.time_ms = age_ms;
    s.highlight = highlight;
    s
}