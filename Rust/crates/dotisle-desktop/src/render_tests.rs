use crate::{desktop_cards, draw::Text, model::{Action, Model}, views::{TodoEdit, TodoField}};
use dotisle_domain::desktop_widgets::{Kind, Size};
use serde_json::json;

fn model() -> Model {
    let mut m = Model::new();
    m.todos.items = serde_json::from_value(json!([
        {"id":"t1","title":"第一件事","content":"","date":"2026-11-25","time":"09:00","daily":false,"color":"#F3D79B","completed":false},
        {"id":"t2","title":"第二件事","content":"","date":"2026-11-25","time":"10:00","daily":false,"color":"#57BFFF","completed":false},
        {"id":"t3","title":"第三件事","content":"","date":"2026-11-25","time":"11:00","daily":false,"color":"#9A8BEB","completed":false},
        {"id":"t4","title":"第四件事","content":"","date":"2026-11-25","time":"12:00","daily":false,"color":"#34C77B","completed":false},
        {"id":"t5","title":"第五件事","content":"","date":"2026-11-25","time":"13:00","daily":false,"color":"#FF9EAD","completed":false}
    ]))
    .unwrap();
    m
}
fn assert_inside(view: &crate::views::View, w: f64, h: f64) {
    for hit in &view.hits {
        assert!(
            hit.rect.x0 >= 0. && hit.rect.y0 >= 0. && hit.rect.x1 <= w + 0.01 && hit.rect.y1 <= h + 0.01,
            "hit {} outside {}x{}: {:?}",
            hit.label,
            w,
            h,
            hit.rect
        );
    }
}
#[test]
fn large_todo_editor_exposes_fields_and_buttons_inside_the_card() {
    let m = model();
    let mut text = Text::new_lazy_japanese();
    let editor = TodoEdit {
        title: "写周报".into(),
        date: "2026-11-25".into(),
        time: "18:30".into(),
        ..Default::default()
    };
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 352., 352., (-1., -1.), false, false, 0.,
        Some(&editor), 0., None,
    );
    assert_inside(&view, 352., 352.);
    assert!(view.hits.iter().any(|h| matches!(h.action, Action::TodoSave)));
    assert!(view.hits.iter().any(|h| matches!(h.action, Action::TodoCancel)));
    assert!(view
        .hits
        .iter()
        .any(|h| matches!(h.action, Action::TodoField(TodoField::Title))));
    assert!(view
        .hits
        .iter()
        .any(|h| matches!(h.action, Action::TodoField(TodoField::Date))));
    assert!(view
        .hits
        .iter()
        .any(|h| matches!(h.action, Action::TodoField(TodoField::Time))));
}
#[test]
fn hidden_card_is_a_full_width_restore_target() {
    let m = model();
    let mut text = Text::new_lazy_japanese();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 220., desktop_cards::HIDDEN_BAR, (-1., -1.),
        false, true, 0., None, 0., None,
    );
    assert_inside(&view, 220., desktop_cards::HIDDEN_BAR);
    assert_eq!(view.hits.len(), 1);
    assert!(matches!(view.hits[0].action, Action::WidgetRestore(_)));
}
#[test]
fn scrolled_todo_rows_never_draw_hits_outside_the_window() {
    let m = model();
    let mut text = Text::new_lazy_japanese();
    for scroll in [0., 40., 9999.] {
        let view = desktop_cards::render(
            &m, &mut text, Kind::Todos, Size::Large, "w1", 352., 260., (-1., -1.), false, false,
            scroll, None, 0., None,
        );
        assert_inside(&view, 352., 260.);
    }
}
#[test]
fn todo_metrics_scales_with_card_height() {
    let (rows, max) = desktop_cards::todo_metrics(352., 352., Size::Large, 8);
    assert_eq!(rows, 4);
    assert!(max > 0.);
    let (rows, max) = desktop_cards::todo_metrics(352., 176., Size::Medium, 4);
    // A4 参考卡的 2×1 清单行距为 32 DIP，因此可见 3 行（不再沿用旧的 40 DIP 两行）。
    assert_eq!(rows, 3);
    assert!(max > 0.);
    let (rows, _) = desktop_cards::todo_metrics(176., 176., Size::Small, 3);
    assert_eq!(rows, 1);
}
#[test]
fn music_transport_hits_are_centered_on_the_painted_controls() {
    let mut m = model();
    m.native_state = json!({
        "title":"夜曲",
        "artist":"周杰伦 · 为你弹奏萧邦的夜曲",
        "isPlaying":true,
        "track":{"durationSeconds":245.0}
    });
    let mut text = Text::new_lazy_japanese();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Music, Size::Medium, "w1", 368., 176., (-1., -1.), false, false, 0.,
        None, 0., Some(118.),
    );
    let hit = |label: &str| {
        view.hits
            .iter()
            .find(|h| h.label == label)
            .unwrap_or_else(|| panic!("missing hit {label}"))
            .rect
    };
    let (prev, pause, next) = (hit("上一首"), hit("播放或暂停"), hit("下一首"));
    // 旧版 desktop_cards::render 在 8 DIP 边距内绘制：音乐卡可视中心 x=184、运输行 y=137。
    // 参考测量把外侧中心相对对称组左移 3 / 2.75 DIP；绘制与命中框共用这一布局。
    for (name, r) in [("prev", prev), ("pause", pause), ("next", next)] {
        let expected_x = match name { "prev" => 139., "pause" => 184., _ => 223.25 };
        assert!((r.center().x - expected_x).abs() < 0.01, "{name} x={}", r.center().x);
        assert!((r.center().y - 137.).abs() < 0.01, "{name} y={}", r.center().y);
        assert!((r.width() - 28.).abs() < 0.01 && (r.height() - 28.).abs() < 0.01, "{name} size={:?}", r);
    }
    assert!((pause.center().x - prev.center().x - 45.).abs() < 0.01);
    assert!((next.center().x - pause.center().x - 39.25).abs() < 0.01);
    assert!(prev.x1 <= pause.x0 && pause.x1 <= next.x0);
}

