//! Settings snapshot and monitor selection for the island.
use lyric_backend::displays::{resolve, with_displays};
use serde_json::{json, Value};
use windows::Win32::{
    Foundation::POINT,
    Graphics::Gdi::{MonitorFromPoint, HMONITOR, MONITOR_DEFAULTTOPRIMARY},
};

pub fn list_json() -> Value {
    with_displays(|displays| {
        let items: Vec<_> = displays.iter().map(|d| {
            let name = d.device.rsplit_once("DISPLAY").map_or(d.device.as_str(), |(_, n)| n);
            let width = d.bounds.right - d.bounds.left;
            let height = d.bounds.bottom - d.bounds.top;
            let role = if d.primary { " · 主屏" } else { "" };
            json!({"id":d.id,"device":d.device,"label":format!("显示器 {name}{role} ({width}×{height})"),"primary":d.primary,"dpi":d.dpi})
        }).collect();
        json!(items)
    })
}

pub fn monitor_id(handle: HMONITOR) -> Option<String> {
    with_displays(|displays| {
        displays
            .iter()
            .find(|d| d.handle == handle)
            .map(|d| d.id.clone())
    })
}

pub fn resolve_monitor(preferred: &str) -> HMONITOR {
    with_displays(|displays| resolve(displays, preferred).map(|d| d.handle))
        .unwrap_or_else(|| unsafe { MonitorFromPoint(POINT::default(), MONITOR_DEFAULTTOPRIMARY) })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn enumerate_finds_primary_display_and_resolves_default() {
        let list = list_json();
        let primary = list
            .as_array()
            .unwrap()
            .iter()
            .find(|d| d["primary"] == true)
            .unwrap();
        let id = primary["id"].as_str().unwrap();
        let handle = resolve_monitor(id);
        assert!(!handle.is_invalid());
        assert_eq!(monitor_id(handle).as_deref(), Some(id));
        assert_eq!(resolve_monitor(""), handle);
        assert_eq!(resolve_monitor("disconnected display"), handle);
    }
    #[test]
    fn legacy_and_explicit_monitor_settings_roundtrip() {
        let path = std::env::temp_dir().join(format!(
            "dotisle-display-config-{}.json",
            std::process::id()
        ));
        lyric_backend::io::save_settings(&path, &json!({"Floating":true})).unwrap();
        let old = crate::config::load(&path);
        assert_eq!(old["Display"], "");
        let next = crate::config::validate_setting(
            json!({"key":"Display","value":" left-display ","settings":old}),
        )
        .unwrap();
        lyric_backend::io::save_settings(&path, &next).unwrap();
        let saved = crate::config::load(&path);
        assert_eq!(saved["Display"], "left-display");
        assert_eq!(saved["Floating"], true);
        std::fs::remove_file(path).unwrap();
    }
}
