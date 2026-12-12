//! Allegro 单显示器全屏合批透明画布引擎：
//! 每台活跃显示器仅维护 1 个透明置底无边框窗口与 1 份 `Surface` SwapChain，
//! 配合动态 `SetWindowRgn` 精确点击穿透与全屏游戏自动休眠，实现高刷新合批渲染与极低资源占用。
use crate::{
    desktop_cards::{self, AllegroCardContext},
    draw::{rect, Text},
    gpu::Gpu,
    model::{Action, Model},
    platform,
    views::{TodoEdit, TodoField},
};
use allegro::{
    canvas::{drag_monitor, dragged_rect, hit_test, plan_monitor_slots, union_input_rects, CanvasSlot, MonitorDesc},
    efficiency::{
        resolve_dropped_launcher, toggle_note_checkbox, DropzoneStore, NoteEdit,
        PhotoFrameState,
    },
    snap::{
        auto_pack_grid, compute_grid, paint_edit_grid, paint_guides, snap_drag, snap_rect_to_grid,
        snap_resize, Rect2D, SnapConfig, SnapGuide, SnapPeer,
    },
    stack::{ContextSignals, StackManager},
    telemetry::ProTelemetry,
    theme::{self as allegro_theme, WidgetMaterial},
    wallpaper::AsyncWallpaperCache,
};
use dotisle_domain::desktop_widgets::{DisplayPosition, Kind};
use serde_json::{json, Value};
use std::{
    collections::HashMap,
    sync::Arc,
    time::{Duration, Instant},
};
use vello::{
    kurbo::{Affine, Rect},
    Scene,
};
use winit::{
    dpi::{LogicalPosition, PhysicalPosition, PhysicalSize},
    event::{ElementState, Ime, MouseButton, MouseScrollDelta, WindowEvent},
    event_loop::ActiveEventLoop,
    keyboard::{Key, NamedKey},
    platform::windows::WindowAttributesExtWindows,
    window::{CursorIcon, Window, WindowId},
};

const MIN_W: f64 = 160.;
const MIN_H: f64 = 120.;
const MAX_W: f64 = 1200.;
const MAX_H: f64 = 1200.;
const EDGE: f64 = 8.;

/// 单台显示器的合批透明画布容器。
struct MonitorCanvas {
    desc: MonitorDesc,
    window: Arc<Window>,
    surface: dotisle_render::surface::Surface,
    slots: Vec<CanvasSlot>,
    hits: Vec<HitEntry>,
    pointer: (f64, f64),
    hovered_hit: Option<usize>,
    cursor: CursorIcon,
    last_input_rects: Vec<(i32, i32, i32, i32, i32)>,
    last_allow_full: bool,
    dirty: bool,
}

#[derive(Clone, Debug)]
pub(crate) struct HitEntry {
    pub(crate) rect: Rect,
    pub(crate) action: Action,
    #[allow(dead_code)]
    pub(crate) label: String,
    pub(crate) enabled: bool,
    pub(crate) widget_id: String,
}

/// Translate card-local renderer hits into canvas coordinates exactly as the
/// production canvas does. Shared with the private-HWND fixture so the test uses
/// real layout/paint-generated hit rectangles, never injected fake hits.
pub(crate) fn translated_hits(
    view: &crate::views::View,
    draw_r: Rect2D,
    widget_id: &str,
) -> Vec<HitEntry> {
    view.hits
        .iter()
        .map(|hit| HitEntry {
            rect: rect(
                hit.rect.x0 + draw_r.x,
                hit.rect.y0 + draw_r.y,
                hit.rect.width(),
                hit.rect.height(),
            ),
            action: hit.action.clone(),
            label: hit.label.clone(),
            enabled: hit.enabled,
            widget_id: widget_id.to_string(),
        })
        .collect()
}

/// Reverse-order enabled hit lookup, shared by the production mouse handler and
/// the fixture.
pub(crate) fn hit_entry_at(hits: &[HitEntry], pt: (f64, f64)) -> Option<(String, Action)> {
    hits.iter()
        .rev()
        .find(|h| h.enabled && h.rect.contains(pt))
        .map(|h| (h.widget_id.clone(), h.action.clone()))
}

struct Scrub {
    canvas: WindowId,
    widget: String,
    track: [serde_json::Value; 3],
    rail: Rect,
    duration: f64,
}

fn seek_track(model: &Model) -> [serde_json::Value; 3] {
    ["songId", "title", "artist"].map(|key| model.native_state[key].clone())
}

fn seek_position(rail: Rect, pointer: f64, duration: f64) -> f64 {
    let span = (rail.width() - 20.).max(1.);
    ((pointer - rail.x0 - 10.) / span).clamp(0., 1.) * duration
}

#[test]
fn seek_position_matches_thumb_centers_and_clamps_outside_drag() {
    let rail = rect(116., 90., 336., 24.);
    assert_eq!(seek_position(rail, 0., 180.), 0.);
    assert_eq!(seek_position(rail, 126., 180.), 0.);
    assert_eq!(seek_position(rail, 284., 180.), 90.);
    assert_eq!(seek_position(rail, 442., 180.), 180.);
    assert_eq!(seek_position(rail, 600., 180.), 180.);
}

/// Apply the local stack page actions used by `Host::execute_local_or_forward`.
pub(crate) fn apply_stack_action(action: &Action, stacks: &mut StackManager, now_sec: f64) -> bool {
    match action {
        Action::StackNext(id) => stacks.step_by_member(id, 1, now_sec),
        Action::StackPrev(id) => stacks.step_by_member(id, -1, now_sec),
        _ => false,
    }
}

/// Result of routing a wheel delta at a canvas point. Mirrors `Host::handle_wheel`
/// before it mutates scroll/stack state.
pub(crate) enum WheelRoute {
    StackStep { widget_id: String, step: i32 },
    TodoScroll { widget_id: String, max: f64, dy: f64 },
    Ignore,
}

pub(crate) fn wheel_route(
    slots: &[CanvasSlot],
    placements: &[dotisle_domain::desktop_widgets::Placement],
    todo_count: usize,
    pt: (f64, f64),
    dy: f64,
) -> WheelRoute {
    let Some(si) = hit_test(slots, pt) else {
        return WheelRoute::Ignore;
    };
    let slot = &slots[si];
    let Some(p) = placements.get(slot.placement_index) else {
        return WheelRoute::Ignore;
    };
    let in_header = pt.1 - slot.rect.y <= 34.0;
    let stacked = slot.stack_info.is_some_and(|(_, tot)| tot >= 2);
    if stacked && (p.kind != Kind::Todos || in_header) {
        return WheelRoute::StackStep {
            widget_id: p.id.clone(),
            step: if dy < 0.0 { 1 } else { -1 },
        };
    }
    if p.kind == Kind::Todos {
        let (max, dy) = if slot.rect.w >= 120. && slot.rect.h >= 120. {
            let visible = crate::macos27::todo_rows(slot.rect.w, slot.rect.h);
            (todo_count.saturating_sub(visible) as f64 * crate::macos27::ROW, dy)
        } else {
            (desktop_cards::todo_metrics(slot.rect.w, slot.rect.h, p.size, todo_count).1, dy)
        };
        return WheelRoute::TodoScroll {
            widget_id: p.id.clone(),
            max,
            dy,
        };
    }
    WheelRoute::Ignore
}

/// Emit the merge record set used by the drag-release path, factored so the
/// private fixture can inspect the exact records the host would write.
pub(crate) fn merge_stack_into(
    model: &Model,
    stacks: &mut StackManager,
    base: &dotisle_domain::desktop_widgets::Placement,
    dragged_id: &str,
) {
    let (_sid, updates) = stacks.merge_pair(&base.id, dragged_id, &base.stack_id);
    for (mid, stack_id, order) in updates {
        model.native_command(
            "widgetUpdate",
            json!({
                "id": mid,
                "x": base.x,
                "y": base.y,
                "width": base.width,
                "height": base.height,
                "size": base.size,
                "displayPosition": base.display_position,
                "stackId": stack_id,
                "stackOrder": order,
            }),
        );
    }
}

/// Emit the unpack record set used by `Action::StackUnpack`, factored so the
/// private fixture can inspect the exact records the host would write.
pub(crate) fn unpack_stack_member(model: &mut Model, stacks: &mut StackManager, id: &str) {
    let base = model.desktop_widgets.items.iter().find(|p| p.id == id);
    let offset_x = base.map(|p| p.x.saturating_add(36)).unwrap_or(100);
    let offset_y = base.map(|p| p.y.saturating_add(36)).unwrap_or(100);
    let display_position = base.and_then(|p| p.display_position.clone()).map(|mut p| {
        p.x = p.x.saturating_add(36);
        p.y = p.y.saturating_add(36);
        p
    });
    let updates = stacks.unpack_member(id);
    for (mid, sid, ord) in updates {
        if mid == id {
            model.native_command(
                "widgetUpdate",
                json!({"id": mid, "x": offset_x, "y": offset_y, "displayPosition":display_position,
                    "stackId": sid, "stackOrder": ord}),
            );
        } else {
            model.native_command(
                "widgetUpdate",
                json!({"id": mid, "stackId": sid, "stackOrder": ord}),
            );
        }
    }
}