#[test]
fn editor_field_rectangles_stay_inside_a_large_card() {
    for field in [TodoField::Title, TodoField::Date, TodoField::Time] {
        let r = desktop_cards::editor_field_rect(352., field);
        assert!(r.x0 >= 0. && r.y0 >= 0. && r.x1 <= 352. && r.y1 <= 352.);
    }
}#[test]
#[ignore = "requires a working D3D11 adapter"]
fn gpu_captures_the_editor_and_the_hidden_bar() {
    let m = model();
    let mut text = Text::new_lazy_japanese();
    let mut gpu = crate::gpu::Gpu::new();
    let dir = std::env::temp_dir().join(format!("dotisle-widget-render-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let editor = TodoEdit {
        title: "写周报".into(),
        date: "2026-11-25".into(),
        time: "18:30".into(),
        ..Default::default()
    };
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 352., 352., (-1., -1.), false, false, 0.,
        Some(&editor), 0., None,
    );
    gpu.capture(&view.scene, 352, 352, &dir.join("todos-editor.png"))
        .unwrap();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 220., desktop_cards::HIDDEN_BAR,
        (-1., -1.), false, true, 0., None, 0., None,
    );
    gpu.capture(
        &view.scene,
        220,
        desktop_cards::HIDDEN_BAR as u32,
        &dir.join("todos-hidden.png"),
    )
    .unwrap();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 352., 352., (-1., -1.), false, false, 0.,
        None, 0., None,
    );
    gpu.capture(&view.scene, 352, 352, &dir.join("todos-list.png"))
        .unwrap();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Medium, "w1", 500., 420., (-1., -1.), false, false, 0.,
        None, 0., None,
    );
    gpu.capture(&view.scene, 500, 420, &dir.join("todos-wide.png"))
        .unwrap();
    for name in ["todos-editor.png", "todos-hidden.png", "todos-list.png", "todos-wide.png"] {
        let image = image::open(dir.join(name)).unwrap();
        assert!(image.width() > 0 && image.height() > 0);
    }
    eprintln!("captures: {}", dir.display());
}#[test]
#[ignore = "requires a working D3D11 adapter"]
fn gpu_captures_mono_focus_clock() {
    let mut m = Model::new();
    m.native_state = serde_json::json!({"settings":{"TimerMonoDigits":true}});
    let mut text = Text::new_lazy_japanese();
    let mut gpu = crate::gpu::Gpu::new();
    let dir = std::env::temp_dir().join(format!("dotisle-mono-render-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    for (size, name) in [
        (Size::Large, "focus-mono-large.png"),
        (Size::Medium, "focus-mono-medium.png"),
    ] {
        let (w, h) = size.dimensions();
        let view = desktop_cards::render(
            &m, &mut text, Kind::Focus, size, "w1", w, h, (-1., -1.), false, false, 0., None, 0.,
            Some(0.),
        );
        gpu.capture(&view.scene, w as u32, h as u32, &dir.join(name))
            .unwrap();
    }
    eprintln!("captures: {}", dir.display());
}#[test]
#[ignore = "requires a working D3D11 adapter"]
fn gpu_captures_empty_large_todo_actions() {
    let mut m = model();
    m.todos.items.clear();
    let mut text = Text::new_lazy_japanese();
    let mut gpu = crate::gpu::Gpu::new();
    let dir = std::env::temp_dir().join(format!("dotisle-empty-large-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let view = desktop_cards::render(
        &m, &mut text, Kind::Todos, Size::Large, "w1", 352., 352., (-1., -1.), false, false, 0.,
        None, 0., None,
    );
    assert!(view
        .hits
        .iter()
        .any(|h| matches!(h.action, Action::TodoInlineEdit(None))));
    gpu.capture(&view.scene, 352, 352, &dir.join("todos-empty-large.png"))
        .unwrap();
    eprintln!("captures: {}", dir.display());
}

#[test]
fn allegro_new_kinds_photo_dropzone_and_system_pro_render_and_stay_inside() {
    let mut m = model();
    m.native_state = json!({
        "systemMetrics": { "cpuPercent": 32.5, "memoryPercent": 58.0, "gpuPercent": 24.0 }
    });
    let mut text = Text::new_lazy_japanese();

    let placements: Vec<dotisle_domain::desktop_widgets::Placement> = serde_json::from_value(json!([
        { "id": "pf1", "kind": "photoFrame", "size": "small", "style": "original", "material": "lumen", "x": 40, "y": 40, "config": { "caption": "2026 桌搭" } },
        { "id": "dz1", "kind": "dropzone", "size": "medium", "style": "original", "material": "acrylic", "x": 240, "y": 40 },
        { "id": "sp1", "kind": "systemPro", "size": "medium", "style": "original", "material": "acrylic", "x": 40, "y": 240 }
    ]))
    .unwrap();
    m.desktop_widgets.items = placements.clone();

    let drop_items = vec![allegro::efficiency::DropItem {
        path: "C:\\temp\\notes.md".into(),
        name: "notes.md".into(),
        tag: "DOC",
        size_label: "4.2 KB".into(),
    }];
    let mut pro = allegro::telemetry::ProTelemetry::new();
    pro.cpu_history.push(28.0);
    pro.cpu_history.push(32.5);
    pro.gpu_history.push(20.0);
    pro.gpu_history.push(24.0);
    pro.net_rx_kbps = Some(512.0);
    pro.net_tx_kbps = Some(48.0);

    for (p, dz) in placements
        .iter()
        .zip([&[][..], &drop_items[..], &[][..]])
    {
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 0.,
            media_position: None,
            wallpaper_crop: None,
            wallpaper_luma: None,
            dropzone_items: dz,
            photo_image: None,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro: Some(&pro),
            stack_info: None,
            quote_index: 0,
        };
        let view = desktop_cards::render_allegro_card(&m, &mut text, &ctx);
        assert!(!view.scene.is_empty());
        assert_inside(&view, w, h);
        if p.kind == Kind::Dropzone {
            assert!(view.hits.iter().any(|h| matches!(h.action, Action::DropzoneClear(_))));
            assert!(view.hits.iter().any(|h| matches!(h.action, Action::DropzoneOpen(_, 0))));
        }
    }
}

#[test]
fn allegro_two_offered_materials_and_extended_menu() {
    let m = model();
    let mut text = Text::new_lazy_japanese();
    for mat in desktop_cards::OFFERED_MATERIALS {
        let p = dotisle_domain::desktop_widgets::Placement {
            id: "w-menu".into(),
            kind: Kind::Clock,
            size: Size::Medium,
            style: dotisle_domain::desktop_widgets::Style::Original,
            config: Default::default(),
            x: 0,
            y: 0,
            width: 0.,
            height: 0.,
            hidden: false,
            revision: 1,
            material: mat.as_str().into(),
            opacity: 0.9,
            stack_id: "stack-1".into(),
            stack_order: 0,
            display_position: None,
        };
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: &p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: true,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 0.,
            media_position: None,
            wallpaper_crop: None,
            wallpaper_luma: Some(0.85),
            dropzone_items: &[],
            photo_image: None,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro: None,
            stack_info: Some((0, 2)),
            quote_index: 0,
        };
        let view = desktop_cards::render_allegro_card(&m, &mut text, &ctx);
        assert_inside(&view, w, h);
        assert!(!view.hits.iter().any(|h| matches!(h.action, Action::WidgetStyle(..))));
        assert!(view.hits.iter().any(|h| matches!(h.action, Action::WidgetMaterial(..))));
        assert!(view.hits.iter().any(|h| matches!(h.action, Action::StackUnpack(_))));
        assert!(view.hits.iter().any(|h| matches!(h.action, Action::StackNext(_))));
        assert!(view.hits.iter().any(|h| matches!(h.action, Action::StackPrev(_))));
    }
}

