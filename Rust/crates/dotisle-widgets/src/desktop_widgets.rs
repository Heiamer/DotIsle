use dotisle_module_storage as lyric_backend;
// Persisted desktop placements. The native process is the sole writer.
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::path::PathBuf;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum Kind {
    Clock,
    Calendar,
    Todos,
    Focus,
    Music,
    System,
    Note,
    Anniversary,
    Weather,
    Today,
    Battery,
    Storage,
    WorldClock,
    Launcher,
    FocusStats,
    Wireless,
    Schedule,
    ScreenTime,
    /// 本地图片 / 拍立得相框小组件。
    PhotoFrame,
    /// 临时文件拖放中转站小组件。
    Dropzone,
    /// 专业硬件监控（CPU / GPU / 内存 / 实时网速波形）。
    SystemPro,
    /// Apple 风格模拟表盘时钟。
    AnalogClock,
    /// Apple Watch 风格每日效率三环（专注 / 待办 / 活跃）。
    ActivityRings,
    /// macOS 控制中心风格快捷指令矩阵。
    QuickDock,
    /// 杂志编辑级留白日签语录。
    Quote,
    /// Apple iOS 风格应用文件夹（支持 4 宫格与 9 宫格无缝切换）。
    AppFolder,
    Plugin,
}
impl Kind {
    #[cfg(test)]
    pub const ALL: [Self; 26] = [
        Self::Clock,
        Self::Calendar,
        Self::Todos,
        Self::Focus,
        Self::Music,
        Self::System,
        Self::Note,
        Self::Anniversary,
        Self::Weather,
        Self::Today,
        Self::Battery,
        Self::Storage,
        Self::WorldClock,
        Self::Launcher,
        Self::FocusStats,
        Self::Wireless,
        Self::Schedule,
        Self::ScreenTime,
        Self::PhotoFrame,
        Self::Dropzone,
        Self::SystemPro,
        Self::AnalogClock,
        Self::ActivityRings,
        Self::QuickDock,
        Self::Quote,
        Self::AppFolder,
    ];
    pub fn default_size(self) -> Size {
        if matches!(
            self,
            Self::Clock | Self::Calendar | Self::PhotoFrame | Self::AnalogClock | Self::ActivityRings | Self::AppFolder
        ) {
            Size::Small
        } else {
            Size::Medium
        }
    }
}
#[cfg(test)]
const WIDGET_CELL: f64 = 176.0;
#[cfg(test)]
const WIDGET_GAP: f64 = 16.0;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
pub enum Size {
    #[default]
    Small,
    Medium,
    Large,
}
#[cfg(test)]
impl Size {
    pub fn grid_span(self) -> (usize, usize) {
        match self {
            Self::Small => (1, 1),
            Self::Medium => (2, 1),
            Self::Large => (2, 2),
        }
    }
    pub fn dimensions(self) -> (f64, f64) {
        let (sx, sy) = self.grid_span();
        (
            sx as f64 * WIDGET_CELL + (sx - 1) as f64 * WIDGET_GAP,
            sy as f64 * WIDGET_CELL + (sy - 1) as f64 * WIDGET_GAP,
        )
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
pub enum Style {
    #[default]
    #[serde(alias = "nothing", alias = "Nothing")]
    Original,
    Miuix,
    Terminal,
    Pixel,
    Gallery,
}
#[cfg(test)]
impl Style {
    const ALL: [Self; 1] = [Self::Original];
}
/// Coordinates in DIPs relative to the selected display work area.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct DisplayPosition {
    pub display: String,
    pub x: i32,
    pub y: i32,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Placement {
    pub id: String,
    pub kind: Kind,
    #[serde(default)]
    pub size: Size,
    #[serde(default)]
    pub style: Style,
    #[serde(default)]
    pub config: crate::widget_config::Config,
    pub x: i32,
    pub y: i32,
    #[serde(default)]
    pub width: f64,
    #[serde(default)]
    pub height: f64,
    #[serde(default)]
    pub hidden: bool,
    #[serde(default = "initial_revision")]
    pub revision: u64,
    /// 光学材质标识（solid / lumenGlass / acrylic / transparent / polaroid）。
    #[serde(default)]
    pub material: String,
    /// 组件整体背景不透明度（0.05..=1.0）。
    #[serde(default = "initial_opacity")]
    pub opacity: f32,
    /// 智能堆叠分组 ID（空字符串表示独立组件）。
    #[serde(default)]
    pub stack_id: String,
    /// 在堆叠分组中的展示顺序索引。
    #[serde(default)]
    pub stack_order: u32,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub display_position: Option<DisplayPosition>,
}
#[cfg(test)]
impl Placement {
    /// Custom edge-drag size when both axes are usable, otherwise the preset tile size.
    pub fn dimensions(&self) -> (f64, f64) {
        if valid_size(self.width, self.height) && self.width > 0. {
            (self.width, self.height)
        } else {
            self.size.dimensions()
        }
    }
}
fn parse_display_position(value: &Value, old: Option<&DisplayPosition>) -> Result<Option<DisplayPosition>, String> {
    match value.get("displayPosition") {
        Some(Value::Null) => Ok(None),
        Some(position) => {
            let p: DisplayPosition = serde_json::from_value(position.clone())
                .map_err(|_| "显示器位置无效")?;
            if p.display.trim().is_empty() || p.display.len() > 512 || p.display.chars().any(char::is_control)
                || !(0..=100_000).contains(&p.x) || !(0..=100_000).contains(&p.y)
            {
                return Err("显示器位置无效".into());
            }
            Ok(Some(p))
        }
        // An older client can still move a widget using global pixel coordinates.
        None if value.get("x").is_some() || value.get("y").is_some() => Ok(None),
        None => Ok(old.cloned()),
    }
}

fn initial_revision() -> u64 {
    1
}
fn initial_opacity() -> f32 {
    1.0
}
fn valid_stack_id(s: &str) -> bool {
    s.len() <= 96
        && s.bytes()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_' | b'.'))
}
fn parse_material(v: &Value, key: &str, default: &str) -> Result<String, String> {
    match v.get(key) {
        None => Ok(default.to_owned()),
        Some(val) => {
            let s = val.as_str().ok_or("组件材质无效")?;
            if s.len() > 32 || s.chars().any(|c| c == '\0' || c.is_control()) {
                return Err("组件材质无效".into());
            }
            Ok(s.to_owned())
        }
    }
}
fn parse_opacity(v: &Value, key: &str, default: f32) -> Result<f32, String> {
    match v.get(key) {
        None => Ok(default),
        Some(val) => val
            .as_f64()
            .filter(|n| n.is_finite() && (0.0..=1.0).contains(n))
            .map(|n| n as f32)
            .ok_or_else(|| "组件透明度无效".into()),
    }
}
fn parse_stack_id(v: &Value, key: &str, default: &str) -> Result<String, String> {
    match v.get(key) {
        None => Ok(default.to_owned()),
        Some(val) => {
            let s = val.as_str().ok_or("堆叠标识无效")?;
            if !valid_stack_id(s) {
                return Err("堆叠标识无效".into());
            }
            Ok(s.to_owned())
        }
    }
}
fn parse_stack_order(v: &Value, key: &str, default: u32) -> Result<u32, String> {
    match v.get(key) {
        None => Ok(default),
        Some(val) => val
            .as_u64()
            .and_then(|n| u32::try_from(n).ok())
            .ok_or_else(|| "堆叠顺序无效".into()),
    }
}
fn size_axis(v: &Value, key: &str, default: f64) -> Result<f64, String> {
    match v.get(key) {
        None => Ok(default),
        Some(v) => v
            .as_f64()
            .filter(|n| n.is_finite() && (0. ..=1200.).contains(n))
            .ok_or_else(|| "组件尺寸无效".into()),
    }
}
/// A custom size is either absent on both axes or a usable pair inside the screen budget.
pub fn valid_size(width: f64, height: f64) -> bool {
    if width == 0. && height == 0. {
        return true;
    }
    width.is_finite()
        && height.is_finite()
        && (160. ..=1200.).contains(&width)
        && (120. ..=1200.).contains(&height)
}
fn coordinate(v: &Value, key: &str, default: i32) -> Result<i32, String> {
    match v.get(key) {
        None => Ok(default),
        Some(v) => v
            .as_i64()
            .filter(|n| (-131072..=131072).contains(n))
            .map(|n| n as i32)
            .ok_or_else(|| "组件位置无效".into()),
    }
}
fn valid(p: &Placement) -> bool {
    !p.id.is_empty()
        && p.id.len() <= 96
        && p.id.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-')
        && p.config.validate(p.kind).is_ok()
        && (-131072..=131072).contains(&p.x)
        && (-131072..=131072).contains(&p.y)
        && valid_size(p.width, p.height)
        && p.material.len() <= 32
        && p.opacity.is_finite()
        && (0.0..=1.0).contains(&p.opacity)
        && valid_stack_id(&p.stack_id)
}
pub struct Store {
    path: PathBuf,
    pub items: Vec<Placement>,
    pub error: Option<String>,
    serial: u64,
}
impl Store {
    pub const LIMIT: usize = 16;
    pub fn new(path: PathBuf) -> Self {
        let mut s = Self {
            path,
            items: vec![],
            error: None,
            serial: 0,
        };
        if s.path.is_file() {
            match std::fs::read(&s.path)
                .map_err(|e| e.to_string())
                .and_then(|b| {
                    serde_json::from_slice::<Vec<Placement>>(&b).map_err(|e| e.to_string())
                }) {
                Ok(items)
                    if items.len() <= Self::LIMIT
                        && items.iter().all(valid)
                        && items
                            .iter()
                            .enumerate()
                            .all(|(i, p)| !items[..i].iter().any(|a| a.id == p.id)) =>
                {
                    s.items = items.into_iter().map(|mut item| {
                        if item.kind != Kind::Plugin {
                            item.style = Style::Original;
                            if !matches!(item.material.as_str(), "solidDark" | "solidLight") {
                                item.material.clear(); // adaptive solid follows the desktop theme
                            }
                        }
                        item
                    }).collect()
                }
                _ => s.error = Some("桌面组件数据无效，原文件已保留".into()),
            }
        }
        s
    }
    pub fn persist(&self) -> Result<(), String> {
        if let Some(e) = &self.error {
            return Err(e.clone());
        }
        if self.path.as_os_str().is_empty() {
            return Ok(());
        }
        lyric_backend::io::save_settings(&self.path, &json!(self.items))
    }
    pub fn list(&self) -> Value {
        json!(self.items)
    }
    pub fn add(&mut self, value: &Value) -> Result<String, String> {
        if self.items.len() >= Self::LIMIT {
            return Err("最多同时放置 16 个桌面组件，请先移除不用的组件".into());
        }
        let kind = serde_json::from_value(value["kind"].clone()).map_err(|_| "组件类型无效")?;
        let size = match value.get("size") {
            None => Kind::default_size(kind),
            Some(v) => serde_json::from_value(v.clone()).map_err(|_| "组件尺寸无效")?,
        };
        let style = match value.get("style") {
            None => Style::default(),
            Some(v) => serde_json::from_value(v.clone()).map_err(|_| "组件风格无效")?,
        };
        let config = value
            .get("config")
            .map(|v| serde_json::from_value::<crate::widget_config::Config>(v.clone()))
            .transpose()
            .map_err(|_| "组件配置无效")?
            .unwrap_or_default();
        config.validate(kind)?;
        let width = size_axis(value, "width", 0.)?;
        let height = size_axis(value, "height", 0.)?;
        if !valid_size(width, height) {
            return Err("组件尺寸无效".into());
        }
        let hidden = value.get("hidden").and_then(|v| v.as_bool()).unwrap_or(false);
        let material = parse_material(value, "material", "")?;
        let opacity = parse_opacity(value, "opacity", 1.0)?;
        let stack_id = parse_stack_id(value, "stackId", "")?;
        let stack_order = parse_stack_order(value, "stackOrder", 0)?;
        let x = coordinate(value, "x", 64 + self.items.len() as i32 * 24)?;
        let y = coordinate(value, "y", 80 + self.items.len() as i32 * 24)?;
        let display_position = parse_display_position(value, None)?;
        self.serial = self.serial.wrapping_add(1);
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let id = format!("widget-{stamp}-{}", self.serial);
        self.items.push(Placement {
            id: id.clone(),
            kind,
            size,
            style,
            config,
            x,
            y,
            width,
            height,
            hidden,
            revision: 1,
            material,
            opacity,
            stack_id,
            stack_order,
            display_position,
        });
        if let Err(e) = self.persist() {
            self.items.pop();
            return Err(e);
        }
        Ok(id)
    }
    pub fn update(&mut self, value: &Value) -> Result<(), String> {
        let id = value["id"].as_str().ok_or("组件不存在")?;
        let index = self
            .items
            .iter()
            .position(|p| p.id == id)
            .ok_or("组件不存在")?;
        let old = self.items[index].clone();
        let x = coordinate(value, "x", old.x)?;
        let y = coordinate(value, "y", old.y)?;
        let display_position = parse_display_position(value, old.display_position.as_ref())?;
        let size = match value.get("size") {
            None => old.size,
            Some(v) => serde_json::from_value(v.clone()).map_err(|_| "组件尺寸无效")?,
        };
        let style = match value.get("style") {
            None => old.style,
            Some(v) => serde_json::from_value(v.clone()).map_err(|_| "组件风格无效")?,
        };
        let config = value
            .get("config")
            .map(|v| serde_json::from_value::<crate::widget_config::Config>(v.clone()))
            .transpose()
            .map_err(|_| "组件配置无效")?
            .unwrap_or_else(|| old.config.clone());
        config.validate(old.kind)?;
        let (width, height) = if value.get("width").is_some() || value.get("height").is_some() {
            (
                size_axis(value, "width", 0.)?,
                size_axis(value, "height", 0.)?,
            )
        } else if value.get("size").is_some() {
            (0., 0.)
        } else {
            (old.width, old.height)
        };
        if !valid_size(width, height) {
            return Err("组件尺寸无效".into());
        }
        let hidden = value
            .get("hidden")
            .and_then(|v| v.as_bool())
            .unwrap_or(old.hidden);
        let material = parse_material(value, "material", &old.material)?;
        let opacity = parse_opacity(value, "opacity", old.opacity)?;
        let stack_id = parse_stack_id(value, "stackId", &old.stack_id)?;
        let stack_order = parse_stack_order(value, "stackOrder", old.stack_order)?;
        if old.x == x
            && old.y == y
            && old.size == size
            && old.style == style
            && old.config == config
            && old.width == width
            && old.height == height
            && old.hidden == hidden
            && old.material == material
            && (old.opacity - opacity).abs() < f32::EPSILON
            && old.stack_id == stack_id
            && old.stack_order == stack_order
            && old.display_position == display_position
            && value["moveStack"] != true
        {
            return Ok(());
        }
        let mut previous = vec![(index, old.clone())];
        let p = &mut self.items[index];
        p.x = x;
        p.y = y;
        p.size = size;
        p.style = style;
        p.config = config;
        p.width = width;
        p.height = height;
        p.hidden = hidden;
        p.material = material;
        p.opacity = opacity;
        p.stack_id = stack_id;
        p.stack_order = stack_order;
        p.display_position = display_position.clone();
        p.revision = p.revision.saturating_add(1);
        if value["moveStack"] == true && !old.stack_id.is_empty() {
            for (i, member) in self.items.iter_mut().enumerate() {
                if i != index && member.stack_id == old.stack_id {
                    previous.push((i, member.clone()));
                    member.x = x;
                    member.y = y;
                    member.display_position = display_position.clone();
                    member.revision = member.revision.saturating_add(1);
                }
            }
        }
        if let Err(e) = self.persist() {
            for (i, item) in previous {
                self.items[i] = item;
            }
            return Err(e);
        }
        Ok(())
    }
    pub fn remove(&mut self, id: &str) -> Result<(), String> {
        let index = self
            .items
            .iter()
            .position(|p| p.id == id)
            .ok_or("组件不存在")?;
        let old = self.items.remove(index);
        if let Err(e) = self.persist() {
            self.items.insert(index, old);
            return Err(e);
        }
        Ok(())
    }
}
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct Metrics {
    pub cpu_percent: Option<f64>,
    pub memory_percent: Option<f64>,
    pub memory_used_gib: Option<f64>,
    pub memory_total_gib: Option<f64>,
    pub battery_percent: Option<u8>,
    pub battery_history: Vec<Option<u8>>,
    pub external_power: Option<bool>,
    pub wireless_devices: Vec<WirelessDevice>,
    pub wireless_status: String,
    pub wireless_updated_at: u64,
    /// GPU 占用百分比（来自 Allegro PDH 探针）。
    pub gpu_percent: Option<f64>,
    /// 网卡下行速率（KB/s）。
    pub net_rx_kbps: Option<f64>,
    /// 网卡上行速率（KB/s）。
    pub net_tx_kbps: Option<f64>,
}
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct WirelessDevice {
    #[serde(default)]
    pub container_id: Option<String>,
    pub id: String,
    pub name: String,
    pub kind: String,
    pub connected: bool,
    pub battery_percent: Option<u8>,
}
pub fn cpu_usage(previous: (u64, u64, u64), current: (u64, u64, u64)) -> Option<f64> {
    let idle = current.0.checked_sub(previous.0)?;
    let total = current
        .1
        .checked_sub(previous.1)?
        .checked_add(current.2.checked_sub(previous.2)?)?;
    if total == 0 || idle > total {
        return None;
    }
    Some((total - idle) as f64 * 100. / total as f64)
}

#[cfg(test)]
mod content_tests {
    use super::*;
    #[test]
    fn separate_notes_and_invalid_date_updates_survive_restart() {
        let path = std::env::temp_dir().join(format!(
            "dotisle-widget-content-{}.json",
            std::process::id()
        ));
        let mut store = Store::new(path.clone());
        let a = store
            .add(&json!({"kind":"note","config":{"text":"第一张便签"}}))
            .unwrap();
        let b = store
            .add(&json!({"kind":"note","config":{"text":"第二张便签"}}))
            .unwrap();
        store
            .update(&json!({"id":a,"config":{"text":"单独修改第一张"}}))
            .unwrap();
        let anniversary = store
            .add(&json!({"kind":"anniversary","config":{"date":"2028-02-29"}}))
            .unwrap();
        assert!(store
            .update(&json!({"id":anniversary,"config":{"date":"2027-02-29"}}))
            .is_err());
        let restored = Store::new(path.clone());
        assert_eq!(
            restored
                .items
                .iter()
                .find(|p| p.id == b)
                .unwrap()
                .config
                .text,
            "第二张便签"
        );
        assert_eq!(
            restored
                .items
                .iter()
                .find(|p| p.id == anniversary)
                .unwrap()
                .config
                .date,
            "2028-02-29"
        );
        let _ = std::fs::remove_file(path);
    }
    #[test]
    fn old_placements_load_without_requiring_new_content() {
        let placement: Placement = serde_json::from_value(
            json!({"id":"old-clock","kind":"clock","size":"small","style":"original","x":0,"y":0}),
        )
        .unwrap();
        assert_eq!(placement.config, crate::widget_config::Config::default());
    }
}
#[derive(Clone, Copy, Debug)]
pub struct Date {
    pub year: i32,
    pub month: u32,
    pub day: u32,
}
impl Date {
    pub fn days(self) -> u32 {
        match self.month {
            4 | 6 | 9 | 11 => 30,
            2 => {
                if self.year % 4 == 0 && (self.year % 100 != 0 || self.year % 400 == 0) {
                    29
                } else {
                    28
                }
            }
            _ => 31,
        }
    }
    #[cfg(test)]
    fn first_weekday(self) -> usize {
        // Gregorian calendar, Monday first. 0001-01-01 was a Monday.
        let y = self.year as i64 - 1;
        let mut days = 365 * y + y / 4 - y / 100 + y / 400;
        for month in 1..self.month {
            days += Self { month, ..self }.days() as i64
        }
        days.rem_euclid(7) as usize
    }
    #[cfg(test)]
    fn weekday(self) -> usize {
        (self.first_weekday() + self.day.saturating_sub(1) as usize) % 7
    }
    #[cfg(test)]
    fn weekday_label(self) -> &'static str {
        [
            "星期一",
            "星期二",
            "星期三",
            "星期四",
            "星期五",
            "星期六",
            "星期日",
        ][self.weekday()]
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn temporary(name: &str) -> PathBuf {
        std::env::temp_dir().join(format!(
            "DotIsle.Widgets.{name}.{}.{}.json",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ))
    }
    #[test]
    fn all_widget_kinds_and_sizes_roundtrip_at_negative_monitor_positions() {
        let path = temporary("roundtrip");
        let mut s = Store::new(path.clone());
        for kind in Kind::ALL {
            let id = s
                .add(&json!({"kind":kind,"size":Size::Medium,"x":-1600,"y":120}))
                .unwrap();
            s.update(&json!({"id":id,"size":"large","x":-1200}))
                .unwrap();
			let restored = Store::new(path.clone());
			assert_eq!(s.items, restored.items);
			assert!(restored.error.is_none());
			s.remove(&id).unwrap();
        }
        let restored = Store::new(path.clone());
        assert_eq!(s.items, restored.items);
        assert!(restored.error.is_none());
        let _ = std::fs::remove_file(path);
    }
    #[test]
    fn display_position_roundtrips_and_moves_an_entire_stack() {
        let path = temporary("display-position");
        let mut store = Store::new(path.clone());
        let a = store.add(&json!({"kind":"clock","stackId":"stack-1"})).unwrap();
        let b = store.add(&json!({"kind":"calendar","stackId":"stack-1"})).unwrap();
        assert!(store.items.iter().all(|p| p.display_position.is_none()));
        let pos = json!({"display":"screen-path","x":214,"y":160});
        store.update(&json!({"id":a,"x":-1260,"y":80,"displayPosition":pos,"moveStack":true})).unwrap();
        assert!(store.items.iter().all(|p| (p.x, p.y) == (-1260, 80)));
        assert!(store.list().as_array().unwrap().iter().all(|p| p["displayPosition"] == pos));
        let mut restarted = Store::new(path.clone());
        assert_eq!(restarted.items, store.items);
        restarted.update(&json!({"id":b,"hidden":true})).unwrap();
        assert_eq!(restarted.list()[1]["displayPosition"], pos);
        assert!(restarted.update(&json!({"id":b,"displayPosition":{"display":"bad","x":-3,"y":0}})).is_err());
        assert_eq!(restarted.list()[1]["displayPosition"], pos);
        restarted.path = path.join("unwritable-parent");
        let previous = restarted.items.clone();
        assert!(restarted.update(&json!({"id":a,"x":420,"y":210,"moveStack":true})).is_err());
        assert_eq!(restarted.items, previous);
        let _ = std::fs::remove_file(path);
    }

    #[test]
    fn malformed_updates_never_mutate_a_placement() {
        let mut s = Store::new(PathBuf::new());
        let id = s.add(&json!({"kind":"clock"})).unwrap();
        let old = s.items.clone();
        for value in [
            json!({"id":id,"x":1.5}),
            json!({"id":id,"y":999999999}),
            json!({"id":id,"size":"enormous"}),
            json!({"id":id,"style":"unknown"}),
        ] {
            assert!(s.update(&value).is_err());
            assert_eq!(s.items, old);
        }
        assert!(s.add(&json!({"kind":"unknownWidget"})).is_err());
    }
    #[test]
    fn failed_writes_roll_back_add_move_resize_and_remove() {
        let parent = temporary("blocked");
        std::fs::write(&parent, b"blocked").unwrap();
        let mut s = Store::new(PathBuf::new());
        let id = s.add(&json!({"kind":"todos"})).unwrap();
        s.path = parent.join("widgets.json");
        let old = s.items.clone();
        assert!(s.add(&json!({"kind":"clock"})).is_err());
        assert!(s.update(&json!({"id":id,"x":500,"size":"large"})).is_err());
        assert!(s.remove(&id).is_err());
        assert_eq!(s.items, old);
        let _ = std::fs::remove_file(parent);
    }
    #[test]
    fn damaged_data_is_retained_and_cannot_be_overwritten() {
        let path = temporary("damaged");
        std::fs::write(&path, b"invalid").unwrap();
        let mut s = Store::new(path.clone());
        assert!(s.error.is_some());
        assert!(s.add(&json!({"kind":"clock"})).is_err());
        assert_eq!(std::fs::read(&path).unwrap(), b"invalid");
        let _ = std::fs::remove_file(path);
    }
    #[test]
    fn capacity_and_duplicate_ids_are_checked() {
        let mut s = Store::new(PathBuf::new());
        for _ in 0..Store::LIMIT {
            s.add(&json!({"kind":"clock"})).unwrap();
        }
        assert!(s.add(&json!({"kind":"clock"})).is_err());
        let path = temporary("duplicate");
        std::fs::write(
            &path,
            serde_json::to_vec(&vec![s.items[0].clone(), s.items[0].clone()]).unwrap(),
        )
        .unwrap();
        assert!(Store::new(path.clone()).error.is_some());
        let _ = std::fs::remove_file(path);
    }
    #[test]
    fn calendar_handles_leap_years_and_sunday_boundaries() {
        let d = Date {
            year: 2026,
            month: 11,
            day: 10,
        };
        assert_eq!(d.first_weekday(), 6);
        assert_eq!(d.weekday_label(), "星期二");
        assert_eq!(
            Date {
                year: 2000,
                month: 2,
                ..d
            }
            .days(),
            29
        );
        assert_eq!(
            Date {
                year: 2100,
                month: 2,
                ..d
            }
            .days(),
            28
        );
        assert_eq!(
            Date {
                year: 2024,
                month: 2,
                ..d
            }
            .days(),
            29
        );
    }
    #[test]
    fn cpu_uses_deltas_and_never_invents_samples() {
        assert_eq!(cpu_usage((100, 200, 100), (120, 250, 150)), Some(80.));
        assert_eq!(cpu_usage((100, 200, 100), (100, 200, 100)), None);
        assert_eq!(cpu_usage((100, 200, 100), (90, 250, 150)), None);
        assert_eq!(cpu_usage((0, 0, 0), (110, 50, 50)), None);
    }
    #[test]
    fn custom_size_and_hidden_roundtrip_and_preset_clears_them() {
        let path = temporary("custom-size");
        let mut s = Store::new(path.clone());
        let id = s
            .add(&json!({"kind":"todos","width":420.,"height":300.,"hidden":true}))
            .unwrap();
        assert_eq!(s.items[0].dimensions(), (420., 300.));
        let restored = Store::new(path.clone());
        assert!(restored.error.is_none());
        assert_eq!(restored.items[0].width, 420.);
        assert_eq!(restored.items[0].height, 300.);
        assert!(restored.items[0].hidden);
        s.update(&json!({"id":id,"hidden":false})).unwrap();
        s.update(&json!({"id":id,"size":"large"})).unwrap();
        assert_eq!(s.items[0].width, 0.);
        assert_eq!(s.items[0].dimensions(), Size::Large.dimensions());
        assert!(s.update(&json!({"id":id,"width":50.,"height":50.})).is_err());
        let _ = std::fs::remove_file(path);
    }
}

pub fn host_key(data: &std::path::Path) -> String {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    data.to_string_lossy().to_lowercase().hash(&mut h);
    std::env::var("LYRICISLAND_TEST_PIPE")
        .unwrap_or_else(|_| "LyricIsland.Native.Settings.v1".into())
        .hash(&mut h);
    format!("Local\\DotIsle.DesktopHost.{:016x}", h.finish())
}

#[cfg(test)]
mod style_tests {
    use super::*;
    #[test]
    fn independent_styles_roundtrip_and_invalid_style_is_atomic() {
        let path =
            std::env::temp_dir().join(format!("dotisle-widget-styles-{}.json", std::process::id()));
        let mut store = Store::new(path.clone());
        for style in Style::ALL {
            store.add(&json!({"kind":"music","style":style})).unwrap();
        }
        assert_eq!(Store::new(path.clone()).items, store.items);
        let before = store.items.clone();
        assert!(store
            .add(&json!({"kind":"clock","style":"unknown"}))
            .is_err());
        assert!(store
            .update(&json!({"id":before[0].id,"x":800,"style":"unknown"}))
            .is_err());
        assert_eq!(store.items, before);
        store
            .update(&json!({"id":before[0].id,"size":"large"}))
            .unwrap();
        assert_eq!(store.items[0].style, Style::Original);
        std::fs::remove_file(path).unwrap();
    }
    #[test]
    fn existing_placements_get_a_fixed_default() {
        let p: Placement =
            serde_json::from_value(json!({"id":"old","kind":"clock","x":30,"y":40})).unwrap();
        assert_eq!(p.style, Style::Original);
        assert_eq!(p.revision, 1);
    }
}