#[derive(Clone, Copy, Debug, Default)]
struct Edges {
    left: bool,
    right: bool,
    top: bool,
    bottom: bool,
}

impl Edges {
    fn any(self) -> bool {
        self.left || self.right || self.top || self.bottom
    }

    fn icon(self) -> CursorIcon {
        match (self.left, self.right, self.top, self.bottom) {
            (true, _, true, _) => CursorIcon::NwResize,
            (_, true, true, _) => CursorIcon::NeResize,
            (true, _, _, true) => CursorIcon::SwResize,
            (_, true, _, true) => CursorIcon::SeResize,
            (true, _, _, _) => CursorIcon::WResize,
            (_, true, _, _) => CursorIcon::EResize,
            (_, _, true, _) => CursorIcon::NResize,
            (_, _, _, true) => CursorIcon::SResize,
            _ => CursorIcon::Default,
        }
    }
}

#[derive(Clone)]
struct DragState {
    widget_id: String,
    source: WindowId,
    target: String,
    orig_rect: Rect2D,
    start_px: (f64, f64),
    last_px: (f64, f64),
    grip: (f64, f64),
    preview_rect: Rect2D,
    guides: Vec<SnapGuide>,
    stack_target: Option<String>,
    moved: bool,
}

#[derive(Clone)]
struct ResizeState {
    widget_id: String,
    canvas_id: WindowId,
    edges: Edges,
    orig_rect: Rect2D,
    start_cursor: (f64, f64),
    preview_rect: Rect2D,
    guides: Vec<SnapGuide>,
}

fn placement_update(id: &str, monitor: &MonitorDesc, rect: Rect2D) -> Value {
    let (x, y) = (rect.x.round() as i32, rect.y.round() as i32);
    let (px, py) = monitor.physical((x as f64, y as f64));
    json!({"id":id,"x":px.round() as i32,"y":py.round() as i32,
        "displayPosition":DisplayPosition {display:monitor.key.clone(),x,y}})
}

/// 桌面小组件全屏合批宿主的全局状态机。
pub struct Host {
    monitors: Vec<MonitorDesc>,
    canvases: Vec<MonitorCanvas>,
    wallpaper: AsyncWallpaperCache,
    hotkeys: platform::HotkeyListener,
    stacks: StackManager,
    dropzone: DropzoneStore,
    photos: PhotoFrameState,
    app_folder_icons: crate::app_folder_icons::AppFolderIcons,
    telemetry: ProTelemetry,
    edit_mode: bool,
    menu_for: Option<(String, (f64, f64))>,
    scroll_for: HashMap<String, f64>,
    quote_indices: HashMap<String, usize>,
    todo_edit: Option<(String, TodoEdit)>,
    note_edit: Option<NoteEdit>,
    pressed: Option<(WindowId, String, Action)>,
    scrub: Option<Scrub>,
    drag: Option<DragState>,
    resize: Option<ResizeState>,
    last_second: Instant,
    now_sec: f64,
    pub error: Option<String>,
}

impl Default for Host {
    fn default() -> Self {
        Self::new()
    }
}

impl Host {
    pub fn new() -> Self {
        Self {
            monitors: Vec::new(),
            canvases: Vec::new(),
            wallpaper: AsyncWallpaperCache::new(crate::wake),
            hotkeys: platform::HotkeyListener::start(),
            stacks: StackManager::new(),
            dropzone: DropzoneStore::default(),
            photos: PhotoFrameState::with_wake(crate::wake),
            app_folder_icons: crate::app_folder_icons::AppFolderIcons::new(crate::wake),
            telemetry: ProTelemetry::with_wake(crate::wake),
            edit_mode: false,
            menu_for: None,
            scroll_for: HashMap::new(),
            quote_indices: HashMap::new(),
            todo_edit: None,
            note_edit: None,
            pressed: None,
            scrub: None,
            drag: None,
            resize: None,
            last_second: Instant::now() - Duration::from_secs(2),
            now_sec: 0.0,
            error: None,
        }
    }
    /// 同步最新状态、管理每显示器画布生命周期、采集探针与处理全屏游戏休眠。
    pub fn sync(
        &mut self,
        event: &ActiveEventLoop,
        model: &mut Model,
        gpu: &mut Gpu,
        changed: bool,
        moving: bool,
        dt: f64,
        now_sec: f64,
    ) -> bool {
        self.now_sec = now_sec;
        let [edit_presses] = self.hotkeys.take();
        if edit_presses % 2 != 0 {
            self.edit_mode = !self.edit_mode;
            self.menu_for = None;
            for c in &self.canvases {
                platform::set_dashboard_layer(&c.window, self.edit_mode);
                c.window.request_redraw();
            }
        }

        let placements = &model.desktop_widgets.items;
        self.stacks.sync_from_placements(placements);
        self.dropzone.sync_from_placements(placements);
        let photos_changed = self.photos.poll();
        let app_icons_changed = self.app_folder_icons.poll();
        if changed || photos_changed {
            self.photos.retain(|id| placements.iter().any(|p| p.id == id && p.kind == Kind::PhotoFrame));
        }
        for p in placements {
            if p.kind == Kind::PhotoFrame {
                self.photos.sync_folder(&p.id, &p.config.folder);
            }
        }

        let wallpaper_changed = self.wallpaper.poll(now_sec);
        if changed || wallpaper_changed {
            self.wallpaper.retain_cards(|id| placements.iter().any(|p| p.id == id));
        }
        let cpu_now = model.native_state["systemMetrics"]["cpuPercent"].as_f64();
        let telemetry_changed = self.telemetry.poll_updates(cpu_now);

        let signals = ContextSignals {
            music_playing: model.playing(),
            focus_running: model.timers.items.iter().any(|t| t.running),
            upcoming_schedule_mins: None,
            dropzone_count: self.dropzone.total_count(),
        };
        if self.scrub.as_ref().is_some_and(|scrub| scrub.track != seek_track(model)
            || model.native_state["canSeek"] != true
            || !placements.iter().any(|item| item.id == scrub.widget && !item.hidden)) {
            self.cancel_scrub();
        }
        let stack_auto_changed = self.drag.is_none() && self.resize.is_none() && self.scrub.is_none()
            && self.stacks.auto_rotate(now_sec, signals, placements);

        let has_fast_clock = placements.iter().any(|p| {
            !p.hidden
                && (matches!(p.kind, Kind::AnalogClock | Kind::SystemPro)
                    || (p.kind == Kind::Music && model.playing())
                    || (p.kind == Kind::Focus && model.timers.items.iter().any(|t| t.running)))
        });
        let tick_interval = if has_fast_clock {
            Duration::from_secs(1)
        } else {
            Duration::from_secs(15)
        };
        let second_tick = self.last_second.elapsed() >= tick_interval;
        if second_tick {
            self.last_second = Instant::now();
        }

        self.monitors = if placements.is_empty() { Vec::new() } else { collect_monitors() };

        if self.drag.as_ref().is_some_and(|d| {
            !self.monitors.iter().any(|m| m.key == d.target)
                || !self.canvases.iter().any(|c| c.window.id() == d.source
                    && self.monitors.iter().any(|m| m.key == c.desc.key))
                || !placements.iter().any(|p| p.id == d.widget_id && !p.hidden)
        }) {
            self.cancel_drag();
        }

        // A background Win32 HWND can lose capture at its monitor boundary.
        // Poll the physical cursor only during this press so empty screens
        // need neither a permanent surface nor a full-screen input region.
        if let Some(drag) = &self.drag {
            if let Some(px) = cursor_px() {
                use windows::Win32::UI::{
                    Input::KeyboardAndMouse::{GetAsyncKeyState, VK_LBUTTON, VK_RBUTTON},
                    WindowsAndMessaging::{GetSystemMetrics, SM_SWAPBUTTON},
                };
                let button = if unsafe { GetSystemMetrics(SM_SWAPBUTTON) } == 0 { VK_LBUTTON } else { VK_RBUTTON };
                let down = unsafe { GetAsyncKeyState(i32::from(button.0)) } < 0;
                if px != drag.last_px { self.move_drag(px); }
                if !down {
                    self.finish_drag(model);
                    self.pressed = None;
                }
            } else {
                self.cancel_drag();
            }
        }

        // 移除已不存在或已无任何可见/隐藏槽位的桌面画布
        let planned: Vec<_> = self.monitors.iter().filter_map(|desc| {
            let slots = plan_monitor_slots(desc, &self.monitors, placements, &self.stacks);
            let dragging_here = self.drag.as_ref().is_some_and(|d| d.target == desc.key);
            (!slots.is_empty() || dragging_here).then(|| (desc.clone(), slots))
        }).collect();

        self.canvases
            .retain(|c| planned.iter().any(|(d, _)| d.key == c.desc.key));

        for (desc, slots) in planned {
            if let Some(c) = self.canvases.iter_mut().find(|c| c.desc.key == desc.key) {
                if c.desc != desc {
                    let _ = c.window.set_outer_position(PhysicalPosition::new(desc.phys_x, desc.phys_y));
                    c.desc = desc.clone();
                    let _ = c
                        .window
                        .request_inner_size(PhysicalSize::new(desc.phys_w, desc.phys_h));
                    c.surface.resize(desc.phys_w.max(1), desc.phys_h.max(1));
                    c.dirty = true;
                }
                if c.slots != slots {
                    c.slots = slots;
                    c.dirty = true;
                }
            } else if let Some(mut created) = create_canvas(event, gpu, desc, slots, self.edit_mode)
            {
                created.dirty = true;
                self.canvases.push(created);
            } else {
                eprintln!("Allegro create_canvas returned None");
                self.error = Some("无法创建 Allegro 全屏透明画布".into());
            }
        }

        self.refresh_input_regions();

        let editing = self.todo_edit.is_some() || self.note_edit.is_some();
        let can_sleep = !self.edit_mode && !editing && self.drag.is_none() && self.resize.is_none();
        let fullscreen = model.native_state["fullscreenDisplayId"].as_str();
        let sleeping = can_sleep && fullscreen.is_none() && !changed && self.telemetry.sleeping();
        let force_redraw = changed || stack_auto_changed || second_tick || editing
            || wallpaper_changed || photos_changed || app_icons_changed || (has_fast_clock && telemetry_changed) || edit_presses % 2 != 0;

        let mut animating = false;
        for c in &mut self.canvases {
            if can_sleep && fullscreen == Some(c.desc.key.as_str()) {
                c.dirty = true;
                continue;
            }
            let music_moving = moving && !sleeping && c.slots.iter().any(|slot| {
                !slot.hidden && placements.get(slot.placement_index).is_some_and(|item| item.kind == Kind::Music)
            });
            animating |= music_moving;
            if c.dirty || music_moving || (!sleeping && force_redraw) {
                c.dirty = false;
                c.window.request_redraw();
            }
        }

        self.drag.is_some() || animating
    }

