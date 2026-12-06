//! Isolated Smart Stack fixture: a private hidden HWND receives target-window
//! messages, the real renderer generates the StackPrev/StackNext hit rectangles,
//! and the shared host routing functions step the stack. A separate test inspects
//! the exact merge/unpack persistence records and replays them into a fresh model.
//!
//! These tests never launch the production Host, never enumerate monitors, never
//! open the real command pipe, and never register a hotkey. The HWND is created
//! hidden and is never shown or activated.

use crate::{
    desktop_cards::{self, AllegroCardContext},
    desktop_host::{
        apply_stack_action, hit_entry_at, merge_stack_into, translated_hits, unpack_stack_member,
        wheel_route, HitEntry, WheelRoute,
    },
    draw::Text,
    model::{Action, Model},
};
use allegro::{
    canvas::{hit_test, plan_monitor_slots, CanvasSlot, MonitorDesc},
    stack::StackManager,
};
use dotisle_domain::desktop_widgets::Placement;
use serde_json::{json, Value};
use std::{cell::RefCell, collections::HashMap, path::PathBuf};
use windows::{
    core::w,
    Win32::{
        Foundation::{HWND, LPARAM, LRESULT, POINT, RECT, WPARAM},
        Graphics::Gdi::{ClientToScreen, ScreenToClient},
        UI::WindowsAndMessaging::{
            CreateWindowExW, DefWindowProcW, DestroyWindow, DispatchMessageW, GetClientRect,
            IsWindowVisible, PeekMessageW, PostMessageW, RegisterClassW, SetWindowPos,
            TranslateMessage, MSG,
            PM_REMOVE, SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOZORDER, WM_LBUTTONDOWN, WM_LBUTTONUP,
            WM_MOUSEMOVE, WM_MOUSEWHEEL, WNDCLASSW, WS_POPUP, WINDOW_EX_STYLE,
        },
    },
};

#[link(name = "user32")]
extern "system" {
    fn GetDpiForWindow(hwnd: isize) -> u32;
}

struct FixtureState {
    desc: MonitorDesc,
    slots: Vec<CanvasSlot>,
    hits: Vec<HitEntry>,
    stacks: StackManager,
    model: Model,
    scroll: HashMap<String, f64>,
    pointer: (f64, f64),
    scale: f64,
    pressed: Option<Action>,
    transcript: Vec<Value>,
    text: Text,
}

thread_local! {
    static FIXTURE: RefCell<Option<FixtureState>> = RefCell::new(None);
}

fn with_state<T>(f: impl FnOnce(&mut FixtureState) -> T) -> T {
    FIXTURE.with(|cell| f(cell.borrow_mut().as_mut().expect("fixture state")))
}

impl FixtureState {
    fn stack_state(&self) -> Value {
        let st = self.stacks.stacks.values().next();
        json!({
            "stack_id": st.map(|s| s.id.clone()),
            "active_index": st.map(|s| s.active_index),
            "members": st.map(|s| s.members.clone()),
        })
    }

    fn record(&mut self, message: &str, extra: Value) {
        let pointer = [self.pointer.0, self.pointer.1];
        let stack = self.stack_state();
        let scroll = self.scroll.clone();
        let mut entry = json!({
            "message": message,
            "pointer_dip": pointer,
            "stack": stack,
            "scroll": scroll,
        });
        if let Value::Object(extra) = extra {
            if let Some(map) = entry.as_object_mut() {
                map.extend(extra);
            }
        }
        self.transcript.push(entry);
    }
}

fn qa_placements(scale: f64) -> Vec<Placement> {
    let x = (24.0 * scale).round() as i32;
    let y = (24.0 * scale).round() as i32;
    serde_json::from_value(json!([
        {
            "id": "qa-todos",
            "kind": "todos",
            "size": "medium",
            "style": "original",
            "material": "solidLight",
            "x": x,
            "y": y,
            "stackId": "stack-qa",
            "stackOrder": 0
        },
        {
            "id": "qa-weather",
            "kind": "weather",
            "size": "medium",
            "style": "original",
            "material": "lumen",
            "x": x,
            "y": y,
            "stackId": "stack-qa",
            "stackOrder": 1
        }
    ]))
    .expect("qa placements")
}