#[test]
fn allegro_note_checkboxes_and_inline_edit_hits() {
    let mut m = model();
    let p: dotisle_domain::desktop_widgets::Placement =
        serde_json::from_value(json!({
            "id": "note1",
            "kind": "note",
            "size": "large",
            "x": 0,
            "y": 0,
            "config": { "text": "- [ ] 买咖啡\n- [x] 写代码" }
        }))
        .unwrap();
    m.desktop_widgets.items = vec![p.clone()];
    let mut text = Text::new_lazy_japanese();
    let (w, h) = p.dimensions();
    let ctx = desktop_cards::AllegroCardContext {
        placement: &p,
        width: w,
        height: h,
        pointer: (-1., -1.),
        menu: false,
        scroll: 0.,
        todo_edit: None,
        note_edit: None,
        time: 0.,
        media_position: None,
        wallpaper_crop: None,
        wallpaper_luma: None,
        dropzone_items: &[],
        photo_image: None,
        photo_meta: (0, 0),
        app_folder_icons: None,
        pro: None,
        stack_info: None,
        quote_index: 0,
    };
    let view = desktop_cards::render_allegro_card(&m, &mut text, &ctx);
    assert_inside(&view, w, h);
    assert!(view.hits.iter().any(|h| matches!(h.action, Action::NoteToggleCheck(ref id, 0) if id == "note1")));
    assert!(view.hits.iter().any(|h| matches!(h.action, Action::NoteToggleCheck(ref id, 1) if id == "note1")));
    assert!(view.hits.iter().any(|h| matches!(h.action, Action::NoteInlineEdit(ref id) if id == "note1")));

    let edit = allegro::efficiency::NoteEdit::new("note1", "", "编辑中");
    let ctx_edit = desktop_cards::AllegroCardContext {
        note_edit: Some(&edit),
        ..ctx
    };
    let view_edit = desktop_cards::render_allegro_card(&m, &mut text, &ctx_edit);
    assert_inside(&view_edit, w, h);
    assert!(view_edit.hits.iter().any(|h| matches!(h.action, Action::NoteSave)));
    assert!(view_edit.hits.iter().any(|h| matches!(h.action, Action::NoteCancel)));
}

#[test]
fn allegro_all_26_kinds_render_cleanly_in_both_offered_materials() {
    let mut m = model();
    for item in &mut m.todos.items { item.daily = true; }
    m.snapshot = json!({"track":{"durationSeconds":180.}});
    m.native_state = json!({
        "canSeek": true,
        "systemMetrics": {
            "cpuPercent": 36.0,
            "memoryPercent": 62.0,
            "gpuPercent": 28.0,
            "batteryPercent": 84,
            "externalPower": true,
            "wirelessDevices": [
                { "id": "headphones", "kind": "headphones", "name": "AirPods Pro", "batteryPercent": 88, "connected": true }
            ]
        },
        "screenTime": { "todayMs": 5400000, "yesterdayMs": 4200000, "week": [1000, 2000, 3000, 4000, 5000, 6000, 5400000] },
        "widgetData": {
            "focusStats": { "todayMs": 2700000, "week": [600000, 1200000, 900000, 1800000, 1500000, 2100000, 2700000] },
            "weather1": { "temperature": 22.0, "city": "上海", "high": 25.0, "low": 16.0, "stale": false },
            "storage1": { "free": 128000000000.0, "total": 512000000000.0 },
            "world1": { "clock": "09:41", "city": "东京", "date": "2026-11-27 星期五" }
        }
    });
    let mut text = Text::new_lazy_japanese();
    for kind in Kind::ALL {
        for size in Size::ALL {
            for mat in desktop_cards::OFFERED_MATERIALS {
                let captions: &[&str] = if kind == Kind::AppFolder { &["4", "9"] } else { &["2026 Studio"] };
                for cap in captions {
                    let id = match kind {
                        Kind::Weather => "weather1",
                        Kind::Storage => "storage1",
                        Kind::WorldClock => "world1",
                        _ => "w-all",
                    };
                    let p = dotisle_domain::desktop_widgets::Placement {
                        id: id.into(),
                        kind,
                        size,
                        style: dotisle_domain::desktop_widgets::Style::Original,
                        config: serde_json::from_value(json!({
                            "date": "2027-01-01",
                            "deadline": "2027-01-01 09:00",
                            "city": "上海",
                            "text": "- [ ] 晨间梳理\n- [x] 完成重构",
                            "target": "https://apple.com",
                            "title": "捷径",
                            "caption": cap
                        }))
                        .unwrap(),
                        x: 0,
                        y: 0,
                        width: 0.,
                        height: 0.,
                        hidden: false,
                        revision: 1,
                        material: mat.as_str().into(),
                        opacity: 0.92,
                        stack_id: "".into(),
                        stack_order: 0,
                        display_position: None,
                    };
                    m.desktop_widgets.items = vec![p.clone()];
                    let (w, h) = p.dimensions();
                    let ctx = desktop_cards::AllegroCardContext {
                        placement: &p,
                        width: w,
                        height: h,
                        pointer: (-1., -1.),
                        menu: false,
                        scroll: 0.,
                        todo_edit: None,
                        note_edit: None,
                        time: 1.0,
                        media_position: Some(0.4),
                        wallpaper_crop: None,
                        wallpaper_luma: Some(0.82),
                        dropzone_items: &[],
                        photo_image: None,
                        photo_meta: (0, 0),
                        app_folder_icons: None,
                        pro: None,
                        stack_info: None,
                        quote_index: 2,
                    };
                    let view = desktop_cards::render_allegro_card(&m, &mut text, &ctx);
                    assert!(!view.scene.is_empty(), "{:?} {:?} {:?} empty scene", kind, size, mat);
                    assert_inside(&view, w, h);
                    if kind == Kind::Today && size == Size::Large {
                        assert_eq!(view.hits.iter().filter(|hit| matches!(hit.action, Action::EditTodo(Some(_)))).count(), 5);
                    }
                    if kind == Kind::Music {
                        assert_eq!(view.hits.iter().filter(|hit| matches!(hit.action, Action::MediaSeek(_))).count(), 1);
                        m.native_state["canSeek"] = json!(false);
                        let disabled = desktop_cards::render_allegro_card(&m, &mut text, &ctx);
                        assert!(!disabled.hits.iter().any(|hit| matches!(hit.action, Action::MediaSeek(_))));
                        m.native_state["canSeek"] = json!(true);
                    }
                    if kind == Kind::AppFolder {
                        let launches = view.hits.iter().filter(|h| matches!(h.action, Action::AppFolderLaunch(..))).count();
                        let expected = if *cap == "9" { 9 } else { 4 };
                        assert_eq!(launches, expected, "appFolder {:?} cap={cap} launches", size);
                    }
                }
            }
        }
    }
}