    /// 计算 Apple 玻璃右键浮层在画布内的防越界逻辑矩形。
    fn clamped_menu_rect(mon_w: f64, mon_h: f64, anchor: (f64, f64)) -> Rect2D {
        let mw = desktop_cards::CONTEXT_MENU_W;
        let mh = desktop_cards::CONTEXT_MENU_H;
        let x = anchor.0.clamp(12.0, (mon_w - mw - 12.0).max(12.0));
        let y = anchor.1.clamp(12.0, (mon_h - mh - 12.0).max(12.0));
        Rect2D::new(x, y, mw, mh)
    }

    /// 同步所有桌面画布上的精确 Win32 `SetWindowRgn` 穿透选区。
    fn visible_slots(&self, idx: usize) -> Vec<CanvasSlot> {
        let canvas = &self.canvases[idx];
        let mut slots = canvas.slots.clone();
        if let Some(drag) = self.drag.as_ref().filter(|d| d.moved) {
            slots.retain(|s| s.id != drag.widget_id);
            if canvas.desc.key == drag.target {
                if let Some(mut ghost) = self.canvases.iter().find(|c| c.window.id() == drag.source)
                    .and_then(|c| c.slots.iter().find(|s| s.id == drag.widget_id)).cloned()
                {
                    ghost.rect = drag.preview_rect;
                    slots.push(ghost);
                }
            }
        } else if let Some(resize) = self.resize.as_ref().filter(|r| r.canvas_id == canvas.window.id()) {
            if let Some(slot) = slots.iter_mut().find(|s| s.id == resize.widget_id) {
                slot.rect = resize.preview_rect;
            }
        }
        slots
    }

    fn cancel_scrub(&mut self) {
        if let Some(scrub) = self.scrub.take() {
            if let Some(canvas) = self.canvases.iter().find(|canvas| canvas.window.id() == scrub.canvas) {
                platform::capture_pointer(&canvas.window, false);
                canvas.window.request_redraw();
            }
        }
    }

    fn cancel_drag(&mut self) {
        if let Some(drag) = self.drag.take() {
            if let Some(source) = self.canvases.iter().find(|c| c.window.id() == drag.source) {
                platform::capture_pointer(&source.window, false);
            }
            self.pressed = None;
            self.refresh_input_regions();
            for c in &self.canvases { c.window.request_redraw(); }
        }
    }

    fn refresh_input_regions(&mut self) {
        let allow_full = self.edit_mode;
        for idx in 0..self.canvases.len() {
            let slots = self.visible_slots(idx);
            let c = &mut self.canvases[idx];
            let scale = c.desc.scale.max(0.5);
            let mut rects = union_input_rects(
                &slots,
                false,
                c.desc.phys_w,
                c.desc.phys_h,
                scale,
            );
            if let Some((wid, anchor)) = &self.menu_for {
                if c.slots.iter().any(|s| &s.id == wid) {
                    let mr = Self::clamped_menu_rect(
                        c.desc.phys_w as f64 / scale,
                        c.desc.phys_h as f64 / scale,
                        *anchor,
                    );
                    rects.push((
                        (mr.x * scale).floor() as i32 - 6,
                        (mr.y * scale).floor() as i32 - 6,
                        (mr.right() * scale).ceil() as i32 + 6,
                        (mr.bottom() * scale).ceil() as i32 + 12,
                        (14.0 * scale).round() as i32,
                    ));
                }
            }
            if c.last_allow_full != allow_full || c.last_input_rects != rects {
                platform::apply_input_region(&c.window, &rects, allow_full);
                c.last_allow_full = allow_full;
                c.last_input_rects = rects;
            }
        }
    }

    /// 处理桌面全屏画布的窗口事件。
    pub fn event(
        &mut self,
        id: WindowId,
        event: WindowEvent,
        model: &mut Model,
        gpu: &mut Gpu,
        text: &mut Text,
        time: f64,
        media_position: Option<f64>,
    ) -> Option<Action> {
        let idx = self.canvases.iter().position(|c| c.window.id() == id)?;

        match event {
            WindowEvent::Resized(new_size) => {
                {
                    let c = &mut self.canvases[idx];
                    c.desc.phys_w = new_size.width.max(1);
                    c.desc.phys_h = new_size.height.max(1);
                    c.surface.resize(c.desc.phys_w, c.desc.phys_h);
                    c.dirty = true;
                }
                self.refresh_input_regions();
                self.canvases[idx].window.request_redraw();
                None
            }
            WindowEvent::ScaleFactorChanged { scale_factor, .. } => {
                {
                    let c = &mut self.canvases[idx];
                    c.desc.scale = scale_factor;
                    c.dirty = true;
                }
                self.refresh_input_regions();
                self.canvases[idx].window.request_redraw();
                None
            }
            WindowEvent::RedrawRequested => {
                self.redraw_canvas(idx, model, gpu, text, time, media_position);
                None
            }
            WindowEvent::CursorMoved { position, .. } => {
                let scale = self.canvases[idx].desc.scale.max(0.5);
                let pt = position.to_logical::<f64>(scale);
                self.canvases[idx].pointer = (pt.x, pt.y);
                if self.scrub.as_ref().is_some_and(|scrub| scrub.canvas == id) {
                    self.canvases[idx].window.request_redraw();
                    return None;
                }
                self.handle_cursor_move(idx, (pt.x, pt.y), model);
                None
            }
            WindowEvent::Focused(false) if self.scrub.as_ref().is_some_and(|scrub| scrub.canvas == id) => {
                self.cancel_scrub();
                None
            }
            WindowEvent::MouseInput { state, button, .. } => {
                self.handle_mouse(idx, id, state, button, model)
            }
            WindowEvent::MouseWheel { delta, .. } => {
                self.handle_wheel(idx, delta, model);
                None
            }
            WindowEvent::DroppedFile(path) => self.handle_drop(idx, &path, model),
            WindowEvent::KeyboardInput { event, .. } => {
                if event.state == ElementState::Pressed {
                    return self.handle_key(event.logical_key, model);
                }
                None
            }
            WindowEvent::Ime(ime) => {
                self.handle_ime(ime, model);
                None
            }
            _ => None,
        }
    }

