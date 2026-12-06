use std::sync::{Mutex, OnceLock};

use dotisle_domain::desktop_widgets::Placement;
use dotisle_render::surface::Offscreen;
use serde_json::Value;

use crate::{desktop_cards::{self, AllegroCardContext}, draw::Text, model::Model};

struct PreviewRenderer {
    gpu: Offscreen,
    text: Text,
    model: Model,
}

pub(crate) fn capture(value: Value) -> Result<Vec<u8>, String> {
    let placement: Placement = serde_json::from_value(value["placement"].clone()).map_err(|error| error.to_string())?;
    let (width, height) = placement.size.dimensions();
    static RENDERER: OnceLock<Mutex<Option<PreviewRenderer>>> = OnceLock::new();
    let mut renderer = RENDERER.get_or_init(|| Mutex::new(None)).lock().map_err(|error| error.to_string())?;
    if renderer.is_none() {
        *renderer = Some(PreviewRenderer { gpu: Offscreen::new(368, 368)?, text: Text::new_lazy_japanese(), model: Model::new() });
    }
    let PreviewRenderer { gpu, text, model } = renderer.as_mut().unwrap();
    let mut snapshot = value["snapshot"].clone();
    let media_position = snapshot["position"].as_f64();
    snapshot["desktopWidgets"] = serde_json::json!([&placement]);
    model.apply(snapshot);
    let context = AllegroCardContext {
        placement: &placement, width, height, pointer: (-1., -1.), menu: false,
        scroll: 0., todo_edit: None, note_edit: None, time: 0., media_position,
        wallpaper_crop: None, wallpaper_luma: None, dropzone_items: &[], photo_image: None,
        photo_meta: (0, 0), app_folder_icons: None, pro: None, stack_info: None, quote_index: 0,
    };
    let view = desktop_cards::render_allegro_card(model, text, &context);
    gpu.capture_png(&view.scene, width as u32, height as u32)
}
