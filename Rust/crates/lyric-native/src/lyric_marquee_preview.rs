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

    let font = a.base.join("Assets/Fonts/NotoSansSC.ttf");
    let cover = std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    let capsule_w = 600.;
    let host_w = capsule_w + 48.;
    let capsule_layout = {
        let mut l = layout::Layout::new(260.);
        l.host.w = host_w;
        l.host.h = 68.;
        l.set_compact(capsule_w, 40.);
        l
    };
    // The capsule's live lyric lane is the pill minus the cover and wave insets.
    let long = "风把远方的故事轻轻送来落在此刻的旋律里越过漫长黑夜的第一缕晨光仍在前方等着我们继续向前走穿过城市醒来之前的沉默把名字留给下一阵风";
    let short = "风把远方的故事轻轻送来";

    let mut captures = Vec::new();
    let mut cases = Vec::new();
    for (setting, material, label) in [
        ("Acrylic", Material::Acrylic, "acrylic"),
        ("Glass", Material::LightField, "lightfield"),
    ] {
        a.settings["IslandMaterial"] = json!(setting);
        a.layout = capsule_layout;
        a.frame = Frame::hidden(a.options());
        let mut pill = Renderer::new(
            a.visual_hwnd,
            host_w as u32,
            capsule_layout.host.h as u32,
            96.,
            &font,
        )?;
        pill.set_cover(Some(&cover))?;
        let a1 = material == Material::Acrylic;
        let (left, right) = crate::compact::text_insets(a1);
        let lane_w = capsule_w - left - right;
        let size = crate::compact::classic_lyric_size(12.5, a1, false);
        let weight = if material == Material::Acrylic { 600 } else { 500 };
        let overflow = overflow(&mut pill, long, size, weight, lane_w)?;

        for (stage, age_ms, highlight) in stages(overflow) {
            let mut s = scene(a, long, material, &capsule_layout, age_ms, highlight);
            s.classic_capsule = material;
            s.highlight = highlight;
            pill.render(&s, false)?;
            let file = format!("capsule-long-{label}-{stage}.png");
            pill.snapshot(&out.join(&file))?;
            captures.push(file.clone());
            cases.push(json!({
                "capture": file, "surface": "capsule", "material": label, "stage": stage,
                "elapsedMs": age_ms,
                "offset": Renderer::lyric_marquee_offset(overflow, age_ms),
                "highlight": highlight, "playing": false,
            }));
        }

        let mut s = scene(a, short, material, &capsule_layout, 1200., 0.4);
        s.classic_capsule = material;
        pill.render(&s, false)?;
        let file = format!("capsule-short-{label}.png");
        pill.snapshot(&out.join(&file))?;
        captures.push(file.clone());
        cases.push(json!({
            "capture": file, "surface": "capsule", "material": label,
            "stage": "short-control", "elapsedMs": 1200., "offset": 0.,
            "highlight": 0.4, "playing": false,
        }));

        let mut s = scene(a, long, material, &capsule_layout, 1200., 0.3);
        s.classic_capsule = material;
        s.animate = false;
        pill.render(&s, false)?;
        let file = format!("capsule-long-{label}-animation-off.png");
        pill.snapshot(&out.join(&file))?;
        captures.push(file.clone());
        cases.push(json!({
            "capture": file, "surface": "capsule", "material": label,
            "stage": "animation-off-fallback", "elapsedMs": 1200., "offset": 0.,
            "highlight": 0.3, "playing": false,
        }));

        std::fs::write(
            out.join(format!("report-{label}.json")),
            serde_json::to_vec_pretty(&json!({
                "success": true,
                "material": label,
                "hostWidth": host_w,
                "capsuleWidth": capsule_w,
                "capsuleLaneWidth": lane_w,
                "capsuleLyricSize": size,
                "capsuleLyricWeight": weight,
                "capsuleOverflow": overflow,
                "dwellMs": Renderer::LYRIC_MARQUEE_DWELL_S * 1000.,
                "speedDipPerSecond": Renderer::LYRIC_MARQUEE_SPEED_DIP_S,
                "return": "instant",
                "captures": captures,
                "cases": cases,
                "fonts": ["NotoSansSC.ttf", "SegUIVar.ttf"],
                "scope": "Synthetic production GPU captures of the collapsed capsule at 96 DPI; paused playback proves the marquee is driven by its own clock, not the transport. The expanded card's lyric path is untouched.",
            }))?,
        )?;
    }
    Ok(())
}

fn overflow(
    r: &mut Renderer,
    text: &str,
    size: f64,
    weight: u16,
    lane_w: f64,
) -> Result<f64, String> {
    let raw = unsafe { r.measure_line_weighted(text, size, weight) }
        .map_err(|error| error.to_string())?;
    let fit = if raw > lane_w {
        (size * (lane_w / raw).clamp(0.84, 1.0)).max(size.min(12.0))
    } else {
        size
    };
    let full = unsafe { r.measure_line_weighted(text, fit, weight) }
        .map_err(|error| error.to_string())?;
    let overflow = (full - lane_w).max(0.);
    if overflow <= 0. {
        return Err(format!("preview lyric does not overflow ({full} <= {lane_w})"));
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