    fn redraw_canvas(
        &mut self,
        idx: usize,
        model: &Model,
        gpu: &mut Gpu,
        text: &mut Text,
        time: f64,
        media_position: Option<f64>,
    ) {
        let canvas_id = self.canvases[idx].window.id();
        let scale = self.canvases[idx].desc.scale.max(0.5);
        let mon_key = self.canvases[idx].desc.key.clone();
        let screen_log = (
            self.canvases[idx].desc.phys_w as f64 / scale,
            self.canvases[idx].desc.phys_h as f64 / scale,
        );
        let pointer = self.canvases[idx].pointer;
        let slots = self.visible_slots(idx);

        let mut scene = Scene::new();
        let mut next_hits = Vec::new();

        // 全屏网格编辑模式：铺满可排布的桌面网格槽位与拖放高亮槽
        if self.edit_mode {
            use vello::peniko::Fill;
            let veil_a = if model.prefs.dark { 0.34 } else { 0.14 };
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                allegro_theme::rgba(if model.prefs.dark { 0x050810 } else { 0x0F172A }, veil_a),
                None,
                &rect(0., 0., screen_log.0, screen_log.1),
            );
            let grid = compute_grid(screen_log.0, screen_log.1);
            let hl = self.drag.as_ref().and_then(|d| {
                (d.target == mon_key && d.moved && d.stack_target.is_none()).then_some(d.preview_rect)
            });
            paint_edit_grid(&mut scene, &grid, hl, model.prefs.dark);
        }

        // 为保证被拖动或调整大小的卡片始终绘制在最上方，先排普通组件再排焦点组件。
        let active_id = self
            .drag
            .as_ref()
            .map(|d| d.widget_id.as_str())
            .or_else(|| self.resize.as_ref().map(|r| r.widget_id.as_str()));

        let mut ordered_indices: Vec<usize> = (0..slots.len()).collect();
        ordered_indices.sort_by_key(|&i| usize::from(Some(slots[i].id.as_str()) == active_id));