#[test]
fn apple_context_menu_exposes_sizes_materials_and_actions() {
    let mut text = Text::new_lazy_japanese();
    let s = dotisle_domain::monet::scheme(0x0088FF, false);
    let mut scene = vello::Scene::new();
    let mut ui = crate::widgets::Ui::new(
        &mut scene,
        &mut text,
        s,
        (-1., -1.),
        crate::draw::rect(0., 0., 400., 400.),
    );
    let p = dotisle_domain::desktop_widgets::Placement {
        id: "ctx-1".into(),
        kind: Kind::AnalogClock,
        size: Size::Medium,
        style: dotisle_domain::desktop_widgets::Style::Original,
        config: Default::default(),
        x: 0,
        y: 0,
        width: 0.,
        height: 0.,
        hidden: false,
        revision: 1,
        material: "acrylic".into(),
        opacity: 0.9,
        stack_id: "".into(),
        stack_order: 0,
        display_position: None,
    };
    let panel = desktop_cards::paint_apple_context_menu(&mut ui, &p, (20., 30.), false);
    assert!((panel.width() - desktop_cards::CONTEXT_MENU_W).abs() < 0.01);
    assert!((panel.height() - desktop_cards::CONTEXT_MENU_H).abs() < 0.01);
    for sz in Size::ALL {
        assert!(ui.hits.iter().any(|h| matches!(h.action, Action::WidgetResize(ref id, s2) if id == "ctx-1" && s2 == sz)));
    }
    for mat in desktop_cards::OFFERED_MATERIALS {
        assert!(ui.hits.iter().any(|h| matches!(h.action, Action::WidgetMaterial(ref id, ref m2) if id == "ctx-1" && m2 == mat.as_str())));
    }
    // 被砍掉的耀光玻璃 / 亚克力不得再出现在菜单里。
    for cut in [allegro::theme::WidgetMaterial::Lumen, allegro::theme::WidgetMaterial::Acrylic] {
        assert!(!ui.hits.iter().any(|h| matches!(h.action, Action::WidgetMaterial(ref id, ref m2) if id == "ctx-1" && m2 == cut.as_str())));
    }
    assert!(ui.hits.iter().any(|h| matches!(h.action, Action::WidgetConfigure(ref id) if id == "ctx-1")));
    assert!(ui.hits.iter().any(|h| matches!(h.action, Action::EditModeToggle)));
    assert!(ui.hits.iter().any(|h| matches!(h.action, Action::WidgetHide(ref id) if id == "ctx-1")));
    assert!(ui.hits.iter().any(|h| matches!(h.action, Action::WidgetRemove(ref id) if id == "ctx-1")));

    // 应用文件夹右键应露出 4/9 宫格直达切换操作
    let mut ui2 = crate::widgets::Ui::new(
        &mut scene,
        &mut text,
        s,
        (-1., -1.),
        crate::draw::rect(0., 0., 400., 400.),
    );
    let mut p_folder = p;
    p_folder.id = "folder-1".into();
    p_folder.kind = Kind::AppFolder;
    let _ = desktop_cards::paint_apple_context_menu(&mut ui2, &p_folder, (20., 30.), false);
    assert!(ui2.hits.iter().any(|h| matches!(h.action, Action::AppFolderToggleGrid(ref id) if id == "folder-1")));
}