fn qa_todos() -> Value {
    json!([
        {"id":"t1","title":"第一件事","content":"","date":"2026-11-25","time":"09:00","daily":false,"color":"#F3D79B","completed":false},
        {"id":"t2","title":"第二件事","content":"","date":"2026-11-25","time":"10:00","daily":false,"color":"#57BFFF","completed":false},
        {"id":"t3","title":"第三件事","content":"","date":"2026-11-25","time":"11:00","daily":false,"color":"#9A8BEB","completed":false},
        {"id":"t4","title":"第四件事","content":"","date":"2026-11-25","time":"12:00","daily":false,"color":"#34C77B","completed":false},
        {"id":"t5","title":"第五件事","content":"","date":"2026-11-25","time":"13:00","daily":false,"color":"#FF9EAD","completed":false}
    ])
}

fn fill_slots_and_hits(state: &mut FixtureState) {
    let desc = state.desc.clone();
    state.slots = plan_monitor_slots(
        &desc,
        std::slice::from_ref(&desc),
        &state.model.desktop_widgets.items,
        &state.stacks,
    );
    assert_eq!(state.slots.len(), 1, "one active stack slot");
    let slot = state.slots[0].clone();
    let placement = state.model.desktop_widgets.items[slot.placement_index].clone();
    let ctx = AllegroCardContext {
        placement: &placement,
        width: slot.rect.w,
        height: slot.rect.h,
        pointer: (-1., -1.),
        menu: false,
        scroll: 0.,
        todo_edit: None,
        note_edit: None,
        time: 0.,
        media_position: None,
        wallpaper_crop: None,
        wallpaper_luma: Some(0.92),
        dropzone_items: &[],
        photo_image: None,
        photo_meta: (0, 0),
        app_folder_icons: None,
        pro: None,
        stack_info: slot.stack_info,
        quote_index: 0,
    };
    let view = desktop_cards::render_allegro_card(&state.model, &mut state.text, &ctx);
    let stack_hits: Vec<String> = view
        .hits
        .iter()
        .filter(|h| matches!(h.action, Action::StackNext(_) | Action::StackPrev(_)))
        .map(|h| h.label.clone())
        .collect();
    assert_eq!(
        stack_hits.len(),
        2,
        "renderer must produce both stack pill hits: {stack_hits:?}"
    );
    state.hits = translated_hits(&view, slot.rect, &placement.id);
    for h in &state.hits {
        assert!(
            h.rect.x0 >= slot.rect.x - 0.01
                && h.rect.y0 >= slot.rect.y - 0.01
                && h.rect.x1 <= slot.rect.right() + 0.01
                && h.rect.y1 <= slot.rect.bottom() + 0.01,
            "renderer hit {} leaves slot: {:?}",
            h.label,
            h.rect
        );
    }
    state.record(
        "refresh",
        json!({
            "active": placement.id,
            "slot_dip": [slot.rect.x, slot.rect.y, slot.rect.w, slot.rect.h],
            "stack_info": slot.stack_info,
            "renderer_stack_hits": stack_hits,
            "hit_count": state.hits.len(),
        }),
    );
}

fn build_fixture(scale: f64, desc: MonitorDesc) -> FixtureState {
    let mut model = Model::fixture();
    assert!(model.demo, "fixture model must use the demo-local sink");
    model.desktop_widgets.items = qa_placements(scale);
    model.todos.items = serde_json::from_value(qa_todos()).expect("qa todos");
    let mut stacks = StackManager::new();
    stacks.sync_from_placements(&model.desktop_widgets.items);
    let mut state = FixtureState {
        desc,
        slots: Vec::new(),
        hits: Vec::new(),
        stacks,
        model,
        scroll: HashMap::new(),
        pointer: (0., 0.),
        scale,
        pressed: None,
        transcript: Vec::new(),
        text: Text::new_lazy_japanese(),
    };
    fill_slots_and_hits(&mut state);
    state
}