        for si in ordered_indices {
            let slot = &slots[si];
            let Some(placement) = model.desktop_widgets.items.get(slot.placement_index) else {
                continue;
            };
            let draw_r = slot.rect;
            let _mat = WidgetMaterial::from_str_opt(&placement.material);
            let is_moving_card = Some(placement.id.as_str()) == active_id;
            // 桌面全卡片统一采样透明亚克力模糊壁纸切片
            let sample = if !placement.hidden {
                self.wallpaper.acrylic(&placement.id, &mon_key, screen_log, draw_r, is_moving_card)
            } else {
                None
            };
            let todo_ref = self
                .todo_edit
                .as_ref()
                .filter(|(wid, _)| wid == &placement.id)
                .map(|(_, ed)| ed);
            let note_ref = self
                .note_edit
                .as_ref()
                .filter(|ed| ed.widget_id == placement.id);
            let photo_meta = self.photos.photo_count(&placement.id);
            let photo_img = if placement.kind == Kind::PhotoFrame {
                self.photos.current_image(&placement.id)
            } else {
                None
            };
            let drop_items = self.dropzone.items(&placement.id);
            let scroll = self.scroll_for.get(&placement.id).copied().unwrap_or(0.0);
            let quote_idx = self.quote_indices.get(&placement.id).copied().unwrap_or(0);
            let media_position = self.scrub.as_ref()
                .filter(|scrub| scrub.widget == placement.id && scrub.canvas == canvas_id && scrub.track == seek_track(model))
                .map(|scrub| seek_position(scrub.rail, pointer.0, scrub.duration)).or(media_position);

            let ctx = AllegroCardContext {
                placement,
                width: draw_r.w,
                height: draw_r.h,
                pointer: (pointer.0 - draw_r.x, pointer.1 - draw_r.y),
                menu: false,
                scroll,
                todo_edit: todo_ref,
                note_edit: note_ref,
                time,
                media_position,
                wallpaper_crop: sample.as_ref().map(|s| &s.image),
                wallpaper_luma: sample.as_ref().map(|s| s.avg_luma),
                dropzone_items: drop_items,
                photo_image: photo_img,
                photo_meta,
                app_folder_icons: Some((&self.app_folder_icons, scale)),
                pro: Some(&self.telemetry),
                stack_info: slot.stack_info,
                quote_index: quote_idx,
            };
            let view = desktop_cards::render_allegro_card(model, text, &ctx);
            scene.append(&view.scene, Some(Affine::translate((draw_r.x, draw_r.y))));
            next_hits.extend(translated_hits(&view, draw_r, &placement.id));

            // 编辑模式下绘制卡片聚焦外框及 Apple 红色「−」删除角标
            if self.edit_mode && !placement.hidden {
                use vello::kurbo::{Circle, Stroke};
                use vello::peniko::Fill;
                let border_r = rect(draw_r.x, draw_r.y, draw_r.w, draw_r.h);
                scene.stroke(
                    &Stroke::new(1.5),
                    Affine::IDENTITY,
                    allegro_theme::rgba(0x0A84FF, 0.72),
                    None,
                    &allegro_theme::squircle_path(border_r, 24.0),
                );
                let badge_c = (draw_r.x + 2.0, draw_r.y + 2.0);
                scene.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    allegro_theme::rgba(0xFF3B30, 0.96),
                    None,
                    &Circle::new(badge_c, 11.0),
                );
                scene.stroke(
                    &Stroke::new(1.2),
                    Affine::IDENTITY,
                    allegro_theme::rgba(0xFFFFFF, 0.90),
                    None,
                    &Circle::new(badge_c, 11.0),
                );
                scene.fill(
                    Fill::NonZero,
                    Affine::IDENTITY,
                    allegro_theme::rgba(0xFFFFFF, 0.98),
                    None,
                    &rect(badge_c.0 - 4.5, badge_c.1 - 1.1, 9.0, 2.2),
                );
                next_hits.push(HitEntry {
                    rect: rect(badge_c.0 - 12.0, badge_c.1 - 12.0, 24.0, 24.0),
                    action: Action::WidgetRemove(placement.id.clone()),
                    label: "删除小组件".into(),
                    enabled: true,
                    widget_id: placement.id.clone(),
                });
            }
        }

        // 编辑模式顶部悬浮 Apple 玻璃工具胶囊（一键自动对齐 / 完成）
        if self.edit_mode {
            use vello::kurbo::Stroke;
            use vello::peniko::Fill;
            let bar_w = 438.0_f64.min((screen_log.0 - 32.0).max(240.0));
            let bar_h = 38.0;
            let bar_x = (screen_log.0 - bar_w) * 0.5;
            let bar_y = 14.0;
            let bar_r = rect(bar_x, bar_y, bar_w, bar_h);
            let bar_shape = allegro_theme::squircle_path(bar_r, 19.0);
            scene.fill(
                Fill::NonZero,
                Affine::translate((0., 4.)),
                allegro_theme::rgba(0x090D16, 0.22),
                None,
                &bar_shape,
            );
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                allegro_theme::rgba(if model.prefs.dark { 0x1C1E26 } else { 0xFCFCFE }, 0.92),
                None,
                &bar_shape,
            );
            scene.stroke(
                &Stroke::new(0.9),
                Affine::IDENTITY,
                allegro_theme::rgba(if model.prefs.dark { 0xFFFFFF } else { 0x0F172A }, 0.14),
                None,
                &bar_shape,
            );
            text.draw_face_fixed(
                &mut scene,
                "Noto Sans SC",
                "网格编辑 · 拖动对齐格子（Alt+E / Esc 退出）",
                bar_x + 16.,
                bar_y + 11.,
                11.5,
                if model.prefs.dark { 0xF5F7FA } else { 0x1D1D1F },
                600,
                (bar_w - 176.).max(80.),
            );
            let align_r = rect(bar_r.x1 - 156., bar_y + 6., 78., 26.);
            let done_r = rect(bar_r.x1 - 72., bar_y + 6., 64., 26.);
            let align_hov = align_r.contains(pointer);
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                allegro_theme::rgba(0x0A84FF, if align_hov { 0.22 } else { 0.12 }),
                None,
                &allegro_theme::squircle_path(align_r, 13.0),
            );
            text.draw_face_fixed(
                &mut scene,
                "Noto Sans SC",
                "自动对齐",
                align_r.x0 + 14.,
                align_r.y0 + 5.5,
                11.5,
                0x0A84FF,
                600,
                60.,
            );
            let done_hov = done_r.contains(pointer);
            scene.fill(
                Fill::NonZero,
                Affine::IDENTITY,
                allegro_theme::rgba(0x0A84FF, if done_hov { 1.0 } else { 0.92 }),
                None,
                &allegro_theme::squircle_path(done_r, 13.0),
            );
            text.draw_face_fixed(
                &mut scene,
                "Noto Sans SC",
                "完成",
                done_r.x0 + 19.,
                done_r.y0 + 5.5,
                11.5,
                0xFFFFFF,
                600,
                40.,
            );
            next_hits.push(HitEntry {
                rect: align_r,
                action: Action::EditModeAutoAlign,
                label: "自动对齐网格".into(),
                enabled: true,
                widget_id: String::new(),
            });
            next_hits.push(HitEntry {
                rect: done_r,
                action: Action::EditModeToggle,
                label: "完成网格编辑".into(),
                enabled: true,
                widget_id: String::new(),
            });
        }

        // 在全屏场景最顶层绘制跨组件磁吸辅助线和智能叠放融合边框。
        if let Some(drag) = &self.drag {
            if drag.target == mon_key && drag.moved {
                let target_rect = drag.stack_target.as_ref().and_then(|tid| {
                    slots.iter().find(|s| &s.id == tid).map(|s| s.rect)
                });
                paint_guides(&mut scene, &drag.guides, target_rect);
            }
        } else if let Some(rs) = &self.resize {
            if rs.canvas_id == canvas_id {
                paint_guides(&mut scene, &rs.guides, None);
            }
        }

        // 在画布最顶层弹出 Apple 风格玻璃右键菜单（可自由跨越卡片边缘且不挤占内容）
        if let Some((wid, anchor)) = &self.menu_for {
            if let Some(slot) = slots.iter().find(|s| &s.id == wid) {
                if let Some(placement) = model.desktop_widgets.items.get(slot.placement_index) {
                    let mr = Self::clamped_menu_rect(screen_log.0, screen_log.1, *anchor);
                    let scheme = dotisle_domain::monet::scheme(0x0A84FF, model.prefs.dark);
                    let mut menu_ui = crate::widgets::Ui::new(
                        &mut scene,
                        text,
                        scheme,
                        pointer,
                        rect(0., 0., screen_log.0, screen_log.1),
                    );
                    let _ = desktop_cards::paint_apple_context_menu(
                        &mut menu_ui,
                        placement,
                        (mr.x, mr.y),
                        model.prefs.dark,
                    );
                    for hit in menu_ui.hits {
                        next_hits.push(HitEntry {
                            rect: hit.rect,
                            action: hit.action,
                            label: hit.label,
                            enabled: hit.enabled,
                            widget_id: placement.id.clone(),
                        });
                    }
                }
            }
        }

        let c = &mut self.canvases[idx];
        c.hits = next_hits;
        if let Err(err) = gpu.draw(&mut c.surface, &scene, scale) {
            eprintln!("Allegro gpu.draw failed: {err}");
            self.error = Some(err);
        }
    }

    fn collect_peers(slots: &[CanvasSlot]) -> Vec<SnapPeer> {
        slots
            .iter()
            .map(|s| SnapPeer {
                id: s.id.clone(),
                rect: s.rect,
                hidden: s.hidden,
            })
            .collect()
    }

    fn handle_cursor_move(&mut self, idx: usize, pt: (f64, f64), _model: &Model) {
        let canvas_id = self.canvases[idx].window.id();

        if self.drag.as_ref().is_some_and(|d| d.source == canvas_id) {
            let px = self.canvases[idx].desc.physical(pt);
            self.move_drag(px);
            return;
        }

        if let Some(rs) = &mut self.resize {
            if rs.canvas_id == canvas_id {
                let dx = pt.0 - rs.start_cursor.0;
                let dy = pt.1 - rs.start_cursor.1;
                let mut x = rs.orig_rect.x;
                let mut y = rs.orig_rect.y;
                let mut w = rs.orig_rect.w;
                let mut h = rs.orig_rect.h;
                if rs.edges.right {
                    w = (rs.orig_rect.w + dx).clamp(MIN_W, MAX_W);
                } else if rs.edges.left {
                    let nw = (rs.orig_rect.w - dx).clamp(MIN_W, MAX_W);
                    x = rs.orig_rect.right() - nw;
                    w = nw;
                }
                if rs.edges.bottom {
                    h = (rs.orig_rect.h + dy).clamp(MIN_H, MAX_H);
                } else if rs.edges.top {
                    let nh = (rs.orig_rect.h - dy).clamp(MIN_H, MAX_H);
                    y = rs.orig_rect.bottom() - nh;
                    h = nh;
                }
                let raw = Rect2D::new(x, y, w, h);
                let peers = Self::collect_peers(&self.canvases[idx].slots);
                let (snapped_rect, guides) = snap_resize(
                    &rs.widget_id,
                    rs.edges.left,
                    rs.edges.right,
                    rs.edges.top,
                    rs.edges.bottom,
                    raw,
                    &peers,
                    SnapConfig::default(),
                );
                rs.preview_rect = self.canvases[idx].desc.clamp_to_work(snapped_rect);
                rs.guides = guides;
                self.refresh_input_regions();
                self.canvases[idx].window.request_redraw();
                return;
            }
        }

        let hover_slot = self.canvases[idx]
            .slots
            .iter()
            .rposition(|s| !s.hidden && s.rect.contains(pt.0, pt.1))
            .map(|i| self.canvases[idx].slots[i].rect);
        let cursor = hover_slot
            .map(|r| detect_edges(r, pt).icon())
            .unwrap_or(CursorIcon::Default);
        let next_hit = self.canvases[idx]
            .hits
            .iter()
            .rposition(|h| h.enabled && h.rect.contains(pt));
        let c = &mut self.canvases[idx];
        let hit_changed = c.hovered_hit != next_hit;
        let cursor_changed = c.cursor != cursor;
        c.hovered_hit = next_hit;
        if cursor_changed {
            c.cursor = cursor;
            c.window.set_cursor(cursor);
        }
        // 非拖拽时仅在右键菜单打开、网格编辑模式或悬停切换时重绘，消除无意义重绘开销。
        if self.menu_for.is_some()
            || self.edit_mode
            || hit_changed
            || cursor_changed
        {
            c.window.request_redraw();
        }
    }

    fn move_drag(&mut self, px: (f64, f64)) {
        let Some(drag) = &mut self.drag else { return };
        drag.last_px = px;
        let Some(target) = drag_monitor(&self.monitors, px, &drag.target) else { return };
        let source_canvas = self.canvases.iter().find(|c| c.window.id() == drag.source);
        let slop = source_canvas.map_or(3., |c| 3. * c.desc.scale);
        let crossed = source_canvas.is_some_and(|c| c.desc.key != target.key);
        if !drag.moved && !crossed && (px.0 - drag.start_px.0).abs().max((px.1 - drag.start_px.1).abs()) <= slop {
            return;
        }
        drag.moved = true;
        let previous = std::mem::replace(&mut drag.target, target.key.clone());
        let raw = dragged_rect(target, px, drag.grip, drag.orig_rect);
        let work = target.work_rect();
        if self.edit_mode {
            drag.preview_rect = target.clamp_to_work(snap_rect_to_grid(raw, &compute_grid(work.w, work.h)));
            drag.guides.clear();
            drag.stack_target = None;
        } else {
            let peers = self.canvases.iter().find(|c| c.desc.key == target.key)
                .map_or_else(Vec::new, |c| Self::collect_peers(&c.slots));
            let snapped = snap_drag(&drag.widget_id, raw, work, &peers, SnapConfig::default());
            drag.preview_rect = target.clamp_to_work(snapped.rect);
            drag.guides = snapped.guides;
            drag.stack_target = snapped.stack_target;
        }
        for c in &self.canvases {
            if c.desc.key == previous || c.desc.key == target.key { c.window.request_redraw(); }
        }
        self.refresh_input_regions();
    }

    fn finish_drag(&mut self, model: &Model) -> bool {
        let Some(drag) = self.drag.take() else { return false };
        if let Some(source) = self.canvases.iter().find(|c| c.window.id() == drag.source) {
            platform::capture_pointer(&source.window, false);
        }
        if drag.moved {
            let base = drag.stack_target.as_ref().and_then(|id| {
                model.desktop_widgets.items.iter().find(|p| &p.id == id).cloned()
            });
            if let Some(base) = base {
                merge_stack_into(model, &mut self.stacks, &base, &drag.widget_id);
            } else if let Some(monitor) = self.monitors.iter().find(|m| m.key == drag.target) {
                let mut value = placement_update(&drag.widget_id, monitor, drag.preview_rect);
                let in_stack = model.desktop_widgets.items.iter()
                    .any(|p| p.id == drag.widget_id && !p.stack_id.is_empty());
                if in_stack {
                    value["moveStack"] = json!(true);
                } else if self.edit_mode {
                    value["width"] = json!(drag.preview_rect.w.round());
                    value["height"] = json!(drag.preview_rect.h.round());
                }
                model.native_command("widgetUpdate", value);
            }
            self.refresh_input_regions();
            for c in &self.canvases {
                if c.window.id() == drag.source || c.desc.key == drag.target { c.window.request_redraw(); }
            }
            self.pressed = None;
            return true;
        }

        false
    }

    fn handle_mouse(
        &mut self,
        idx: usize,
        canvas_id: WindowId,
        state: ElementState,
        button: MouseButton,
        model: &mut Model,
    ) -> Option<Action> {
        let pt = self.canvases[idx].pointer;

        if button == MouseButton::Right {
            if state == ElementState::Released {
                if let Some(si) = hit_test(&self.canvases[idx].slots, pt) {
                    let wid = self.canvases[idx].slots[si].id.clone();
                    let hidden = self.canvases[idx].slots[si].hidden;
                    if !hidden {
                        self.menu_for = Some((wid, pt));
                        self.refresh_input_regions();
                        self.canvases[idx].window.request_redraw();
                    }
                } else if self.menu_for.take().is_some() {
                    self.refresh_input_regions();
                    self.canvases[idx].window.request_redraw();
                }
            }
            return None;
        }

        if button != MouseButton::Left {
            return None;
        }

        if state == ElementState::Pressed {
            self.cancel_scrub();
            // 若当前有右键菜单打开，点击菜单区域外直接收起菜单并拦截透传。
            if let Some((ref m_wid, m_anchor)) = self.menu_for {
                if self.canvases[idx].slots.iter().any(|s| &s.id == m_wid) {
                    let scale = self.canvases[idx].desc.scale.max(0.5);
                    let mr = Self::clamped_menu_rect(
                        self.canvases[idx].desc.phys_w as f64 / scale,
                        self.canvases[idx].desc.phys_h as f64 / scale,
                        m_anchor,
                    );
                    if !mr.contains(pt.0, pt.1) {
                        self.menu_for = None;
                        self.refresh_input_regions();
                        self.canvases[idx].window.request_redraw();
                        return None;
                    }
                }
            }

            platform::capture_pointer(&self.canvases[idx].window, true);

            // 1. 优先命中逆序交互元素（按钮 / 复选框 / 输入框 / 叠放页码箭头）。
            let hit_action = hit_entry_at(&self.canvases[idx].hits, pt);
            if let Some((widget, Action::MediaSeek(_))) = &hit_action {
                let rail = self.canvases[idx].hits.iter().rev().find(|hit| {
                    hit.widget_id == *widget && matches!(hit.action, Action::MediaSeek(_))
                }).map(|hit| hit.rect);
                if let (Some(rail), Some(duration)) = (rail, model.snapshot["track"]["durationSeconds"].as_f64()) {
                    self.scrub = Some(Scrub { canvas: canvas_id, widget: widget.clone(), track: seek_track(model), rail, duration });
                    self.canvases[idx].window.request_redraw();
                    return None;
                }
            }

            // 2. 检测卡片边缘调整尺寸（如果不在明确的子按钮上）。
            if let Some(si) = self.canvases[idx]
                .slots
                .iter()
                .rposition(|s| !s.hidden && s.rect.contains(pt.0, pt.1))
            {
                let slot = self.canvases[idx].slots[si].clone();
                let edges = detect_edges(slot.rect, pt);
                let is_card_body_action = matches!(
                    hit_action.as_ref().map(|(_, a)| a),
                    None | Some(Action::WidgetConfigure(_))
                );
                if edges.any() && is_card_body_action && self.menu_for.is_none() {
                    self.resize = Some(ResizeState {
                        widget_id: slot.id,
                        canvas_id,
                        edges,
                        orig_rect: slot.rect,
                        start_cursor: pt,
                        preview_rect: slot.rect,
                        guides: Vec::new(),
                    });
                    self.refresh_input_regions();
                    return None;
                }

                // 3. 记录可能转为拖拽或触发点击。
                self.drag = Some(DragState {
                    widget_id: slot.id.clone(),
                    source: canvas_id,
                    target: self.canvases[idx].desc.key.clone(),
                    orig_rect: slot.rect,
                    start_px: self.canvases[idx].desc.physical(pt),
                    last_px: self.canvases[idx].desc.physical(pt),
                    grip: (pt.0 - slot.rect.x, pt.1 - slot.rect.y),
                    preview_rect: slot.rect,
                    guides: Vec::new(),
                    stack_target: None,
                    moved: false,
                });
                if let Some((wid, act)) = hit_action {
                    self.pressed = Some((canvas_id, wid, act));
                }
                self.refresh_input_regions();
                return None;
            }

            if let Some((wid, act)) = hit_action {
                self.pressed = Some((canvas_id, wid, act));
            }
            return None;
        }

        if let Some(scrub) = self.scrub.take() {
            platform::capture_pointer(&self.canvases[idx].window, false);
            self.canvases[idx].window.request_redraw();
            return (scrub.canvas == canvas_id && scrub.track == seek_track(model) && model.native_state["canSeek"] == true)
                .then(|| Action::MediaSeek(seek_position(scrub.rail, pt.0, scrub.duration)));
        }
        if self.drag.as_ref().is_some_and(|d| d.source == canvas_id) {
            if let Some(px) = cursor_px() { self.move_drag(px); }
            if self.finish_drag(model) { return None; }
        }
        platform::capture_pointer(&self.canvases[idx].window, false);
        let pressed = self.pressed.take();
        let resize = self.resize.take();

        if let Some(rs) = resize {
            let monitor = &self.canvases[idx].desc;
            let mut value = placement_update(&rs.widget_id, monitor, rs.preview_rect);
            value["width"] = json!(rs.preview_rect.w.round());
            value["height"] = json!(rs.preview_rect.h.round());
            model.native_command("widgetUpdate", value);
            self.refresh_input_regions();
            self.canvases[idx].window.request_redraw();
            return None;
        }


        self.refresh_input_regions();

        if let Some((cid, _wid, action)) = pressed {
            if cid == canvas_id {
                return self.execute_local_or_forward(idx, action, model);
            }
        }

        None
    }

    fn execute_local_or_forward(
        &mut self,
        idx: usize,
        action: Action,
        model: &mut Model,
    ) -> Option<Action> {
        let win = self.canvases[idx].window.clone();
        match action {
            Action::StackNext(_) | Action::StackPrev(_) => {
                apply_stack_action(&action, &mut self.stacks, self.now_sec);
                self.canvases[idx].dirty = true;
                win.request_redraw();
                None
            }
            Action::StackUnpack(id) => {
                self.menu_for = None;
                unpack_stack_member(model, &mut self.stacks, &id);
                None
            }
            Action::NoteInlineEdit(id) => {
                if let Some(p) = model.desktop_widgets.items.iter().find(|p| p.id == id) {
                    self.note_edit = Some(NoteEdit::new(&p.id, &p.config.title, &p.config.text));
                    platform::activate(&win);
                    win.set_ime_allowed(true);
                    let px = (self.canvases[idx].pointer.0.max(20.0) as i32).max(0);
                    let py = (self.canvases[idx].pointer.1.max(20.0) as i32).max(0);
                    win.set_ime_cursor_area(
                        LogicalPosition::new(px, py),
                        PhysicalSize::new(120, 24),
                    );
                    win.request_redraw();
                }
                None
            }
            Action::NoteCancel => {
                self.note_edit = None;
                win.set_ime_allowed(false);
                platform::set_dashboard_layer(&win, self.edit_mode);
                win.request_redraw();
                None
            }
            Action::NoteSave => {
                if let Some(edit) = self.note_edit.take() {
                    if let Some(p) = model
                        .desktop_widgets
                        .items
                        .iter()
                        .find(|p| p.id == edit.widget_id)
                    {
                        let mut cfg = p.config.clone();
                        cfg.text = edit.text;
                        model.native_command(
                            "widgetUpdate",
                            json!({"id": edit.widget_id, "config": cfg}),
                        );
                    }
                }
                win.set_ime_allowed(false);
                platform::set_dashboard_layer(&win, self.edit_mode);
                win.request_redraw();
                None
            }
            Action::NoteToggleCheck(id, line_idx) => {
                if let Some(p) = model.desktop_widgets.items.iter().find(|p| p.id == id) {
                    if let Some(next_text) = toggle_note_checkbox(&p.config.text, line_idx) {
                        let mut cfg = p.config.clone();
                        cfg.text = next_text;
                        model.native_command("widgetUpdate", json!({"id": id, "config": cfg}));
                    }
                }
                None
            }
            Action::DropzoneOpen(id, item_idx) => {
                if let Some(it) = self.dropzone.items(&id).get(item_idx) {
                    platform::open_shell_path(&it.path);
                } else if let Some(raw) = model
                    .desktop_widgets
                    .items
                    .iter()
                    .find(|p| p.id == id)
                    .and_then(|p| p.config.items.get(item_idx))
                {
                    platform::open_shell_path(raw);
                }
                None
            }
            Action::DropzoneClear(id) => {
                self.dropzone.clear(&id);
                if let Some(p) = model.desktop_widgets.items.iter().find(|p| p.id == id) {
                    let mut cfg = p.config.clone();
                    cfg.items.clear();
                    model.native_command("widgetUpdate", json!({"id": id, "config": cfg}));
                }
                win.request_redraw();
                None
            }
            Action::PhotoNext(id) => {
                self.photos.next_photo(&id);
                win.request_redraw();
                None
            }
            Action::QuoteNext(id) => {
                let entry = self.quote_indices.entry(id).or_insert(0);
                *entry = entry.wrapping_add(1);
                win.request_redraw();
                None
            }
            Action::AppFolderLaunch(id, item_idx) => {
                if let Some(p) = model.desktop_widgets.items.iter().find(|p| p.id == id) {
                    let entries = crate::apple_desktop::app_folder_entries(&p.config);
                    if let Some(entry) = entries.get(item_idx) {
                        platform::open_shell_path(&entry.target);
                    }
                }
                None
            }
            Action::AppFolderToggleGrid(id) => {
                self.menu_for = None;
                self.refresh_input_regions();
                if let Some(p) = model.desktop_widgets.items.iter().find(|p| p.id == id) {
                    let mut cfg = p.config.clone();
                    cfg.caption = if cfg.caption.trim() == "9" {
                        "4".into()
                    } else {
                        "9".into()
                    };
                    model.native_command("widgetUpdate", json!({"id": id, "config": cfg}));
                }
                win.request_redraw();
                None
            }
            Action::EditModeToggle => {
                self.edit_mode = !self.edit_mode;
                self.menu_for = None;
                for c in &self.canvases {
                    platform::set_dashboard_layer(&c.window, self.edit_mode);
                    c.window.request_redraw();
                }
                self.refresh_input_regions();
                None
            }
            Action::EditModeAutoAlign => {
                let monitor = &self.canvases[idx].desc;
                let work = monitor.work_rect();
                let grid = compute_grid(work.w, work.h);
                let items: Vec<_> = self.canvases[idx].slots.iter().filter(|s| !s.hidden)
                    .map(|s| (s.id.clone(), s.rect)).collect();
                for (id, aligned) in auto_pack_grid(&items, &grid) {
                    let mut value = placement_update(&id, monitor, monitor.clamp_to_work(aligned));
                    value["width"] = json!(aligned.w.round());
                    value["height"] = json!(aligned.h.round());
                    value["moveStack"] = json!(true);
                    model.native_command("widgetUpdate", value);
                }
                win.request_redraw();
                None
            }
            Action::TodoInlineEdit(todo_id) => {
                let target_wid = self.canvases[idx]
                    .hits
                    .iter()
                    .find(|h| matches!(h.action, Action::TodoInlineEdit(_)))
                    .map(|h| h.widget_id.clone())
                    .or_else(|| {
                        model
                            .desktop_widgets
                            .items
                            .iter()
                            .find(|p| p.kind == Kind::Todos)
                            .map(|p| p.id.clone())
                    });
                if let Some(wid) = target_wid {
                    let ed = if let Some(tid) = todo_id {
                        model
                            .todos
                            .items
                            .iter()
                            .find(|t| t.id == tid)
                            .map(|t| TodoEdit {
                                id: Some(t.id.clone()),
                                title: t.title.clone(),
                                date: t.date.clone(),
                                time: t.time.clone(),
                                content: t.content.clone(),
                                daily: t.daily,
                                color: t.color.clone(),
                                ..Default::default()
                            })
                            .unwrap_or_default()
                    } else {
                        let d = crate::desktop_cards::date();
                        TodoEdit {
                            date: format!("{:04}-{:02}-{:02}", d.year, d.month, d.day),
                            ..Default::default()
                        }
                    };
                    self.todo_edit = Some((wid, ed));
                    platform::activate(&win);
                    win.set_ime_allowed(true);
                    win.request_redraw();
                }
                None
            }
            Action::TodoField(f) => {
                if let Some((_, ed)) = &mut self.todo_edit {
                    ed.field = f;
                    ed.preedit.clear();
                    ed.error = None;
                    win.request_redraw();
                }
                None
            }
            Action::TodoCancel => {
                self.todo_edit = None;
                win.set_ime_allowed(false);
                platform::set_dashboard_layer(&win, self.edit_mode);
                win.request_redraw();
                None
            }
            Action::TodoSave => {
                self.save_todo_edit(model);
                win.set_ime_allowed(false);
                platform::set_dashboard_layer(&win, self.edit_mode);
                win.request_redraw();
                None
            }
            other => {
                if matches!(
                    other,
                    Action::WidgetStyle(..)
                        | Action::WidgetMaterial(..)
                        | Action::WidgetResize(..)
                        | Action::WidgetHide(..)
                        | Action::WidgetRemove(..)
                        | Action::WidgetConfigure(..)
                ) {
                    // 仅在隐藏/移除时收起菜单，方便连续切换主题和材质手感。
                    if matches!(
                        other,
                        Action::WidgetHide(_) | Action::WidgetRemove(_) | Action::WidgetConfigure(_)
                    ) {
                        self.menu_for = None;
                        self.refresh_input_regions();
                    }
                    win.request_redraw();
                }
                Some(other)
            }
        }
    }

    fn save_todo_edit(&mut self, model: &mut Model) {
        let Some((wid, mut ed)) = self.todo_edit.take() else {
            return;
        };
        let title = ed.title.trim();
        if title.is_empty() {
            ed.error = Some("请填写标题".into());
            self.todo_edit = Some((wid, ed));
            return;
        }
        if !ed.date.is_empty() && !crate::desktop_cards::valid_date(&ed.date) {
            ed.error = Some("日期格式 yyyy-MM-dd".into());
            self.todo_edit = Some((wid, ed));
            return;
        }
        if !ed.time.is_empty() && !crate::desktop_cards::valid_time(&ed.time) {
            ed.error = Some("时间格式 HH:mm".into());
            self.todo_edit = Some((wid, ed));
            return;
        }
        if let Some(tid) = ed.id {
            model.native_command(
                "todoEdit",
                json!({"id":tid,"title":title,"date":ed.date,"time":ed.time,"content":ed.content,"daily":ed.daily,"color":ed.color}),
            );
        } else {
            model.native_command(
                "todoCreate",
                json!({"title":title,"date":ed.date,"time":ed.time,"content":ed.content,"daily":ed.daily,"color":ed.color}),
            );
        }
    }

    fn handle_wheel(&mut self, idx: usize, delta: MouseScrollDelta, model: &Model) {
        let dy = match delta {
            MouseScrollDelta::LineDelta(_, y) => y as f64 * 32.0,
            MouseScrollDelta::PixelDelta(p) => p.y,
        };
        if dy.abs() < 0.1 {
            return;
        }
        let pt = self.canvases[idx].pointer;
        match wheel_route(
            &self.canvases[idx].slots,
            &model.desktop_widgets.items,
            model.todos.items.len(),
            pt,
            dy,
        ) {
            WheelRoute::StackStep { widget_id, step } => {
                self.stacks.step_by_member(&widget_id, step, self.now_sec);
                self.canvases[idx].dirty = true;
                self.canvases[idx].window.request_redraw();
            }
            WheelRoute::TodoScroll { widget_id, max, dy } => {
                let cur = self.scroll_for.entry(widget_id).or_insert(0.0);
                *cur = (*cur - dy).clamp(0.0, max);
                self.canvases[idx].dirty = true;
                self.canvases[idx].window.request_redraw();
            }
            WheelRoute::Ignore => {}
        }
    }

    fn handle_drop(&mut self, idx: usize, path: &std::path::Path, model: &Model) -> Option<Action> {
        let pt = self.canvases[idx].pointer;
        let target_slot = hit_test(&self.canvases[idx].slots, pt)
            .or_else(|| {
                self.canvases[idx].slots.iter().position(|s| {
                    model
                        .desktop_widgets
                        .items
                        .get(s.placement_index)
                        .is_some_and(|p| p.kind == Kind::Dropzone)
                })
            })?;
        let pid = self.canvases[idx].slots[target_slot].id.clone();
        let p = model
            .desktop_widgets
            .items
            .iter()
            .find(|p| p.id == pid)?
            .clone();

        match p.kind {
            Kind::Dropzone => {
                if let Some(paths) = self.dropzone.push_path(&p.id, path) {
                    let mut cfg = p.config.clone();
                    cfg.items = paths;
                    model.native_command("widgetUpdate", json!({"id": p.id, "config": cfg}));
                    self.canvases[idx].window.request_redraw();
                }
            }
            Kind::Launcher => {
                if let Some((title, target)) = resolve_dropped_launcher(path) {
                    let mut cfg = p.config.clone();
                    if cfg.title.is_empty() {
                        cfg.title = title;
                    }
                    cfg.target = target;
                    model.native_command("widgetUpdate", json!({"id": p.id, "config": cfg}));
                }
            }
            Kind::PhotoFrame => {
                let folder = if path.is_dir() {
                    Some(path.to_path_buf())
                } else {
                    path.parent().map(|d| d.to_path_buf())
                };
                if let Some(dir) = folder {
                    let mut cfg = p.config.clone();
                    cfg.folder = dir.to_string_lossy().to_string();
                    model.native_command("widgetUpdate", json!({"id": p.id, "config": cfg}));
                    self.canvases[idx].window.request_redraw();
                }
            }
            Kind::AppFolder => {
                if let Some((title, target)) = resolve_dropped_launcher(path) {
                    let mut cfg = p.config.clone();
                    let entry = format!("{title}|{target}");
                    if !cfg.items.iter().any(|existing| {
                        existing.split('|').nth(1).unwrap_or(existing).trim().eq_ignore_ascii_case(&target)
                    }) {
                        cfg.items.insert(0, entry);
                        cfg.items.truncate(9);
                        model.native_command("widgetUpdate", json!({"id": p.id, "config": cfg}));
                        self.canvases[idx].window.request_redraw();
                    }
                }
            }
            _ => {}
        }
        None
    }

    fn handle_key(&mut self, key: Key, model: &mut Model) -> Option<Action> {
        if key == Key::Named(NamedKey::Escape) {
            if self.scrub.is_some() {
                self.cancel_scrub();
                return None;
            }
            if self.drag.is_some() {
                self.cancel_drag();
                return None;
            }
            if self.note_edit.take().is_some() {
                for c in &self.canvases {
                    c.window.set_ime_allowed(false);
                    platform::set_dashboard_layer(&c.window, self.edit_mode);
                    c.window.request_redraw();
                }
                return None;
            }
            if self.todo_edit.take().is_some() {
                for c in &self.canvases {
                    c.window.set_ime_allowed(false);
                    platform::set_dashboard_layer(&c.window, self.edit_mode);
                    c.window.request_redraw();
                }
                return None;
            }
            if self.menu_for.take().is_some() {
                self.refresh_input_regions();
                for c in &self.canvases {
                    c.window.request_redraw();
                }
                return None;
            }
            if self.edit_mode {
                self.edit_mode = false;
                for c in &self.canvases {
                    platform::set_dashboard_layer(&c.window, false);
                    c.window.request_redraw();
                }
                self.refresh_input_regions();
                return None;
            }
        }

        if let Some(note) = &mut self.note_edit {
            match key {
                Key::Named(NamedKey::Backspace) => note.backspace(),
                Key::Named(NamedKey::Enter) => note.newline(),
                Key::Named(NamedKey::Space) => note.push_str(" "),
                Key::Character(s) => note.push_str(&s),
                _ => return None,
            }
            for c in &self.canvases {
                c.window.request_redraw();
            }
            return None;
        }

        if let Some((wid, ed)) = &mut self.todo_edit {
            match key {
                Key::Named(NamedKey::Tab) => {
                    ed.field = ed.field.next();
                    ed.preedit.clear();
                }
                Key::Named(NamedKey::Backspace) => {
                    ed.preedit.clear();
                    match ed.field {
                        TodoField::Title => {
                            ed.title.pop();
                        }
                        TodoField::Date => {
                            ed.date.pop();
                        }
                        TodoField::Time => {
                            ed.time.pop();
                        }
                    }
                }
                Key::Named(NamedKey::Enter) => {
                    let _ = wid.clone();
                    self.save_todo_edit(model);
                    for c in &self.canvases {
                        c.window.set_ime_allowed(false);
                        platform::set_dashboard_layer(&c.window, self.edit_mode);
                        c.window.request_redraw();
                    }
                    return None;
                }
                Key::Named(NamedKey::Space) => push_todo_field(ed, " "),
                Key::Character(s) => push_todo_field(ed, &s),
                _ => return None,
            }
            for c in &self.canvases {
                c.window.request_redraw();
            }
        }
        None
    }

    fn handle_ime(&mut self, ime: Ime, _model: &mut Model) {
        if let Some(note) = &mut self.note_edit {
            match ime {
                Ime::Preedit(s, _) => note.preedit = s,
                Ime::Commit(s) => note.push_str(&s),
                Ime::Disabled => note.preedit.clear(),
                Ime::Enabled => {}
            }
            for c in &self.canvases {
                c.window.request_redraw();
            }
            return;
        }
        if let Some((_, ed)) = &mut self.todo_edit {
            match ime {
                Ime::Preedit(s, _) => ed.preedit = s,
                Ime::Commit(s) => {
                    ed.preedit.clear();
                    push_todo_field(ed, &s);
                }
                Ime::Disabled => ed.preedit.clear(),
                Ime::Enabled => {}
            }
            for c in &self.canvases {
                c.window.request_redraw();
            }
        }
    }

}