/// A4 reference evidence: renders through the production Allegro card path (shell + material +
/// widget body) and writes PNGs plus a manifest to `DOTISLE_A4_EVIDENCE`. This intentionally
/// lives behind `--ignored` because it needs a real D3D11/WGPU adapter; CI units stay headless.
#[test]
#[ignore = "requires a working D3D11 adapter; writes A4 reference captures to DOTISLE_A4_EVIDENCE"]
fn gpu_captures_a4_reference_variants() {
    use dotisle_domain::desktop_widgets::{Kind as WKind, Placement as WPlacement, Size as WSize};
    use serde_json::{json, Value};
    use std::path::Path;

    fn placement(id: &str, kind: &str, size: &str, material: &str, config: Value) -> WPlacement {
        serde_json::from_value(json!({
            "id": id, "kind": kind, "size": size, "style": "original",
            "material": material, "opacity": 0.92, "x": 0, "y": 0, "config": config
        }))
        .unwrap()
    }

    #[allow(clippy::too_many_arguments)]
    fn capture_one(
        m: &mut Model,
        text: &mut Text,
        gpu: &mut crate::gpu::Gpu,
        out: &Path,
        file: &str,
        p: &WPlacement,
        stack: Option<(usize, usize)>,
        scroll: f64,
        pro: Option<&allegro::telemetry::ProTelemetry>,
    ) -> Value {
        m.desktop_widgets.items = vec![p.clone()];
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll,
            todo_edit: None,
            note_edit: None,
            time: 3.0,
            media_position: Some(118.0),
            wallpaper_crop: None,
            wallpaper_luma: Some(0.2),
            dropzone_items: &[],
            photo_image: None,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro,
            stack_info: stack,
            quote_index: 1,
        };
        let view = desktop_cards::render_allegro_card(m, text, &ctx);
        assert!(!view.scene.is_empty(), "{file}: empty scene");
        for hit in &view.hits {
            assert!(
                hit.rect.x0 >= -0.01 && hit.rect.y0 >= -0.01 && hit.rect.x1 <= w + 0.01 && hit.rect.y1 <= h + 0.01,
                "{file}: hit {} outside {w}x{h}: {:?}",
                hit.label,
                hit.rect
            );
        }
        gpu.capture(&view.scene, w as u32, h as u32, &out.join(file)).unwrap();
        json!({
            "file": file, "kind": format!("{:?}", p.kind), "size": format!("{:?}", p.size),
            "width": w, "height": h, "material": p.material, "stack": stack, "hits": view.hits.len()
        })
    }

    fn capture_stack_one(
        m: &mut Model,
        text: &mut Text,
        gpu: &mut crate::gpu::Gpu,
        out: &Path,
        file: &str,
        p: &WPlacement,
        active: usize,
        total: usize,
    ) -> Value {
        m.desktop_widgets.items = vec![p.clone()];
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 3.0,
            media_position: Some(118.0),
            wallpaper_crop: None,
            wallpaper_luma: Some(0.2),
            dropzone_items: &[],
            photo_image: None,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro: None,
            stack_info: Some((active, total)),
            quote_index: 1,
        };
        let view = desktop_cards::render_allegro_card(m, text, &ctx);
        assert!(!view.scene.is_empty(), "{file}: empty scene");
        for hit in &view.hits {
            assert!(
                hit.rect.x0 >= -0.01 && hit.rect.y0 >= -0.01 && hit.rect.x1 <= w + 0.01 && hit.rect.y1 <= h + 0.01,
                "{file}: hit {} outside {w}x{h}: {:?}",
                hit.label,
                hit.rect
            );
        }
        let pad = 16.0;
        let cw = (w + pad * 2.) as u32;
        let ch = (h + pad * 2.) as u32;
        let mut stage = vello::Scene::new();
        stage.fill(
            vello::peniko::Fill::NonZero,
            vello::kurbo::Affine::IDENTITY,
            crate::draw::color(0x101318),
            None,
            &vello::kurbo::Rect::new(0., 0., cw as f64, ch as f64),
        );
        stage.append(&view.scene, Some(vello::kurbo::Affine::translate((pad, pad))));
        gpu.capture(&stage, cw, ch, &out.join(file)).unwrap();
        json!({
            "file": file, "kind": format!("{:?}", p.kind), "size": format!("{:?}", p.size),
            "width": cw, "height": ch, "material": p.material, "stack": (active, total), "hits": view.hits.len()
        })
    }

    fn synthetic_wallpaper() -> vello::peniko::ImageData {
        fn lerp(a: i32, b: i32, t: f32) -> u8 {
            (a as f32 + (b - a) as f32 * t.clamp(0., 1.)) as u8
        }
        let (w, h) = (752u32, 560u32);
        let mut pixels = Vec::with_capacity((w * h * 4) as usize);
        for y in 0..h {
            for x in 0..w {
                let t = y as f32 / (h - 1) as f32;
                let u = x as f32 / (w - 1) as f32;
                let (mut r, mut g, mut b) = if t < 0.42 {
                    let k = t / 0.42;
                    (lerp(0x6E, 0xD0, k), lerp(0x5D, 0x8A, k), lerp(0x6A, 0x5C, k))
                } else {
                    let k = (t - 0.42) / 0.58;
                    (lerp(0xD0, 0x0C, k), lerp(0x8A, 0x1A, k), lerp(0x5C, 0x24, k))
                };
                let glow = ((1.0 - (u - 0.56).abs() * 2.4).max(0.0) * 14.0) as u8;
                r = r.saturating_add(glow);
                g = g.saturating_add(glow / 2);
                pixels.extend_from_slice(&[r, g, b, 255]);
            }
        }
        vello::peniko::ImageData {
            data: vello::peniko::Blob::new(std::sync::Arc::new(pixels)),
            format: vello::peniko::ImageFormat::Rgba8,
            alpha_type: vello::peniko::ImageAlphaType::Alpha,
            width: w,
            height: h,
        }
    }

    /// 明亮暖色夕阳壁纸，仅用于逐卡对齐证据：让 Lumen/Acrylic 在深色底部也能读作通透玻璃。
    fn aligned_wallpaper() -> vello::peniko::ImageData {
        fn lerp(a: i32, b: i32, t: f32) -> i32 {
            (a as f32 + (b - a) as f32 * t.clamp(0., 1.)) as i32
        }
        let (w, h) = (752u32, 560u32);
        let mut pixels = Vec::with_capacity((w * h * 4) as usize);
        for y in 0..h {
            for x in 0..w {
                let t = y as f32 / (h - 1) as f32;
                let u = x as f32 / (w - 1) as f32;
                let (r, g, b) = if t < 0.52 {
                    let k = (t / 0.52).powf(0.85);
                    (lerp(0x8E, 0xF0, k), lerp(0x83, 0xC0, k), lerp(0x96, 0x8E, k))
                } else {
                    let k = ((t - 0.52) / 0.48).powf(0.8);
                    (lerp(0xF0, 0xBE, k), lerp(0xC0, 0x8E, k), lerp(0x8E, 0x6E, k))
                };
                let sun = ((1.0 - (u - 0.5).abs() * 3.2 - (t - 0.55).abs() * 1.6).max(0.0) * 40.0) as i32;
                pixels.extend_from_slice(&[
                    (r + sun).min(255) as u8,
                    (g + sun * 3 / 4).min(255) as u8,
                    (b + sun / 2).min(255) as u8,
                    255,
                ]);
            }
        }
        vello::peniko::ImageData {
            data: vello::peniko::Blob::new(std::sync::Arc::new(pixels)),
            format: vello::peniko::ImageFormat::Rgba8,
            alpha_type: vello::peniko::ImageAlphaType::Alpha,
            width: w,
            height: h,
        }
    }

    /// 从参考图裁出的已知素材（专辑封面/相框照片），仅用于离线对齐；缺失时回退到占位。
    fn load_asset(path: &Path) -> Option<vello::peniko::ImageData> {
        let rgba = image::open(path).ok()?.to_rgba8();
        let (width, height) = rgba.dimensions();
        Some(vello::peniko::ImageData {
            data: vello::peniko::Blob::new(std::sync::Arc::new(rgba.into_raw())),
            format: vello::peniko::ImageFormat::Rgba8,
            alpha_type: vello::peniko::ImageAlphaType::Alpha,
            width,
            height,
        })
    }

    /// 2× 逐卡证据：与参考卡同 bounds（352/736 × 352 px），不拼整板，便于同尺寸叠加验收。
    #[allow(clippy::too_many_arguments)]
    fn capture_aligned_2x(
        m: &mut Model,
        text: &mut Text,
        gpu: &mut crate::gpu::Gpu,
        out: &Path,
        file: &str,
        p: &WPlacement,
        wallpaper: &vello::peniko::ImageData,
        photo_image: Option<&vello::peniko::ImageData>,
        stack: Option<(usize, usize)>,
        pro: Option<&allegro::telemetry::ProTelemetry>,
    ) -> Value {
        m.desktop_widgets.items = vec![p.clone()];
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 3.0,
            media_position: Some(118.0),
            wallpaper_crop: Some(wallpaper),
            wallpaper_luma: Some(0.62),
            dropzone_items: &[],
            photo_image,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro,
            stack_info: stack,
            quote_index: 1,
        };
        let view = desktop_cards::render_allegro_card(m, text, &ctx);
        assert!(!view.scene.is_empty(), "{file}: empty scene");
        for hit in &view.hits {
            assert!(
                hit.rect.x0 >= -0.01 && hit.rect.y0 >= -0.01 && hit.rect.x1 <= w + 0.01 && hit.rect.y1 <= h + 0.01,
                "{file}: hit {} outside {w}x{h}: {:?}",
                hit.label,
                hit.rect
            );
        }
        let mut stage = vello::Scene::new();
        // 背景必须铺满 2× 捕获纹理（736×352），否则半透明卡片只在左上 1/4 透出壁纸，
        // 形成与生产无关的直角伪影。
        let (cw, ch) = ((w * 2.) as u32, (h * 2.) as u32);
        stage.draw_image(
            &vello::peniko::ImageBrush::from(wallpaper.clone()),
            vello::kurbo::Affine::scale_non_uniform(
                cw as f64 / wallpaper.width as f64,
                ch as f64 / wallpaper.height as f64,
            ),
        );
        stage.append(&view.scene, Some(vello::kurbo::Affine::scale(2.0)));
        gpu.capture(&stage, cw, ch, &out.join(file)).unwrap();
        json!({
            "file": file, "kind": format!("{:?}", p.kind), "size": format!("{:?}", p.size),
            "width": cw, "height": ch, "material": p.material, "scale": 2,
            "alignedToReference": true, "syntheticWallpaper": true, "hits": view.hits.len()
        })
    }

    #[allow(clippy::too_many_arguments)]
    fn capture_wallpaper_one(
        m: &mut Model,
        text: &mut Text,
        gpu: &mut crate::gpu::Gpu,
        out: &Path,
        file: &str,
        p: &WPlacement,
        wallpaper: &vello::peniko::ImageData,
    ) -> Value {
        m.desktop_widgets.items = vec![p.clone()];
        let (w, h) = p.dimensions();
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 3.0,
            media_position: Some(118.0),
            wallpaper_crop: Some(wallpaper),
            wallpaper_luma: Some(0.42),
            dropzone_items: &[],
            photo_image: None,
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro: None,
            stack_info: None,
            quote_index: 1,
        };
        let view = desktop_cards::render_allegro_card(m, text, &ctx);
        assert!(!view.scene.is_empty(), "{file}: empty scene");
        for hit in &view.hits {
            assert!(
                hit.rect.x0 >= -0.01 && hit.rect.y0 >= -0.01 && hit.rect.x1 <= w + 0.01 && hit.rect.y1 <= h + 0.01,
                "{file}: hit {} outside {w}x{h}: {:?}",
                hit.label,
                hit.rect
            );
        }
        let pad = 16.0;
        let cw = (w + pad * 2.) as u32;
        let ch = (h + pad * 2.) as u32;
        let mut stage = vello::Scene::new();
        stage.draw_image(
            &vello::peniko::ImageBrush::from(wallpaper.clone()),
            vello::kurbo::Affine::scale_non_uniform(
                cw as f64 / wallpaper.width as f64,
                ch as f64 / wallpaper.height as f64,
            ),
        );
        stage.append(&view.scene, Some(vello::kurbo::Affine::translate((pad, pad))));
        gpu.capture(&stage, cw, ch, &out.join(file)).unwrap();
        json!({
            "file": file, "kind": format!("{:?}", p.kind), "size": format!("{:?}", p.size),
            "width": cw, "height": ch, "material": p.material, "syntheticWallpaper": true, "hits": view.hits.len()
        })
    }

    let out = std::path::PathBuf::from(
        std::env::var("DOTISLE_A4_EVIDENCE").expect("set DOTISLE_A4_EVIDENCE to the lane evidence folder"),
    );
    std::fs::create_dir_all(&out).unwrap();
    // 优先加载仓库内真实的 DemoCover.png（海边暮色摄影）作为专辑封面与相框照片
    let repo_cover = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../Assets/DemoCover.png");
    let artwork_asset = load_asset(&out.join("assets").join("ref-music-artwork.png"))
        .or_else(|| load_asset(&repo_cover));
    let photo_asset = load_asset(&out.join("assets").join("ref-photo.png"))
        .or_else(|| load_asset(&repo_cover));

    let mut m = model();
    // §8 统一演示数据：今日待办未完成项
    let reference_todos = json!([
        {"id":"t3","title":"整理季度复盘 PPT","content":"","date":"2026-12-02","time":"18:42","daily":false,"color":"#5856D6","completed":false},
        {"id":"t4","title":"健身","content":"","date":"2026-12-02","time":"18:00","daily":false,"color":"#636366","completed":false},
        {"id":"t5","title":"给妈妈打电话","content":"","date":"2026-12-02","time":"20:00","daily":false,"color":"#636366","completed":false}
    ]);
    // 长文本/截断测试单独使用，不污染参考对齐卡。
    let long_todos = json!([
        {"id":"l1","title":"整理本周所有设计评审反馈并安排下一轮跨部门同步会议纪要","content":"","date":"2026-12-02","time":"09:30","daily":false,"color":"#5856D6","completed":false},
        {"id":"l2","title":"与桌面小组件团队确认 16 间隙与 24 圆角在 200% 缩放下的显示","content":"","date":"2026-12-02","time":"11:00","daily":false,"color":"#636366","completed":true},
        {"id":"l3","title":"核对天气在无数据与失败状态时的轻量居中空状态显示","content":"","date":"2026-12-02","time":"14:00","daily":false,"color":"#636366","completed":false},
        {"id":"l4","title":"验证智能叠放滚轮翻页、右侧页码胶囊与持久化顺序","content":"","date":"2026-12-02","time":"16:30","daily":false,"color":"#34C759","completed":false}
    ]);
    m.todos.items = serde_json::from_value(reference_todos.clone()).unwrap();
    let saved_todos = m.todos.items.clone();
    let base_state = json!({
        "title": "夜曲",
        "artist": "周杰伦 · 为你弹奏萧邦的夜曲",
        "isPlaying": true,
        "duration": 248.0,
        "position": 42.0,
        "systemMetrics": {
            "cpuPercent": 24.0, "memoryPercent": 58.0, "gpuPercent": 28.0,
            "batteryPercent": 84, "externalPower": true,
            "netRxKbps": 512.0, "netTxKbps": 48.0
        },
        "screenTime": {"todayMs": 16080000.0, "yesterdayMs": 14357143.0},
        "widgetData": {
            "weather-a4": {
                "temperature": 16.0, "city": "上海", "condition": "多云", "code": 2,
                "high": 18.0, "low": 9.0, "stale": false,
                "precipitationForecastAvailable": true,
                "precipitation": [
                    {"startLabel": "15时", "kind": "rain", "probability": 20.0},
                    {"startLabel": "18时", "kind": "rain", "probability": 30.0},
                    {"startLabel": "21时", "kind": "rain", "probability": 15.0}
                ]
            },
            "focusStats": {"todayMs": 8100000.0, "week": [3600000.0, 5400000.0, 4800000.0, 7200000.0, 6300000.0, 8100000.0, 8100000.0]}
        }
    });
    m.native_state = base_state.clone();
    m.artwork = artwork_asset.clone().map(|image| crate::model::Artwork { image });
    m.snapshot = json!({"track": {"durationSeconds": 248.0}});
    let mut text = Text::new_lazy_japanese();
    let mut gpu = crate::gpu::Gpu::new();
    let wallpaper = synthetic_wallpaper();
    let mut pro = allegro::telemetry::ProTelemetry::new();
    for v in [18.0, 22.0, 20.0, 26.0, 23.0, 24.0] {
        pro.cpu_history.push(v);
    }
    pro.gpu_percent = Some(28.0);
    pro.net_rx_kbps = Some(512.0);
    pro.net_tx_kbps = Some(48.0);

    let mut manifest: Vec<Value> = Vec::new();
    if std::env::var_os("DOTISLE_MACOS27_EVIDENCE").is_some() {
        let date = crate::desktop_cards::date();
        let key = format!("{:04}-{:02}-{:02}", date.year, date.month, date.day);
        for todo in &mut m.todos.items {
            todo.date = key.clone();
        }
        m.native_state["title"] = json!("City Lights");
        m.native_state["canSeek"] = json!(true);
        m.native_state["widgetData"]["weather-a4"]["hourlyTemperature"] = json!([
            {"hour":"12","value":12.}, {"hour":"13","value":13.}, {"hour":"14","value":13.5},
            {"hour":"15","value":15.}, {"hour":"16","value":16.}, {"hour":"17","value":16.5}, {"hour":"18","value":18.}
        ]);
        for (index, code) in [2, 1, 0, 1, 3, 61, 61].into_iter().enumerate() {
            m.native_state["widgetData"]["weather-a4"]["hourlyTemperature"][index]["code"] = json!(code);
        }
        m.native_state["systemMetrics"]["batteryHistory"] = json!([62,58,56,52,46,42,39,35,34,43,64,80,94,98,97,96,94,91,88,84,80,77,76,84]);
        m.native_state["widgetData"]["storage"] = json!({"free":212e9,"total":512e9,"drive":"C:"});
        m.native_state["widgetData"]["worldClock"] = json!({"clocks":[
            {"city":"北京","clock":"09:41"},{"city":"纽约","clock":"20:41"},{"city":"伦敦","clock":"01:41"},{"city":"东京","clock":"10:41"}
        ]});
        m.native_state["screenTime"]["week"] = json!([1500e3, 4800e3, 3600e3, 3800e3, 4600e3, 1800e3, 2200e3]);
        m.native_state["systemMetrics"]["wirelessDevices"] = json!([
            {"id":"headphones","name":"AirPods Pro","kind":"headphones","connected":true,"batteryPercent":82},
            {"id":"mouse","name":"Magic Mouse","kind":"mouse","connected":true,"batteryPercent":35},
            {"id":"keyboard","name":"妙控键盘","kind":"keyboard","connected":true,"batteryPercent":91}
        ]);
        let mut chart = allegro::telemetry::ProTelemetry::new();
        for sample in [22., 29., 24., 34., 51., 46., 43., 32., 35., 52., 40., 28., 34., 24.] {
            chart.cpu_history.push(sample);
        }
        for sample in [12., 18., 15., 16., 22., 17., 15., 11., 15., 19., 22., 19., 23., 28.] {
            chart.gpu_history.push(sample);
        }
        for kind in WKind::ALL {
            let key = serde_json::to_value(kind).unwrap();
            let key = key.as_str().unwrap();
            let sizes = if kind == WKind::Clock { vec![WSize::Small, WSize::Medium] } else { vec![kind.default_size()] };
            for size in sizes {
                let size = if size == WSize::Small { "small" } else { "medium" };
                for material in ["solidDark", "solidLight"] {
                    let id = if kind == WKind::Weather { "weather-a4" } else { key };
                    let config = match kind {
                        WKind::Note => json!({"text":"周四前把小组件规范定稿，并同步给设计与开发。下午三点前发到群里。 #小组件 #规范 #待办"}),
                        WKind::Schedule => json!({"title":"设计评审","deadline":format!("{} 19:30", crate::desktop_cards::date().year.to_string()+"-12-06"),"caption":"会前提醒 15 分钟"}),
                        WKind::Anniversary => json!({"date":format!("{}-12-29", crate::desktop_cards::date().year),"caption":"在一起"}),
                        WKind::Quote => json!({"text":"把复杂留给自己，把简单交给时间。"}),
                        WKind::Weather => json!({"city":"上海"}),
                        _ => json!({}),
                    };
                    let mut card = placement(id, key, size, material, config);
                    card.opacity = 1.0;
                    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, &format!("macos27-{key}-{size}-{material}.png"), &card, None, 0., Some(&chart)));
                    if std::env::var_os("DOTISLE_WIDGET_SIZES").is_some() && card.size == kind.default_size() {
                        for preset in WSize::ALL {
                            let mut sample = card.clone();
                            sample.size = preset;
                            capture_one(&mut m, &mut text, &mut gpu, &out, &format!("grid-{key}-{preset:?}-{material}.png"), &sample, None, 0., Some(&chart));
                        }
                    }
                }
            }
        }
        std::fs::write(out.join("macos27-manifest.json"), serde_json::to_vec_pretty(&manifest).unwrap()).unwrap();
        m.native_state = base_state.clone();
        m.todos.items = saved_todos.clone();
        manifest.clear();
    }
    let clock = placement("clock-a4", "analogClock", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-analogClock-medium-solidDark.png", &clock, None, 0., None));
    let clock_small = placement("clock-small", "analogClock", "small", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-analogClock-small-solidDark.png", &clock_small, None, 0., None));
    let rings = placement("rings-a4", "activityRings", "small", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-activityRings-small-solidDark.png", &rings, None, 0., None));
    let music = placement("music-a4", "music", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-music-medium-solidDark.png", &music, None, 0., None));
    let weather = placement("weather-a4", "weather", "medium", "lumen", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-weather-medium-lumen.png", &weather, None, 0., None));
    let folder = placement("folder-a4", "appFolder", "small", "lumen", json!({"caption": "9"}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-appFolder-small-lumen.png", &folder, None, 0., None));
            let system = placement("system-a4", "systemPro", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-systemPro-medium-solidDark.png", &system, None, 0., Some(&pro)));
    let todos = placement("todos-a4", "todos", "medium", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "reference-todos-medium-solidLight.png", &todos, None, 0., None));

    // 2× per-card sources at the exact reference bounds (352/736 × 352 px). Reference crops are
    // normalized and stacked outside the repository; this stays a production-renderer capture.
    let aligned_bg = aligned_wallpaper();
    let folder_aligned = placement("folder-a4", "appFolder", "small", "lumen", json!({"caption": "9"}));
    let photo_aligned = placement("photo-a4", "photoFrame", "small", "acrylic", json!({"caption": "海平面的暮色 · 12.01"}));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-clock-small.png", &clock_small, &aligned_bg, None, None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-rings-small.png", &rings, &aligned_bg, None, None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-music-medium.png", &music, &aligned_bg, None, None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-weather-medium.png", &weather, &aligned_bg, None, None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-folder-small.png", &folder_aligned, &aligned_bg, None, None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-photo-small.png", &photo_aligned, &aligned_bg, photo_asset.as_ref(), None, None));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-performance-medium.png", &system, &aligned_bg, None, None, Some(&pro)));
    manifest.push(capture_aligned_2x(&mut m, &mut text, &mut gpu, &out, "align2x-todos-medium.png", &todos, &aligned_bg, None, Some((0, 3)), None));

    // Four optical material states on the same analog clock face, over the same synthetic
    // wallpaper crop so Lumen/Acrylic transparency can be compared; the manifest labels it.
    for mat in ["lumen", "acrylic", "solidDark", "solidLight"] {
        let p = placement("clock-mat", "analogClock", "medium", mat, json!({}));
        let file = format!("material-{mat}-analogClock-medium.png");
        manifest.push(capture_wallpaper_one(&mut m, &mut text, &mut gpu, &out, &file, &p, &wallpaper));
    }

    // Smart Stack: depth layers, right-edge page capsule, two active pages.
    for page in 0..2usize {
        let p = placement("weather-a4", "weather", "medium", "acrylic", json!({}));
        let file = format!("smartStack-weather-page{page}-medium.png");
        manifest.push(capture_stack_one(&mut m, &mut text, &mut gpu, &out, &file, &p, page, 3));
    }
    let stack_todos = placement("todos-a4", "todos", "medium", "solidLight", json!({}));
    manifest.push(capture_stack_one(&mut m, &mut text, &mut gpu, &out, "smartStack-todos-page0-medium.png", &stack_todos, 0, 3));

    // Long Chinese strings, clipping and truncation.
    m.todos.items = serde_json::from_value(long_todos.clone()).unwrap();
    let long_todo = placement("todos-long", "todos", "medium", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "long-todos-medium-solidLight.png", &long_todo, None, 0., None));
    m.todos.items = saved_todos.clone();
    m.native_state["title"] = json!("这是一个特别特别长的歌曲名称用来验证中文字符在组件标题中的截断与溢出行为");
    m.native_state["artist"] = json!("一位名字也非常长的独立音乐人组合");
    let long_music = placement("music-long", "music", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "long-music-medium-solidDark.png", &long_music, None, 0., None));
    m.native_state = base_state.clone();
    m.native_state["widgetData"]["weather-a4"]["city"] = json!("上海市浦东新区陆家嘴街道");
    let long_weather = placement("weather-a4", "weather", "medium", "lumen", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "long-weather-medium-lumen.png", &long_weather, None, 0., None));

    // Missing data / empty states: never fabricate metrics.
    let saved_artwork = m.artwork.take();
    m.native_state = json!({"systemMetrics": {}, "widgetData": {}});
    m.todos.items.clear();
    let empty_weather = placement("weather-empty", "weather", "medium", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-weather-medium-solidLight.png", &empty_weather, None, 0., None));
    let empty_weather_dark = placement("weather-empty", "weather", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-weather-medium-solidDark.png", &empty_weather_dark, None, 0., None));
    let empty_rings = placement("rings-empty", "activityRings", "small", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-activityRings-small-solidLight.png", &empty_rings, None, 0., None));
    let empty_system = placement("system-empty", "systemPro", "medium", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-systemPro-medium-solidLight.png", &empty_system, None, 0., None));
    let empty_system_dark = placement("system-empty", "systemPro", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-systemPro-medium-solidDark.png", &empty_system_dark, None, 0., None));
    let empty_music = placement("music-empty", "music", "medium", "solidLight", json!({}));
    let mut empty_music_entry = capture_one(&mut m, &mut text, &mut gpu, &out, "empty-music-medium-solidLight.png", &empty_music, None, 0., None);
    empty_music_entry["note"] = json!("no track and no artwork; real missing-data fallback");
    manifest.push(empty_music_entry);
    let empty_music_dark = placement("music-empty", "music", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-music-medium-solidDark.png", &empty_music_dark, None, 0., None));
    let empty_todos = placement("todos-empty", "todos", "medium", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-todos-medium-solidLight.png", &empty_todos, None, 0., None));
    let empty_todos_dark = placement("todos-empty", "todos", "medium", "solidDark", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-todos-medium-solidDark.png", &empty_todos_dark, None, 0., None));
    let empty_photo = placement("photo-empty", "photoFrame", "small", "solidLight", json!({}));
    manifest.push(capture_one(&mut m, &mut text, &mut gpu, &out, "empty-photoFrame-small-solidLight.png", &empty_photo, None, 0., None));

    // Missing artwork only: real track metadata stays visible, placeholder cover is clearly labelled.
    m.native_state = base_state.clone();
    m.artwork = None;
    let fallback_music = placement("music-fallback", "music", "medium", "solidDark", json!({}));
    let mut fallback_music_entry = capture_one(&mut m, &mut text, &mut gpu, &out, "fallback-music-medium-missing-artwork.png", &fallback_music, None, 0., None);
    fallback_music_entry["note"] = json!("missing artwork only; track title/artist/position are real");
    manifest.push(fallback_music_entry);

    // Full bento stage at 1168×400 (16 DIP outer margin): 176/368 DIP cards, 16 DIP gutters,
    // 24 DIP radius, laid out like the reference two-row bento board.
    m.native_state = base_state;
    m.todos.items = saved_todos;
    m.artwork = saved_artwork;
    let stage_cards: Vec<(WPlacement, f64, f64)> = vec![
        (placement("stage-clock", "analogClock", "small", "solidDark", json!({})), 16., 16.),
        (placement("stage-rings", "activityRings", "small", "solidDark", json!({})), 208., 16.),
        (placement("weather-a4", "weather", "medium", "lumen", json!({})), 400., 16.),
        (placement("stage-system", "systemPro", "medium", "solidDark", json!({})), 784., 16.),
        (placement("stage-music", "music", "medium", "solidDark", json!({})), 16., 208.),
        (placement("stage-folder", "appFolder", "small", "lumen", json!({"caption": "9"})), 400., 208.),
        (placement("stage-photo", "photoFrame", "small", "acrylic", json!({"caption": "海平面的暮色 · 12.01"})), 592., 208.),
        (placement("stage-todos", "todos", "medium", "solidLight", json!({})), 784., 208.),
    ];
    let (stage_w, stage_h) = (1168u32, 400u32);
    let mut stage = vello::Scene::new();
    stage.draw_image(
        &vello::peniko::ImageBrush::from(wallpaper.clone()),
        vello::kurbo::Affine::scale_non_uniform(
            stage_w as f64 / wallpaper.width as f64,
            stage_h as f64 / wallpaper.height as f64,
        ),
    );
    for (p, x, y) in &stage_cards {
        m.desktop_widgets.items = vec![p.clone()];
        let (w, h) = p.dimensions();
        let stack_info = if p.kind == WKind::Todos { Some((0, 3)) } else { None };
        let ctx = desktop_cards::AllegroCardContext {
            placement: p,
            width: w,
            height: h,
            pointer: (-1., -1.),
            menu: false,
            scroll: 0.,
            todo_edit: None,
            note_edit: None,
            time: 3.0,
            media_position: Some(42.0),
            wallpaper_crop: Some(&wallpaper),
            wallpaper_luma: Some(0.42),
            dropzone_items: &[],
            photo_image: photo_asset.as_ref(),
            photo_meta: (0, 0),
            app_folder_icons: None,
            pro: Some(&pro),
            stack_info,
            quote_index: 1,
        };
        let view = desktop_cards::render_allegro_card(&mut m, &mut text, &ctx);
        stage.append(&view.scene, Some(vello::kurbo::Affine::translate((*x, *y))));
    }
    gpu.capture(&stage, stage_w, stage_h, &out.join("bento-stage-1168x400.png")).unwrap();
    manifest.push(json!({"file": "bento-stage-1168x400.png", "kind": "composed", "size": "1168x400", "width": stage_w, "height": stage_h, "gap": 16, "radius": 24, "syntheticWallpaper": true}));

    std::fs::write(out.join("a4-manifest.json"), serde_json::to_vec_pretty(&json!({
        "renderer": "dotisle-desktop desktop_cards::render_allegro_card",
        "evidence": "offscreen GPU capture, production card path; no application launch",
        "captures": manifest
    })).unwrap())
    .unwrap();
    eprintln!("A4 evidence: {}", out.display());
}