fn hit_center(state: &FixtureState, next: bool) -> (f64, f64) {
    let wanted = |a: &Action| match (a, next) {
        (Action::StackNext(_), true) | (Action::StackPrev(_), false) => true,
        _ => false,
    };
    let hit = state
        .hits
        .iter()
        .find(|h| wanted(&h.action))
        .expect("stack hit generated by renderer");
    (hit.rect.center().x, hit.rect.center().y)
}

fn active_index() -> Option<usize> {
    with_state(|s| s.stacks.stacks.values().next().map(|st| st.active_index))
}

fn evidence_dir() -> PathBuf {
    std::env::var("DOTISLE_A4_NATIVE_EVIDENCE")
        .map(PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir().join("dotisle-native-stack-fixture"))
}

fn write_evidence(name: &str, value: &Value) {
    let dir = evidence_dir();
    std::fs::create_dir_all(&dir).expect("create evidence dir");
    let path = dir.join(name);
    std::fs::write(&path, serde_json::to_vec_pretty(value).expect("serialize evidence"))
        .expect("write evidence");
    eprintln!("native fixture evidence: {}", path.display());
}

unsafe fn create_fixture_window() -> (HWND, u32, f64, RECT) {
    let class = WNDCLASSW {
        lpfnWndProc: Some(fixture_wndproc),
        lpszClassName: w!("DotIsle.A4.NativeStackFixture.v1"),
        ..Default::default()
    };
    let _ = RegisterClassW(&class);
    let hwnd = CreateWindowExW(
        WINDOW_EX_STYLE(0),
        class.lpszClassName,
        w!("DotIsle A4 native stack fixture"),
        WS_POPUP,
        0,
        0,
        600,
        400,
        None,
        None,
        None,
        None,
    )
    .expect("create hidden fixture HWND");
    let dpi = GetDpiForWindow(hwnd.0 as isize).max(96);
    let scale = dpi as f64 / 96.0;
    let width = (420.0 * scale).round() as i32;
    let height = (240.0 * scale).round() as i32;
    let _ = SetWindowPos(
        hwnd,
        None,
        0,
        0,
        width,
        height,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
    );
    let mut rect = RECT::default();
    GetClientRect(hwnd, &mut rect).expect("client rect");
    (hwnd, dpi, scale, rect)
}