fn push_todo_field(ed: &mut TodoEdit, text: &str) {
    ed.preedit.clear();
    match ed.field {
        TodoField::Title if ed.title.chars().count() < 80 => ed.title.push_str(text),
        TodoField::Date if ed.date.len() < 10 => ed.date.push_str(text),
        TodoField::Time if ed.time.len() < 5 => ed.time.push_str(text),
        _ => {}
    }
}

fn detect_edges(r: Rect2D, pt: (f64, f64)) -> Edges {
    Edges {
        left: (pt.0 - r.x).abs() <= EDGE,
        right: (pt.0 - r.right()).abs() <= EDGE,
        top: (pt.1 - r.y).abs() <= EDGE,
        bottom: (pt.1 - r.bottom()).abs() <= EDGE,
    }
}

fn cursor_px() -> Option<(f64, f64)> {
    use windows::Win32::{Foundation::POINT, UI::WindowsAndMessaging::GetCursorPos};
    let mut pt = POINT::default();
    unsafe { GetCursorPos(&mut pt) }.ok()?;
    Some((pt.x as f64, pt.y as f64))
}

fn collect_monitors() -> Vec<MonitorDesc> {
    lyric_backend::displays::with_displays(|displays| displays.iter().map(|d| MonitorDesc {
        key: d.id.clone(),
        primary: d.primary,
        screen: (d.bounds.left, d.bounds.top, d.bounds.right, d.bounds.bottom),
        phys_x: d.work.left,
        phys_y: d.work.top,
        phys_w: (d.work.right - d.work.left) as u32,
        phys_h: (d.work.bottom - d.work.top) as u32,
        scale: d.dpi as f64 / 96.,
    }).collect())
}

