use crate::{overview_widgets, widget_data};
use dotisle_domain::desktop_widgets::{self, Kind, Placement};
use serde_json::{json, Value};
use std::path::Path;

pub struct Runtime {
    pub desktop: desktop_widgets::Store,
    pub overview: overview_widgets::Store,
    pub data: widget_data::Hub,
}

impl Runtime {
    pub fn new(data: &Path, demo: bool) -> Self {
        let path = |name| if demo { Default::default() } else { data.join(name) };
        Self {
            desktop: desktop_widgets::Store::new(path("desktop-widgets.json")),
            overview: overview_widgets::Store::new(path("overview-widgets.json")),
            data: widget_data::Hub::new(Default::default()),
        }
    }

    pub fn poll(&mut self) {
        let mut placements = self.desktop.items.clone();
        placements.extend_from_slice(&self.overview.items);
        self.data.poll(&placements, false);
    }

    pub fn weather_city(&self) -> Option<&str> {
        first_weather_city(self.overview.items.iter().chain(&self.desktop.items))
    }

    pub fn request(&mut self, command: &str, value: &Value) -> Value {
        let id = value["id"].as_str().unwrap_or_default();
        let result = match command {
            "widgetLaunch" => {
                let placements = if id.starts_with("overview-") {
                    &self.overview.items
                } else {
                    &self.desktop.items
                };
                return widget_data::launch(placements, id);
            }
            "widgetAdd" => self.desktop.add(value).map(|id| {
                json!({"success":true,"id":id,"desktopWidgets":self.desktop.list()})
            }),
            "widgetUpdate" => self.desktop.update(value).map(|()| self.desktop_reply()),
            "widgetRemove" => self.desktop.remove(id).map(|()| self.desktop_reply()),
            "overviewWidgetSet" => self.overview.set(value).map(|()| self.overview_reply()),
            "overviewWidgetRemove" => serde_json::from_value::<Kind>(value["kind"].clone())
                .map_err(|_| "组件类型无效".to_owned())
                .and_then(|kind| self.overview.remove(kind))
                .map(|()| self.overview_reply()),
            _ => return json!({"success":false,"message":"组件指令无效"}),
        };
        result.unwrap_or_else(|message| json!({"success":false,"message":message}))
    }

    fn desktop_reply(&self) -> Value {
        json!({"success":true,"desktopWidgets":self.desktop.list()})
    }

    fn overview_reply(&self) -> Value {
        json!({"success":true,"overviewWidgets":self.overview.list()})
    }
}

fn first_weather_city<'a>(placements: impl IntoIterator<Item = &'a Placement>) -> Option<&'a str> {
    placements.into_iter().find_map(|p| {
        let city = p.config.city.trim();
        (p.kind == Kind::Weather && !city.is_empty()).then_some(city)
    })
}

// Old installations can use a weather widget's city as the island default.
// Read it once on disabled startup without opening a widget placement session.
pub fn saved_weather_city(data: &Path) -> Option<String> {
    ["overview-widgets.json", "desktop-widgets.json"]
        .into_iter()
        .find_map(|file| {
            let placements: Vec<Placement> = serde_json::from_slice(&std::fs::read(data.join(file)).ok()?).ok()?;
            first_weather_city(&placements).map(str::to_owned)
        })
}