unsafe fn pump(hwnd: HWND) {
    let mut msg = MSG::default();
    while PeekMessageW(&mut msg, Some(hwnd), 0, 0, PM_REMOVE).as_bool() {
        let _ = TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

unsafe fn post(hwnd: HWND, message: u32, wparam: usize, lparam: isize) {
    PostMessageW(Some(hwnd), message, WPARAM(wparam), LPARAM(lparam)).expect("post message");
    pump(hwnd);
}

fn lparam_xy(x: i32, y: i32) -> isize {
    (((y as u16 as u32) << 16) | (x as u16 as u32)) as isize
}

unsafe fn post_move(hwnd: HWND, scale: f64, pt: (f64, f64)) {
    let x = (pt.0 * scale).round() as i32;
    let y = (pt.1 * scale).round() as i32;
    post(hwnd, WM_MOUSEMOVE, 0, lparam_xy(x, y));
}

unsafe fn post_click(hwnd: HWND, scale: f64, pt: (f64, f64)) {
    post_move(hwnd, scale, pt);
    let x = (pt.0 * scale).round() as i32;
    let y = (pt.1 * scale).round() as i32;
    post(hwnd, WM_LBUTTONDOWN, 1, lparam_xy(x, y));
    post(hwnd, WM_LBUTTONUP, 0, lparam_xy(x, y));
}

unsafe fn post_wheel(hwnd: HWND, scale: f64, pt: (f64, f64), delta: i16) {
    let mut screen = POINT {
        x: (pt.0 * scale).round() as i32,
        y: (pt.1 * scale).round() as i32,
    };
    let _ = ClientToScreen(hwnd, &mut screen);
    let wparam = ((delta as u16 as usize) << 16) & 0xffff_0000;
    post(
        hwnd,
        WM_MOUSEWHEEL,
        wparam,
        lparam_xy(screen.x, screen.y),
    );
}

fn client_xy(lparam: LPARAM) -> (i32, i32) {
    let v = lparam.0 as u32;
    (
        (v & 0xffff) as u16 as i16 as i32,
        ((v >> 16) & 0xffff) as u16 as i16 as i32,
    )
}

unsafe extern "system" fn fixture_wndproc(
    hwnd: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    match message {
        WM_MOUSEMOVE | WM_LBUTTONDOWN | WM_LBUTTONUP => {
            let (x, y) = client_xy(lparam);
            FIXTURE.with(|cell| {
                let mut guard = cell.borrow_mut();
                let Some(state) = guard.as_mut() else { return };
                state.pointer = (x as f64 / state.scale, y as f64 / state.scale);
                match message {
                    WM_LBUTTONDOWN => {
                        let inside_slot = hit_test(&state.slots, state.pointer).is_some();
                        let hit = hit_entry_at(&state.hits, state.pointer);
                        state.pressed = if inside_slot {
                            hit.map(|(_, action)| action)
                        } else {
                            None
                        };
                        let pressed = state.pressed.as_ref().map(|action| format!("{action:?}"));
                        state.record(
                            "WM_LBUTTONDOWN",
                            json!({"inside_slot": inside_slot, "pressed": pressed}),
                        );
                    }
                    WM_LBUTTONUP => {
                        let action = state.pressed.take();
                        let mut stepped = false;
                        if let Some(action) = &action {
                            stepped = apply_stack_action(action, &mut state.stacks, 0.0);
                        }
                        let label = action.as_ref().map(|action| format!("{action:?}"));
                        state.record(
                            "WM_LBUTTONUP",
                            json!({"action": label, "stepped": stepped}),
                        );
                    }
                    _ => state.record("WM_MOUSEMOVE", json!({})),
                }
            });
            LRESULT(0)
        }
        WM_MOUSEWHEEL => {
            let (sx, sy) = client_xy(lparam);
            let mut point = POINT { x: sx, y: sy };
            let _ = ScreenToClient(hwnd, &mut point);
            let delta = (((wparam.0 >> 16) & 0xffff) as u16 as i16) as f64;
            FIXTURE.with(|cell| {
                let mut guard = cell.borrow_mut();
                let Some(state) = guard.as_mut() else { return };
                state.pointer = (
                    point.x as f64 / state.scale,
                    point.y as f64 / state.scale,
                );
                let dy = delta / 120.0 * 32.0;
                let route = wheel_route(
                    &state.slots,
                    &state.model.desktop_widgets.items,
                    state.model.todos.items.len(),
                    state.pointer,
                    dy,
                );
                let (kind, id) = match &route {
                    WheelRoute::StackStep { widget_id, step } => {
                        state.stacks.step_by_member(widget_id, *step, 0.0);
                        ("stack_step", Some(widget_id.clone()))
                    }
                    WheelRoute::TodoScroll {
                        widget_id,
                        max,
                        dy,
                    } => {
                        let cur = state.scroll.entry(widget_id.clone()).or_insert(0.0);
                        *cur = (*cur - *dy).clamp(0.0, *max);
                        ("todo_scroll", Some(widget_id.clone()))
                    }
                    WheelRoute::Ignore => ("ignore", None),
                };
                state.record(
                    "WM_MOUSEWHEEL",
                    json!({"delta": delta, "dy": dy, "route": kind, "route_id": id}),
                );
            });
            LRESULT(0)
        }
        _ => DefWindowProcW(hwnd, message, wparam, lparam),
    }
}

#[test]
#[ignore = "private hidden HWND; target-HWND messages only, no hardware input"]
fn native_stack_private_hwnd_routes_real_hits_and_wheel() {
    let (hwnd, dpi, scale, rect) = unsafe { create_fixture_window() };
    assert!(
        !unsafe { IsWindowVisible(hwnd).as_bool() },
        "fixture HWND must never be shown"
    );
    let desc = MonitorDesc {
        key: "native-stack-fixture".into(),
        primary: true,
        screen: (0, 0, rect.right, rect.bottom),
        phys_x: 0,
        phys_y: 0,
        phys_w: rect.right as u32,
        phys_h: rect.bottom as u32,
        scale,
    };
    let state = build_fixture(scale, desc);
    assert_eq!(
        state.stacks.status_of("qa-todos"),
        Some((0, 2, true)),
        "stack starts on the first todo page"
    );
    FIXTURE.with(|cell| *cell.borrow_mut() = Some(state));
    with_state(|s| {
        s.record(
            "fixture_window",
            json!({
                "dpi": dpi,
                "scale": scale,
                "client_physical": [rect.right, rect.bottom],
                "visible": false,
                "input": "PostMessageW WM_MOUSEMOVE/WM_LBUTTONDOWN/WM_LBUTTONUP/WM_MOUSEWHEEL to the private HWND, dispatched by its WndProc",
            }),
        )
    });

    let next = with_state(|s| hit_center(s, true));
    unsafe { post_click(hwnd, scale, next) };
    assert_eq!(
        with_state(|s| s.stacks.status_of("qa-weather")),
        Some((1, 2, true)),
        "WM_LBUTTONDOWN/UP on the renderer-generated StackNext half steps to page 2"
    );
    with_state(fill_slots_and_hits);

    let prev = with_state(|s| hit_center(s, false));
    unsafe { post_click(hwnd, scale, prev) };
    assert_eq!(
        with_state(|s| s.stacks.status_of("qa-todos")),
        Some((0, 2, true)),
        "WM_LBUTTONDOWN/UP on the renderer-generated StackPrev half steps back to page 1"
    );
    with_state(fill_slots_and_hits);

    let header = with_state(|s| {
        (
            s.slots[0].rect.x + 40.,
            s.slots[0].rect.y + 16.,
        )
    });
    unsafe { post_wheel(hwnd, scale, header, -120) };
    assert_eq!(
        active_index(),
        Some(1),
        "wheel down over the stack header steps to the next page"
    );
    with_state(fill_slots_and_hits);

    let weather_body = with_state(|s| {
        (
            s.slots[0].rect.x + s.slots[0].rect.w * 0.5,
            s.slots[0].rect.y + 90.,
        )
    });
    unsafe { post_wheel(hwnd, scale, weather_body, -120) };
    assert_eq!(
        active_index(),
        Some(0),
        "wheel over a non-todo stacked body steps pages (wraps to the todos page)"
    );
    with_state(fill_slots_and_hits);

    let todos_body = with_state(|s| {
        (
            s.slots[0].rect.x + s.slots[0].rect.w * 0.5,
            s.slots[0].rect.y + 90.,
        )
    });
    unsafe { post_wheel(hwnd, scale, todos_body, -120) };
    assert_eq!(
        active_index(),
        Some(0),
        "wheel over the todos body must not change stack page"
    );
    let scroll = with_state(|s| s.scroll.get("qa-todos").copied().unwrap_or(0.0));
    assert!(
        scroll > 0.0,
        "wheel over the todos body scrolls rows instead of stepping pages"
    );

    let header = with_state(|s| {
        (
            s.slots[0].rect.x + 40.,
            s.slots[0].rect.y + 16.,
        )
    });
    unsafe { post_wheel(hwnd, scale, header, 120) };
    assert_eq!(
        active_index(),
        Some(1),
        "wheel up over the todos header steps to the previous page"
    );
    with_state(fill_slots_and_hits);

    let header = with_state(|s| {
        (
            s.slots[0].rect.x + 40.,
            s.slots[0].rect.y + 16.,
        )
    });
    unsafe { post_wheel(hwnd, scale, header, -120) };
    assert_eq!(
        active_index(),
        Some(0),
        "wheel down over the weather header wraps to the todos page"
    );

    let report = with_state(|s| {
        json!({
            "fixture": "private hidden HWND, target-HWND messages only",
            "dpi": dpi,
            "scale": scale,
            "client_physical": [rect.right, rect.bottom],
            "window_visible": false,
            "activation": "none; window never shown or focused",
            "input_exercised": [
                "WM_MOUSEMOVE",
                "WM_LBUTTONDOWN",
                "WM_LBUTTONUP",
                "WM_MOUSEWHEEL"
            ],
            "input_not_exercised": [
                "hardware mouse input",
                "winit WindowEvent translation",
                "Host::event dispatch",
                "pointer capture / drag arming",
                "Win32 SetWindowRgn input regions"
            ],
            "hits": s.hits.iter().map(|h| json!({
                "label": h.label,
                "action": format!("{:?}", h.action),
                "rect_dip": [h.rect.x0, h.rect.y0, h.rect.x1, h.rect.y1],
            })).collect::<Vec<_>>(),
            "transcript": s.transcript,
            "final_stack": s.stack_state(),
            "final_scroll": s.scroll,
        })
    });
    write_evidence("native-fixture-transcript.json", &report);

    unsafe {
        let _ = DestroyWindow(hwnd);
    }
    FIXTURE.with(|cell| *cell.borrow_mut() = None);
}

#[test]
#[ignore = "private model-local records; no named pipe and no Host"]
fn native_stack_merge_unpack_records_replay_and_restart() {
    let placements: Vec<Placement> = serde_json::from_value(json!([
        {"id":"qa-todos","kind":"todos","size":"medium","style":"original","material":"solidLight","x":120,"y":140},
        {"id":"qa-weather","kind":"weather","size":"medium","style":"original","material":"lumen","x":120,"y":140}
    ]))
    .expect("merge placements");
    let mut model = Model::fixture();
    model.desktop_widgets.items = placements.clone();
    let mut stacks = StackManager::new();
    stacks.sync_from_placements(&model.desktop_widgets.items);
    assert!(stacks.stacks.is_empty());

    let base = model.desktop_widgets.items[0].clone();
    merge_stack_into(&mut model, &mut stacks, &base, "qa-weather");
    let merge_records = model.take_demo_commands();
    assert_eq!(merge_records.len(), 2, "merge emits one record per member");
    let mut merge_pairs: Vec<(String, String, u64)> = merge_records
        .iter()
        .map(|(command, value)| {
            assert_eq!(command, "widgetUpdate");
            (
                value["id"].as_str().expect("id").to_string(),
                value["stackId"].as_str().expect("stackId").to_string(),
                value["stackOrder"].as_u64().expect("stackOrder"),
            )
        })
        .collect();
    merge_pairs.sort_by_key(|(_, _, order)| *order);
    assert_eq!(merge_pairs[0].0, "qa-todos");
    assert_eq!(merge_pairs[1].0, "qa-weather");
    assert_eq!(merge_pairs[0].2, 0);
    assert_eq!(merge_pairs[1].2, 1);
    assert!(!merge_pairs[0].1.is_empty());
    assert_eq!(merge_pairs[0].1, merge_pairs[1].1);
    for (_, value) in &merge_records {
        assert_eq!(value["x"].as_i64(), Some(120));
        assert_eq!(value["y"].as_i64(), Some(140));
    }

    let mut replayed = Model::fixture();
    replayed.desktop_widgets.items = placements.clone();
    assert!(replayed.replay_demo_commands(merge_records.clone()));
    let mut restarted = StackManager::new();
    restarted.sync_from_placements(&replayed.desktop_widgets.items);
    assert_eq!(
        restarted.status_of("qa-todos"),
        Some((0, 2, true)),
        "replayed merge records rebuild the same active group after restart"
    );
    assert_eq!(restarted.status_of("qa-weather"), Some((0, 2, false)));
    let restart_active = restarted.stacks.values().next().map(|s| s.active_index);
    let restart_members = restarted.stacks.values().next().map(|s| s.members.clone());

    // Merge leaves the dragged member (qa-weather) active; two manual steps end
    // with qa-weather active again so the transient page can differ from restart.
    assert!(stacks.step_by_member("qa-todos", 1, 10.0));
    assert!(stacks.step_by_member("qa-todos", 1, 10.0));
    assert!(stacks.status_of("qa-weather").is_some_and(|(_, _, active)| active));
    let transient_active = stacks.stacks.values().next().map(|s| s.active_index);
    assert_eq!(transient_active, Some(1));
    let mut restarted_after_step = StackManager::new();
    restarted_after_step.sync_from_placements(&replayed.desktop_widgets.items);
    assert_eq!(
        restarted_after_step.status_of("qa-todos"),
        Some((0, 2, true)),
        "transient active page resets to 0 after restart"
    );

    unpack_stack_member(&mut replayed, &mut restarted, "qa-todos");
    let unpack_records = replayed.take_demo_commands();
    assert_eq!(unpack_records.len(), 2, "unpack clears both members");
    for (command, value) in &unpack_records {
        assert_eq!(command, "widgetUpdate");
        assert_eq!(value["stackId"].as_str(), Some(""));
        assert_eq!(value["stackOrder"].as_u64(), Some(0));
    }
    let todo_record = unpack_records
        .iter()
        .find(|(_, value)| value["id"] == "qa-todos")
        .map(|(_, value)| value.clone())
        .expect("qa-todos unpack record");
    assert_eq!(todo_record["x"].as_i64(), Some(156));
    assert_eq!(todo_record["y"].as_i64(), Some(176));
    let weather_record = unpack_records
        .iter()
        .find(|(_, value)| value["id"] == "qa-weather")
        .map(|(_, value)| value.clone())
        .expect("qa-weather unpack record");
    assert!(weather_record.get("x").is_none());
    assert!(weather_record.get("y").is_none());

    assert!(replayed.replay_demo_commands(unpack_records.clone()));
    assert_eq!(replayed.desktop_widgets.items[0].x, 156);
    assert_eq!(replayed.desktop_widgets.items[0].y, 176);
    assert!(replayed
        .desktop_widgets
        .items
        .iter()
        .all(|p| p.stack_id.is_empty()));
    let mut after_unpack = StackManager::new();
    after_unpack.sync_from_placements(&replayed.desktop_widgets.items);
    assert!(after_unpack.stacks.is_empty());
    assert!(after_unpack.status_of("qa-todos").is_none());

    write_evidence(
        "merge-unpack-records.json",
        &json!({
            "fixture": "model-local demo sink; no named pipe, no Host",
            "merge_records": merge_records,
            "merge_replay": {
                "active_index_after_restart": restart_active,
                "members": restart_members,
            },
            "transient_before_restart": {
                "active_index": transient_active,
            },
            "restart_after_step": {
                "active_index": restarted_after_step.stacks.values().next().map(|s| s.active_index),
            },
            "unpack_records": unpack_records,
            "after_unpack": {
                "stack_groups": after_unpack.stacks.len(),
                "qa_todos": {"x": 156, "y": 176, "stack_id": ""},
                "qa_weather": {"x": 120, "y": 140, "stack_id": ""},
            }
        }),
    );
}