fn create_canvas(
    event: &ActiveEventLoop,
    gpu: &mut Gpu,
    desc: MonitorDesc,
    slots: Vec<CanvasSlot>,
    dashboard_open: bool,
) -> Option<MonitorCanvas> {
    let attrs = Window::default_attributes()
        .with_title("DotIsle Allegro Canvas")
        .with_decorations(false)
        .with_transparent(true)
        .with_no_redirection_bitmap(true)
        .with_undecorated_shadow(false)
        .with_drag_and_drop(true)
        .with_resizable(false)
        .with_skip_taskbar(true)
        .with_visible(false)
        .with_active(false)
        .with_inner_size(PhysicalSize::new(desc.phys_w, desc.phys_h))
        .with_position(PhysicalPosition::new(desc.phys_x, desc.phys_y));
    let window = match event.create_window(attrs) {
        Ok(w) => Arc::new(w),
        Err(err) => {
            eprintln!("Allegro create_window failed: {err}");
            return None;
        }
    };
    platform::desktop_owner(&window);
    platform::remove_dwm_frame(&window);
    let surface = match gpu.surface(window.clone()) {
        Ok(s) => s,
        Err(err) => {
            eprintln!("Allegro gpu.surface failed: {err}");
            return None;
        }
    };
    // Start with an empty region; sync installs only the current widget hits.
    platform::apply_input_region(&window, &[], false);
    platform::show_inactive(&window);
    if dashboard_open {
        platform::raise_dashboard_canvas(&window);
    } else {
        platform::set_dashboard_layer(&window, false);
    }
    Some(MonitorCanvas {
        desc,
        window,
        surface,
        slots,
        hits: Vec::new(),
        pointer: (-1000.0, -1000.0),
        hovered_hit: None,
        cursor: CursorIcon::Default,
        last_input_rects: Vec::new(),
        last_allow_full: false,
        dirty: true,
    })
}
